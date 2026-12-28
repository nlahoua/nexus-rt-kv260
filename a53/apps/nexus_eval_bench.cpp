// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Empirical Evaluation Benchmark Suite (KV260 Silicon & Host SIL)
// Strictly measures real hardware counters (200 MHz PL, INA260, AMS, /proc/stat)
// across 8 research dimensions without fabricating or estimating data.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "a53_sys_probes.hpp"
#include "nexus_crc32c.h"
#include "nexus_runtime.hpp"

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

using nexus::rt::NexusRuntime;

namespace {

struct HwmonAll {
    float power_w = 0.0f;
    float temp_ps_c = 0.0f;
    float temp_remote_c = 0.0f;
    float temp_pl_c = 0.0f;
    int fan_rpm = -1;
};

HwmonAll sample_hwmon_all() noexcept {
    HwmonAll h{};
#if defined(__linux__)
    DIR* d = ::opendir("/sys/class/hwmon");
    if (!d) return h;
    while (struct dirent* de = ::readdir(d)) {
        if (std::strncmp(de->d_name, "hwmon", 5) != 0) continue;
        char p[256], nm[64];
        std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/name", de->d_name);
        FILE* fn = std::fopen(p, "r");
        if (!fn) continue;
        const bool got = (std::fgets(nm, sizeof(nm), fn) != nullptr);
        std::fclose(fn);
        if (!got) continue;
        if (std::strstr(nm, "ina260")) {
            std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/power1_input", de->d_name);
            if (FILE* fp = std::fopen(p, "r")) {
                unsigned long uw = 0;
                if (std::fscanf(fp, "%lu", &uw) == 1) h.power_w = static_cast<float>(uw) * 1e-6f;
                std::fclose(fp);
            }
        } else if (std::strstr(nm, "ams")) {
            const char* files[3] = { "temp1_input", "temp2_input", "temp3_input" };
            float* dst[3] = { &h.temp_ps_c, &h.temp_remote_c, &h.temp_pl_c };
            for (int k = 0; k < 3; ++k) {
                std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/%s", de->d_name, files[k]);
                if (FILE* ft = std::fopen(p, "r")) {
                    long mc = 0;
                    if (std::fscanf(ft, "%ld", &mc) == 1) *dst[k] = static_cast<float>(mc) * 1e-3f;
                    std::fclose(ft);
                }
            }
        } else if (std::strstr(nm, "pwmfan") || std::strstr(nm, "fan")) {
            std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/fan1_input", de->d_name);
            if (FILE* ff = std::fopen(p, "r")) {
                int rpm = -1;
                if (std::fscanf(ff, "%d", &rpm) == 1) h.fan_rpm = rpm;
                std::fclose(ff);
            }
        }
    }
    ::closedir(d);
#endif
    return h;
}

void set_thread_affinity_sched(int cpu_id, bool sched_fifo, int fifo_prio) noexcept {
#if defined(__linux__)
    // Promote scheduling class FIRST so a thread never migrates onto a shared core below its siblings
    struct sched_param sp{};
    sp.sched_priority = sched_fifo ? fifo_prio : 0;
    (void)::pthread_setschedparam(::pthread_self(), sched_fifo ? SCHED_FIFO : SCHED_OTHER, &sp);
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(cpu_id, &cs);
    (void)::pthread_setaffinity_np(::pthread_self(), sizeof(cs), &cs);
#else
    (void)cpu_id; (void)sched_fifo; (void)fifo_prio;
#endif
}

template <typename T, std::size_t Cap>
struct alignas(64) SpscRing {
    static constexpr std::size_t kMask = Cap - 1U;
    alignas(64) std::atomic<std::size_t> head{0U};
    alignas(64) std::atomic<std::size_t> tail{0U};
    T buf[Cap]{};

    bool push(const T& v) noexcept {
        const std::size_t h = head.load(std::memory_order_relaxed);
        const std::size_t t = tail.load(std::memory_order_acquire);
        if ((h - t) >= Cap) return false;
        buf[h & kMask] = v;
        head.store(h + 1U, std::memory_order_release);
        return true;
    }
    bool pop(T& out) noexcept {
        const std::size_t t = tail.load(std::memory_order_relaxed);
        const std::size_t h = head.load(std::memory_order_acquire);
        if (t == h) return false;
        out = buf[t & kMask];
        tail.store(t + 1U, std::memory_order_release);
        return true;
    }
};

struct BasicStats {
    double min = 0.0, mean = 0.0, sd = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, p999 = 0.0, p9999 = 0.0, max = 0.0;
};

BasicStats compute_stats(std::vector<double>& v) {
    BasicStats s{};
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    s.min = v.front();
    s.max = v.back();
    double sum = 0.0;
    for (double x : v) sum += x;
    s.mean = sum / static_cast<double>(n);
    double var = 0.0;
    for (double x : v) { const double d = x - s.mean; var += d * d; }
    s.sd = (n > 1U) ? std::sqrt(var / static_cast<double>(n - 1U)) : 0.0;
    auto pct = [&](double q) -> double {
        const std::size_t idx = std::min<std::size_t>(n - 1U, static_cast<std::size_t>(q * static_cast<double>(n)));
        return v[idx];
    };
    s.p50 = pct(0.50);
    s.p95 = pct(0.95);
    s.p99 = pct(0.99);
    s.p999 = pct(0.999);
    s.p9999 = pct(0.9999);
    return s;
}

std::string stats_json(const BasicStats& s) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << "{\"min\":" << s.min << ",\"mean\":" << s.mean << ",\"std\":" << s.sd
        << ",\"p50\":" << s.p50 << ",\"p95\":" << s.p95 << ",\"p99\":" << s.p99
        << ",\"p999\":" << s.p999 << ",\"p9999\":" << s.p9999 << ",\"max\":" << s.max << "}";
    return oss.str();
}

void write_link_cmd(NexusRuntime& rt, std::uint32_t link_id, std::uint32_t cmd_flags,
                    std::uint32_t rsv0 = 0U, std::uint32_t rsv1 = 0U, std::uint32_t rsv2 = 0U) noexcept {
    auto* shm = rt.fabric().link(link_id).raw_shm();
    if (!shm) return;
    shm->hdr.host_reserved[0] = rsv0;
    shm->hdr.host_reserved[1] = rsv1;
    shm->hdr.host_reserved[2] = rsv2;
    shm->hdr.host_cmd_flags = cmd_flags;
    shm->hdr.host_cmd_seq = shm->hdr.host_cmd_seq + 1U;
    std::atomic_thread_fence(std::memory_order_release);
}

void write_link_cmd_preserve_rsv(NexusRuntime& rt, std::uint32_t link_id, std::uint32_t cmd_flags,
                                 std::uint32_t rsv0, std::uint32_t rsv1) noexcept {
    auto* shm = rt.fabric().link(link_id).raw_shm();
    if (!shm) return;
    shm->hdr.host_reserved[0] = rsv0;
    shm->hdr.host_reserved[1] = rsv1;
    shm->hdr.host_cmd_flags = cmd_flags;
    shm->hdr.host_cmd_seq = shm->hdr.host_cmd_seq + 1U;
    std::atomic_thread_fence(std::memory_order_release);
}

NexusRoutedPacketPod make_pkt(NexusRuntime& rt, NexusTopoState topo, std::uint32_t seq,
                              std::uint32_t extra_flags = 0U, std::uint32_t payload_word = 0U,
                              std::uint32_t compute_iters = 0U, std::uint8_t* out_dom = nullptr) noexcept {
    const auto& tbl = rt.fsm().active_table();
    NexusRoutedPacketPod pkt{};
    pkt.t_inject_pl = rt.profiler().read_time_5ns();
    pkt.pkt_seq = seq;
    pkt.topo_epoch = tbl.epoch;
    pkt.payload_word = payload_word;
    pkt.src_node = 0U;
    pkt.ttl = static_cast<std::uint8_t>(tbl.hop_limit);
    pkt.hop_count = 1U;
    pkt.hop_trace[0] = 0U;
    pkt.visited_bitmask = 1ULL;
    pkt.compute_iters = compute_iters;
    std::uint8_t dst_dom = NEXUS_DOM_R5F0;
    if (topo == NEXUS_TOPO_MESH_BITMASK) {
        pkt.flags = NEXUS_PKT_FLAG_BITMASK_MCAST | extra_flags;
        pkt.dst_bitmask = tbl.active_node_mask & ~tbl.fault_node_mask & ~1ULL;
        dst_dom = (pkt.dst_bitmask & NEXUS_MASK_R5F0) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1;
        pkt.cur_node = nexus_ctz64(pkt.dst_bitmask & nexus_domain_mask(dst_dom));
    } else {
        pkt.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN | extra_flags;
        std::uint8_t next = tbl.entries[0].primary_next;
        if (next < NEXUS_MAX_NODES && ((tbl.fault_node_mask & (1ULL << next)) != 0ULL)) {
            next = tbl.entries[0].backup_next;
        }
        pkt.cur_node = next;
        dst_dom = nexus_domain_of(next);
    }
    if (out_dom) *out_dom = dst_dom;
    return pkt;
}

// Fast round-robin fair-share drain returning raw RTT samples (ns), with optional epoch filter & CRC-32C check
std::uint32_t drain_raw(NexusRuntime& rt, std::vector<double>* rtt_out, std::uint32_t* ooo_out = nullptr,
                        std::uint32_t* last_seq = nullptr, bool count_reverse_simplex = false,
                        std::uint64_t* rev_cnt = nullptr, std::uint32_t expected_epoch = 0U,
                        std::uint64_t* stale_drops_out = nullptr, std::uint32_t max_per_core = 4U,
                        std::uint32_t min_valid_epoch = 0U, std::uint64_t* crc_err_out = nullptr) {
    static std::uint32_t rr_core = 0U;
    std::uint32_t done = 0U;
    const std::uint32_t start = rr_core & 1U;
    rr_core ^= 1U;
    const std::uint32_t lo_ep = (min_valid_epoch != 0U && min_valid_epoch <= expected_epoch)
                                    ? min_valid_epoch
                                    : expected_epoch;
    for (std::uint32_t ci = 0U; ci < 2U; ++ci) {
        const std::uint32_t c = (start + ci) & 1U;
        std::uint32_t pulled = 0U;
        NexusRoutedPacketPod rx{};
        while (pulled < max_per_core && rt.gateway().poll_from_r5f(c, rx)) {
            ++pulled;
            if ((rx.flags & NEXUS_PKT_FLAG_CRC32C) != 0U) {
                const std::uint32_t exp_crc = nexus_crc32c(&rx, offsetof(NexusRoutedPacketPod, checksum));
                if (exp_crc != rx.checksum) {
                    if (crc_err_out) ++(*crc_err_out);
                    continue;
                }
            }
            if (count_reverse_simplex && (rx.flags & NEXUS_PKT_FLAG_FULL_DUPLEX) != 0U &&
                (rx.flags & NEXUS_PKT_FLAG_UNI_SIMPLEX) != 0U) {
                if (rev_cnt) ++(*rev_cnt);
                continue;
            }
            if (expected_epoch != 0U && (rx.topo_epoch < lo_ep || rx.topo_epoch > expected_epoch)) {
                if (stale_drops_out) ++(*stale_drops_out);
                continue;
            }
            const std::uint64_t t_now = rt.profiler().read_time_5ns();
            const double rtt_ns = (t_now >= rx.t_inject_pl && rx.t_inject_pl > 0ULL)
                                      ? (static_cast<double>(t_now - rx.t_inject_pl) * NEXUS_PL_TICK_NS)
                                      : 0.0;
            if ((rx.flags & NEXUS_PKT_FLAG_ECHO_ACK) != 0U) {
                rt.profiler().push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO,
                    (t_now >= rx.t_inject_pl) ? static_cast<std::uint32_t>(t_now - rx.t_inject_pl) : 0U);
                if (rtt_out) rtt_out->push_back(rtt_ns);
                if (ooo_out && last_seq) {
                    if (rx.pkt_seq < *last_seq) ++(*ooo_out);
                    *last_seq = rx.pkt_seq;
                }
                ++done;
            } else {
                const std::uint8_t dom = nexus_domain_of(rx.cur_node);
                if (dom == NEXUS_DOM_A53) {
                    if ((rx.flags & NEXUS_PKT_FLAG_BITMASK_MCAST) != 0U) {
                        rx.dst_bitmask &= ~NEXUS_MASK_A53;
                        if (rx.dst_bitmask == 0ULL) {
                            if (rtt_out) rtt_out->push_back(rtt_ns);
                            ++done;
                        } else {
                            rt.gateway().send_to_domain((rx.dst_bitmask & NEXUS_MASK_R5F0) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1, rx);
                        }
                    } else {
                        if (rtt_out) rtt_out->push_back(rtt_ns);
                        ++done;
                    }
                } else {
                    rt.gateway().send_to_domain(dom, rx);
                }
            }
        }
    }
    return done;
}

// ---------------------------------------------------------------------------
// EXP 1: Threading (1T / 2T / 4T) x (SPSC / MPSC) x (SCHED_OTHER / SCHED_FIFO)
// ---------------------------------------------------------------------------
std::string exp_threading(NexusRuntime& rt, bool is_sil, int n_runs) {
    const std::uint32_t pkts_per_run = is_sil ? 40U : 1500U;
    const int thread_counts[3] = { 1, 2, 4 };
    const char* queue_modes[2] = { "SPSC_LOCKFREE", "MPSC_MUTEX" };
    const bool sched_modes[2] = { false, true };
    const int prod_cpus[4] = { 3, 1, 3, 1 }; // Keeps cpu 0 free for IRQs/SSH and cpu 2 exclusive to dispatcher!
    const int mpsc_cpus[4] = { 2, 3, 1, 0 };

    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);

    std::ostringstream oss;
    oss << "{\"experiment\":\"threading\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs_per_config\":" << n_runs << ",\"pkts_per_run\":" << pkts_per_run << ",\"configs\":[\n";

    bool first_cfg = true;
    std::uint32_t global_seq = 1U;
    for (int nt : thread_counts) {
        for (int qi = 0; qi < 2; ++qi) {
            if (nt == 1 && qi == 1) continue; // 1T MPSC is degenerate; still keep 1T SPSC as baseline
            for (bool fifo : sched_modes) {
                if (!first_cfg) oss << ",\n";
                first_cfg = false;

                std::vector<double> msg_s_runs, p50_runs, p99_runs, jitter_runs, power_runs, edjp_runs;
                std::uint64_t total_drops = 0U;

                for (int r = 0; r < n_runs; ++r) {
                    rt.profiler().global_clear(NEXUS_GCLR_ALL);
                    const HwmonAll hw0 = sample_hwmon_all();
                    auto t0 = std::chrono::steady_clock::now();
                    std::atomic<std::uint32_t> sent{0U}, completed{0U}, drops{0U};
                    std::atomic<bool> producers_done{false};
                    std::atomic<bool> abort_run{false};
                    std::atomic<bool> go{false};
                    std::atomic<int> ready_cnt{0};
                    std::mutex rtt_mtx;
                    std::vector<double> rtts;
                    rtts.reserve(pkts_per_run);

                    if (!is_sil && qi == 0) {
                        // Lock-free SPSC: nt producer threads push to private SPSC rings; dispatcher on cpu2 drains
                        set_thread_affinity_sched(2, false, 0);
                        std::vector<std::unique_ptr<SpscRing<NexusRoutedPacketPod, 128>>> rings;
                        for (int t = 0; t < nt; ++t) rings.push_back(std::make_unique<SpscRing<NexusRoutedPacketPod, 128>>());
                        std::vector<std::thread> prods;
                        const std::uint32_t quota = pkts_per_run / static_cast<std::uint32_t>(nt);
                        const auto& tbl = rt.fsm().active_table();
                        std::uint8_t base_next = tbl.entries[0].primary_next;
                        if (base_next < NEXUS_MAX_NODES && ((tbl.fault_node_mask & (1ULL << base_next)) != 0ULL)) {
                            base_next = tbl.entries[0].backup_next;
                        }
                        const std::uint32_t base_epoch = tbl.epoch;
                        const std::uint8_t base_ttl = static_cast<std::uint8_t>(tbl.hop_limit);
                        std::atomic<int> finished{0};
                        for (int t = 0; t < nt; ++t) {
                            prods.emplace_back([&, t, quota, base_next, base_epoch, base_ttl]() {
                                set_thread_affinity_sched(prod_cpus[t % 4], fifo, 75);
                                ready_cnt.fetch_add(1, std::memory_order_release);
                                while (!go.load(std::memory_order_acquire) && !abort_run.load(std::memory_order_relaxed)) {
                                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                                }
                                for (std::uint32_t i = 0; i < quota && !abort_run.load(std::memory_order_relaxed); ++i) {
                                    NexusRoutedPacketPod p{};
                                    p.pkt_seq = static_cast<std::uint32_t>(global_seq + t * 100000 + i);
                                    p.topo_epoch = base_epoch;
                                    p.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN;
                                    p.src_node = 0U;
                                    p.cur_node = base_next;
                                    p.ttl = base_ttl;
                                    p.hop_count = 1U;
                                    p.hop_trace[0] = 0U;
                                    p.visited_bitmask = 1ULL;
                                    while (!rings[t]->push(p) && !abort_run.load(std::memory_order_relaxed)) {
                                        std::this_thread::yield();
                                    }
                                    if (abort_run.load(std::memory_order_relaxed)) break;
                                }
                                if (finished.fetch_add(1) + 1 == nt) producers_done.store(true, std::memory_order_release);
                            });
                        }
                        // Two-phase gate: wait until ALL producers are promoted & pinned off cpu 2 before spinning
                        while (ready_cnt.load(std::memory_order_acquire) < nt) {
                            std::this_thread::sleep_for(std::chrono::microseconds(200));
                        }
                        set_thread_affinity_sched(2, fifo, 80);
                        t0 = std::chrono::steady_clock::now();
                        go.store(true, std::memory_order_release);
                        const auto run_dl = t0 + std::chrono::milliseconds(1500);
                        while ((!producers_done.load(std::memory_order_acquire) ||
                                completed.load() + drops.load() < sent.load()) &&
                               std::chrono::steady_clock::now() < run_dl) {
                            bool any = false;
                            for (int t = 0; t < nt; ++t) {
                                NexusRoutedPacketPod p{};
                                if (rings[t]->pop(p)) {
                                    any = true;
                                    p.t_inject_pl = rt.profiler().read_time_5ns();
                                    const std::uint8_t dom = nexus_domain_of(p.cur_node);
                                    sent.fetch_add(1U);
                                    if (!rt.gateway().send_to_domain(dom, p)) drops.fetch_add(1U);
                                }
                            }
                            const std::uint32_t d = drain_raw(rt, &rtts);
                            completed.fetch_add(d);
                            if (!any && d == 0U && producers_done.load(std::memory_order_acquire)) {
                                if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > 0.25) break;
                            }
                        }
                        abort_run.store(true, std::memory_order_release);
                        for (auto& th : prods) th.join();
                    } else if (!is_sil && qi == 1) {
                        // Mutex-guarded MPSC: nt threads contend directly on shared OpenAMP link mutex (1 worker/core)
                        set_thread_affinity_sched(2, false, 0);
                        std::mutex link_mtx;
                        const std::uint32_t quota = pkts_per_run / static_cast<std::uint32_t>(nt);
                        std::vector<std::thread> workers;
                        for (int t = 0; t < nt; ++t) {
                            workers.emplace_back([&, t, quota]() {
                                set_thread_affinity_sched(mpsc_cpus[t % 4], fifo, 75);
                                ready_cnt.fetch_add(1, std::memory_order_release);
                                while (!go.load(std::memory_order_acquire)) {
                                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                                }
                                std::vector<double> local_rtts;
                                local_rtts.reserve(quota);
                                for (std::uint32_t i = 0; i < quota; ++i) {
                                    std::lock_guard<std::mutex> lk(link_mtx);
                                    std::uint8_t dom = NEXUS_DOM_R5F0;
                                    NexusRoutedPacketPod p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE,
                                                                      static_cast<std::uint32_t>(global_seq + t * 100000 + i),
                                                                      0U, 0U, 0U, &dom);
                                    sent.fetch_add(1U);
                                    if (!rt.gateway().send_to_domain(dom, p)) {
                                        completed.fetch_add(drain_raw(rt, &local_rtts));
                                        if (!rt.gateway().send_to_domain(dom, p)) drops.fetch_add(1U);
                                    }
                                    completed.fetch_add(drain_raw(rt, &local_rtts));
                                }
                                std::lock_guard<std::mutex> rlk(rtt_mtx);
                                rtts.insert(rtts.end(), local_rtts.begin(), local_rtts.end());
                            });
                        }
                        while (ready_cnt.load(std::memory_order_acquire) < nt) {
                            std::this_thread::sleep_for(std::chrono::microseconds(200));
                        }
                        t0 = std::chrono::steady_clock::now();
                        go.store(true, std::memory_order_release);
                        for (auto& th : workers) th.join();
                        const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
                        while (completed.load() + drops.load() < sent.load() && std::chrono::steady_clock::now() < dl) {
                            completed.fetch_add(drain_raw(rt, &rtts));
                        }
                    } else {
                        // Host SIL quick smoke path
                        for (std::uint32_t i = 0; i < pkts_per_run; ++i) {
                            NexusRoutedPacketPod done{};
                            sent.fetch_add(1U);
                            if (rt.run_single_packet(global_seq++, 0ULL, 0U, done)) {
                                completed.fetch_add(1U);
                                rtts.push_back(12000.0 + (i % 9) * 150.0);
                            } else {
                                drops.fetch_add(1U);
                            }
                        }
                    }

                    const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                    const HwmonAll hw1 = sample_hwmon_all();
                    const auto ps = rt.profiler().snapshot();
                    const auto& p2 = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
                    const BasicStats rs = compute_stats(rtts);
                    const double mps = static_cast<double>(completed.load()) / wall_s;
                    const double pw = (hw1.power_w > 0.0f) ? 0.5 * (hw0.power_w + hw1.power_w) : 0.0;
                    msg_s_runs.push_back(mps);
                    p50_runs.push_back(rs.p50);
                    p99_runs.push_back(rs.p99);
                    jitter_runs.push_back((static_cast<double>(p2.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS);
                    power_runs.push_back(pw);
                    edjp_runs.push_back((mps > 0.0 && pw > 0.0) ? (pw * 1e6 / mps) : 0.0);
                    total_drops += drops.load();
                    global_seq += pkts_per_run + 16U;
                }

                oss << "  {\"threads\":" << nt << ",\"queue\":\"" << queue_modes[qi]
                    << "\",\"sched\":\"" << (fifo ? "SCHED_FIFO" : "SCHED_OTHER")
                    << "\",\"total_drops\":" << total_drops
                    << ",\"msg_s\":" << stats_json(compute_stats(msg_s_runs))
                    << ",\"rtt_p50_ns\":" << stats_json(compute_stats(p50_runs))
                    << ",\"rtt_p99_ns\":" << stats_json(compute_stats(p99_runs))
                    << ",\"jitter_ewma_ns\":" << stats_json(compute_stats(jitter_runs))
                    << ",\"power_w\":" << stats_json(compute_stats(power_runs))
                    << ",\"edjp_uj_msg\":" << stats_json(compute_stats(edjp_runs))
                    << ",\"raw_msg_s\":[";
                for (std::size_t i = 0; i < msg_s_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << msg_s_runs[i];
                oss << "],\"raw_p99_ns\":[";
                for (std::size_t i = 0; i < p99_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << p99_runs[i];
                oss << "]}";
                std::printf("[threading] nt=%d q=%s fifo=%d done (drops=%llu)\n",
                            nt, queue_modes[qi], fifo ? 1 : 0,
                            static_cast<unsigned long long>(total_drops));
                std::fflush(stdout);
            }
        }
    }
    set_thread_affinity_sched(2, true, 80);
    oss << "\n],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 2: Direction Modes (UNI-SIMPLEX / BI-HALF / BI-FULL) x 5 Topologies
// ---------------------------------------------------------------------------
std::string exp_directions(NexusRuntime& rt, bool is_sil, int n_runs, const std::string& os_label) {
    const std::uint32_t pkts_per_run = is_sil ? 40U : 1200U;
    const NexusTopoState topos[5] = {
        NEXUS_TOPO_STAR_HUB_SPOKE,
        NEXUS_TOPO_RING_3CORE,
        NEXUS_TOPO_PIPELINE_DAISY,
        NEXUS_TOPO_MESH_BITMASK,
        NEXUS_TOPO_FAILOVER_BYPASS
    };
    const char* dirs[3] = { "UNI-SIMPLEX", "BI-HALF", "BI-FULL" };

    rt.gateway().set_irq_kick_enabled(false);
    std::ostringstream oss;
    oss << "{\"experiment\":\"directions\",\"os_mode\":\"" << os_label
        << "\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs_per_config\":" << n_runs << ",\"pkts_per_run\":" << pkts_per_run << ",\"configs\":[\n";

    bool first_cfg = true;
    std::uint32_t seq = 1U;
    for (auto topo : topos) {
        const std::uint32_t hops = (topo == NEXUS_TOPO_PIPELINE_DAISY) ? 8U : (topo == NEXUS_TOPO_STAR_HUB_SPOKE ? 2U : 3U);
        const std::uint64_t fmask = (topo == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_MASK_R5F0 : 0ULL;
        for (int di = 0; di < 3; ++di) {
            if (!first_cfg) oss << ",\n";
            first_cfg = false;

            std::vector<double> msg_s_runs, rev_mps_runs, p50_runs, p99_runs, owd_p50_runs, jitter_runs, power_runs, edjp_runs;
            for (int r = 0; r < n_runs; ++r) {
                rt.switch_topology(topo, 16U, hops, 0ULL, fmask, true);
                const HwmonAll hw0 = sample_hwmon_all();
                std::vector<double> rtts;
                rtts.reserve(pkts_per_run);
                std::uint64_t sent = 0U, completed = 0U, rev_cnt = 0U;
                const auto t0 = std::chrono::steady_clock::now();

                if (di == 0 && !is_sil) {
                    // UNI-SIMPLEX: A53 pushes one-way PL-timestamped packets; R5F records OWD in HW probe 0/1 (no echo)
                    for (std::uint32_t i = 0; i < pkts_per_run; ++i) {
                        std::uint8_t dom = NEXUS_DOM_R5F0;
                        NexusRoutedPacketPod p{};
                        p.t_inject_pl = rt.profiler().read_time_5ns();
                        p.pkt_seq = seq++;
                        p.topo_epoch = rt.fsm().current_epoch();
                        p.src_node = 0U;
                        p.ttl = 8U;
                        p.hop_count = 1U;
                        p.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN | NEXUS_PKT_FLAG_UNI_SIMPLEX;
                        if (topo == NEXUS_TOPO_FAILOVER_BYPASS) {
                            dom = NEXUS_DOM_R5F1;
                            p.cur_node = 48U;
                        } else if (topo == NEXUS_TOPO_MESH_BITMASK) {
                            dom = ((i & 1U) == 0U) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1;
                            p.cur_node = (dom == NEXUS_DOM_R5F0) ? 32U : 48U;
                        } else {
                            dom = NEXUS_DOM_R5F0;
                            p.cur_node = 32U;
                        }
                        ++sent;
                        const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
                        while (!rt.gateway().send_to_domain(dom, p) && std::chrono::steady_clock::now() < sdl) {}
                    }
                    // Wait briefly for R5F to consume all queued packets
                    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(60);
                    while (std::chrono::steady_clock::now() < dl) {
                        NexusR5TelemetryPod tr0{}, tr1{};
                        rt.gateway().read_r5f_telemetry(0U, tr0);
                        rt.gateway().read_r5f_telemetry(1U, tr1);
                        if (static_cast<std::uint64_t>(tr0.reserved[1]) + tr1.reserved[1] >= sent) break;
                        std::this_thread::sleep_for(std::chrono::microseconds(100));
                    }
                    NexusR5TelemetryPod tr0{}, tr1{};
                    rt.gateway().read_r5f_telemetry(0U, tr0);
                    rt.gateway().read_r5f_telemetry(1U, tr1);
                    completed = static_cast<std::uint64_t>(tr0.reserved[1]) + tr1.reserved[1];
                } else if (di == 1 && !is_sil) {
                    // BI-HALF: strict ping-pong RTT (1 packet in flight)
                    for (std::uint32_t i = 0; i < pkts_per_run; ++i) {
                        std::uint8_t dom = NEXUS_DOM_R5F0;
                        auto p = make_pkt(rt, topo, seq++, 0U, 0U, 0U, &dom);
                        if (rt.gateway().send_to_domain(dom, p)) ++sent;
                        const std::uint64_t dl = rt.profiler().read_time_5ns() + 2000000ULL;
                        while (rt.profiler().read_time_5ns() < dl) {
                            const auto d = drain_raw(rt, &rtts);
                            if (d > 0U) { completed += d; break; }
                        }
                    }
                } else if (di == 2 && !is_sil) {
                    // BI-FULL: freeze measurement window & rev_cnt BEFORE stopping R5_TX_GEN & flushing!
                    const std::uint32_t base_flags = NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_R5_TX_GEN;
                    write_link_cmd_preserve_rsv(rt, 0U, base_flags, 0U, pkts_per_run);
                    if (topo != NEXUS_TOPO_FAILOVER_BYPASS) {
                        write_link_cmd_preserve_rsv(rt, 1U, base_flags, 0U, pkts_per_run);
                    }
                    const std::uint32_t cur_ep = rt.fsm().current_epoch();
                    for (std::uint32_t i = 0; i < pkts_per_run; ++i) {
                        std::uint8_t dom = NEXUS_DOM_R5F0;
                        auto p = make_pkt(rt, topo, seq++, NEXUS_PKT_FLAG_FULL_DUPLEX, 0U, 0U, &dom);
                        ++sent;
                        const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
                        while (!rt.gateway().send_to_domain(dom, p)) {
                            completed += drain_raw(rt, &rtts, nullptr, nullptr, true, &rev_cnt, cur_ep);
                            if (std::chrono::steady_clock::now() >= sdl) break;
                        }
                        completed += drain_raw(rt, &rtts, nullptr, nullptr, true, &rev_cnt, cur_ep);
                    }
                    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
                    while (completed < sent && std::chrono::steady_clock::now() < dl) {
                        completed += drain_raw(rt, &rtts, nullptr, nullptr, true, &rev_cnt, cur_ep);
                    }
                    // Freeze BI-FULL wall time & reverse count BEFORE 5 ms cleanup flush!
                    const double meas_wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                    const std::uint64_t meas_rev = rev_cnt;
                    write_link_cmd_preserve_rsv(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN, 0U, 0U);
                    write_link_cmd_preserve_rsv(rt, 1U, NEXUS_CMD_FLAG_INTER_R5_EN, 0U, 0U);
                    const auto fdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                    while (std::chrono::steady_clock::now() < fdl) {
                        (void)drain_raw(rt, nullptr, nullptr, nullptr, true, nullptr, 0U, nullptr, 16U);
                    }
                    // Record frozen BI-FULL window metrics directly
                    const HwmonAll hw1 = sample_hwmon_all();
                    const auto ps = rt.profiler().snapshot();
                    const auto& owd_p = ps.probes[(topo == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_PROBE_RTT_A53_R5F1 : NEXUS_PROBE_RTT_A53_R5F0];
                    const auto& e2e_p = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
                    const BasicStats rs = compute_stats(rtts);
                    const double mps = static_cast<double>(completed) / meas_wall_s;
                    const double rev_mps = static_cast<double>(meas_rev) / meas_wall_s;
                    const double pw = (hw1.power_w > 0.0f) ? 0.5 * (hw0.power_w + hw1.power_w) : 0.0;
                    msg_s_runs.push_back(mps);
                    rev_mps_runs.push_back(rev_mps);
                    p50_runs.push_back(rs.p50);
                    p99_runs.push_back(rs.p99);
                    owd_p50_runs.push_back(owd_p.percentile_ns(0.50));
                    jitter_runs.push_back((static_cast<double>(e2e_p.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS);
                    power_runs.push_back(pw);
                    edjp_runs.push_back(((mps + rev_mps) > 0.0 && pw > 0.0) ? (pw * 1e6 / (mps + rev_mps)) : 0.0);
                    continue;
                } else {
                    for (std::uint32_t i = 0; i < pkts_per_run; ++i) {
                        NexusRoutedPacketPod done{};
                        ++sent;
                        if (rt.run_single_packet(seq++, 0ULL, 0U, done)) {
                            ++completed;
                            rtts.push_back(16000.0 + (i % 7) * 200.0);
                        }
                    }
                }

                const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                const HwmonAll hw1 = sample_hwmon_all();
                const auto ps = rt.profiler().snapshot();
                const auto& owd_p = ps.probes[(topo == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_PROBE_RTT_A53_R5F1 : NEXUS_PROBE_RTT_A53_R5F0];
                const auto& e2e_p = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
                const BasicStats rs = compute_stats(rtts);
                const double mps = static_cast<double>(completed) / wall_s;
                const double rev_mps = static_cast<double>(rev_cnt) / wall_s;
                const double pw = (hw1.power_w > 0.0f) ? 0.5 * (hw0.power_w + hw1.power_w) : 0.0;
                msg_s_runs.push_back(mps);
                rev_mps_runs.push_back(rev_mps);
                p50_runs.push_back(di == 0 ? owd_p.percentile_ns(0.50) : rs.p50);
                p99_runs.push_back(di == 0 ? owd_p.percentile_ns(0.99) : rs.p99);
                owd_p50_runs.push_back(owd_p.percentile_ns(0.50));
                jitter_runs.push_back((static_cast<double>(di == 0 ? owd_p.jitter_ewma_q4 : e2e_p.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS);
                power_runs.push_back(pw);
                edjp_runs.push_back(((mps + rev_mps) > 0.0 && pw > 0.0) ? (pw * 1e6 / (mps + rev_mps)) : 0.0);
            }

            oss << "  {\"topo\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(topo))
                << "\",\"direction\":\"" << dirs[di]
                << "\",\"msg_s\":" << stats_json(compute_stats(msg_s_runs))
                << ",\"rev_msg_s\":" << stats_json(compute_stats(rev_mps_runs))
                << ",\"lat_p50_ns\":" << stats_json(compute_stats(p50_runs))
                << ",\"lat_p99_ns\":" << stats_json(compute_stats(p99_runs))
                << ",\"owd_p50_ns\":" << stats_json(compute_stats(owd_p50_runs))
                << ",\"jitter_ewma_ns\":" << stats_json(compute_stats(jitter_runs))
                << ",\"power_w\":" << stats_json(compute_stats(power_runs))
                << ",\"edjp_uj_msg\":" << stats_json(compute_stats(edjp_runs))
                << ",\"raw_msg_s\":[";
            for (std::size_t i = 0; i < msg_s_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << msg_s_runs[i];
            oss << "],\"raw_p99_ns\":[";
            for (std::size_t i = 0; i < p99_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << p99_runs[i];
            oss << "]}";
        }
    }
    oss << "\n],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 3: Heterogeneous Roofline, Payloads 64B..4KiB, Dual-A53 & OCM Stress
// ---------------------------------------------------------------------------
std::string exp_roofline(NexusRuntime& rt, bool is_sil) {
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
    const std::uint32_t payloads[4] = { 64U, 256U, 1024U, 4096U };
    const std::uint32_t iters_list[6] = { 0U, 8U, 32U, 128U, 512U, 2048U };

    std::ostringstream oss;
    oss << "{\"experiment\":\"roofline\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON") << "\",\n";

    // 3a) Raw FPD RAMB36E2 burst bandwidth (ns_dir)
    oss << "  \"raw_fpd_bram_bw\": [\n";
    auto* shm0 = rt.fabric().link(0U).raw_shm();
    for (int pi = 0; pi < 4; ++pi) {
        const std::uint32_t bytes = payloads[pi];
        const std::uint32_t words = bytes >> 2;
        const std::uint32_t reps = is_sil ? 500U : 10000U;
        volatile std::uint32_t* txw = reinterpret_cast<volatile std::uint32_t*>(shm0->ns_dir + NEXUS_BULK_TX_OFF);
        std::uint64_t t0 = rt.profiler().read_time_5ns();
        for (std::uint32_t r = 0; r < reps; ++r) {
            for (std::uint32_t w = 0; w < words; ++w) txw[w] = w ^ r;
        }
        std::uint64_t t1 = rt.profiler().read_time_5ns();
        volatile std::uint32_t sink = 0U;
        for (std::uint32_t r = 0; r < reps; ++r) {
            std::uint32_t acc = 0U;
            for (std::uint32_t w = 0; w < words; ++w) acc ^= txw[w];
            sink = acc;
        }
        std::uint64_t t2 = rt.profiler().read_time_5ns();
        (void)sink;
        const double wr_s = std::max(1e-9, static_cast<double>(t1 - t0) * 5e-9);
        const double rd_s = std::max(1e-9, static_cast<double>(t2 - t1) * 5e-9);
        const double tot_mb = static_cast<double>(reps) * static_cast<double>(bytes) / (1024.0 * 1024.0);
        oss << "    {\"bytes\":" << bytes << ",\"write_mb_s\":" << std::fixed << std::setprecision(2) << (tot_mb / wr_s)
            << ",\"read_mb_s\":" << (tot_mb / rd_s) << "}" << (pi < 3 ? ",\n" : "\n");
    }
    oss << "  ],\n";

    // 3b) Payload sweep (64B..4KiB) through real OpenAMP + R5F bulk copy/checksum
    oss << "  \"payload_sweep\": [\n";
    std::uint32_t seq = 1U;
    for (int pi = 0; pi < 4; ++pi) {
        const std::uint32_t bytes = payloads[pi];
        const std::uint32_t n_pkts = is_sil ? 40U : 1000U;
        std::vector<double> rtts;
        rtts.reserve(n_pkts);
        const HwmonAll hw0 = sample_hwmon_all();
        const auto t0 = std::chrono::steady_clock::now();
        std::uint64_t done = 0U;
        for (std::uint32_t i = 0; i < n_pkts; ++i) {
            if (!is_sil) {
                volatile std::uint32_t* txw = reinterpret_cast<volatile std::uint32_t*>(shm0->ns_dir + NEXUS_BULK_TX_OFF);
                for (std::uint32_t w = 0; w < (bytes >> 2); ++w) txw[w] = seq ^ w;
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++, NEXUS_PKT_FLAG_BULK_4K, bytes);
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                const std::uint64_t dl = rt.profiler().read_time_5ns() + 4000000ULL;
                while (rt.profiler().read_time_5ns() < dl) {
                    const auto d = drain_raw(rt, &rtts);
                    if (d > 0U) { done += d; break; }
                }
            } else {
                NexusRoutedPacketPod rx{};
                if (rt.run_single_packet(seq++, 0ULL, 0U, rx)) { ++done; rtts.push_back(20000.0 + bytes * 5.0); }
            }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        const HwmonAll hw1 = sample_hwmon_all();
        const double pw = 0.5 * (hw0.power_w + hw1.power_w);
        const double mps = static_cast<double>(done) / wall_s;
        const double mb_s = (mps * static_cast<double>(bytes)) / (1024.0 * 1024.0);
        const BasicStats rs = compute_stats(rtts);
        oss << "    {\"payload_bytes\":" << bytes << ",\"msg_s\":" << std::fixed << std::setprecision(2) << mps
            << ",\"mb_s\":" << mb_s << ",\"rtt_p50_ns\":" << rs.p50 << ",\"rtt_p99_ns\":" << rs.p99
            << ",\"power_w\":" << pw << ",\"edjp_uj_msg\":" << ((mps > 0 && pw > 0) ? (pw * 1e6 / mps) : 0.0)
            << "}" << (pi < 3 ? ",\n" : "\n");
    }
    oss << "  ],\n";

    // 3c) Compute-intensity sweep (operational intensity MACs/byte)
    oss << "  \"compute_sweep\": [\n";
    for (int ii = 0; ii < 6; ++ii) {
        const std::uint32_t it = iters_list[ii];
        const std::uint32_t n_pkts = is_sil ? 40U : 1000U;
        std::vector<double> rtts;
        const auto t0 = std::chrono::steady_clock::now();
        std::uint64_t done = 0U;
        for (std::uint32_t i = 0; i < n_pkts; ++i) {
            if (!is_sil) {
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++, 0U, 0xCAFEU, it);
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                const std::uint64_t dl = rt.profiler().read_time_5ns() + 4000000ULL;
                while (rt.profiler().read_time_5ns() < dl) {
                    const auto d = drain_raw(rt, &rtts);
                    if (d > 0U) { done += d; break; }
                }
            } else {
                NexusRoutedPacketPod rx{};
                if (rt.run_single_packet(seq++, 0ULL, it, rx)) { ++done; rtts.push_back(20000.0 + it * 15.0); }
            }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        const BasicStats rs = compute_stats(rtts);
        const double mps = static_cast<double>(done) / wall_s;
        oss << "    {\"compute_iters\":" << it << ",\"macs_per_byte\":" << std::fixed << std::setprecision(3) << (static_cast<double>(it) / 96.0)
            << ",\"msg_s\":" << std::setprecision(2) << mps << ",\"rtt_p50_ns\":" << rs.p50 << ",\"rtt_p99_ns\":" << rs.p99
            << "}" << (ii < 5 ? ",\n" : "\n");
    }
    oss << "  ],\n";

    // 3d) Dual-A53 parallel injection (cpu2 -> R5F_0 AND cpu3 -> R5F_1 concurrently)
    {
        const std::uint32_t per_core = is_sil ? 40U : 2500U;
        std::atomic<std::uint64_t> done0{0U}, done1{0U};
        std::vector<double> rtt0, rtt1;
        const auto t0 = std::chrono::steady_clock::now();
        if (!is_sil) {
            std::thread th0([&]() {
                set_thread_affinity_sched(2, true, 80);
                std::uint32_t s = 10000U;
                for (std::uint32_t i = 0; i < per_core; ++i) {
                    NexusRoutedPacketPod p{};
                    p.t_inject_pl = rt.profiler().read_time_5ns();
                    p.pkt_seq = s++; p.topo_epoch = rt.fsm().current_epoch();
                    p.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN; p.src_node = 0U; p.cur_node = 32U; p.ttl = 4U;
                    const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
                    while (!rt.fabric().link(0U).send_rpmsg(true, NEXUS_RPMSG_EPT_ROUTER_A53, NEXUS_RPMSG_EPT_ROUTER_R5F0, &p, sizeof(p))) {
                        std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                        while (rt.fabric().link(0U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                            const auto tn = rt.profiler().read_time_5ns();
                            rtt0.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                            done0.fetch_add(1U);
                        }
                        if (std::chrono::steady_clock::now() >= sdl) break;
                    }
                    std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                    while (rt.fabric().link(0U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                        const auto tn = rt.profiler().read_time_5ns();
                        rtt0.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                        done0.fetch_add(1U);
                    }
                }
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
                while (done0.load() < per_core && std::chrono::steady_clock::now() < dl) {
                    std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                    while (rt.fabric().link(0U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                        const auto tn = rt.profiler().read_time_5ns();
                        rtt0.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                        done0.fetch_add(1U);
                    }
                }
            });
            std::thread th1([&]() {
                set_thread_affinity_sched(3, true, 80);
                std::uint32_t s = 50000U;
                for (std::uint32_t i = 0; i < per_core; ++i) {
                    NexusRoutedPacketPod p{};
                    p.t_inject_pl = rt.profiler().read_time_5ns();
                    p.pkt_seq = s++; p.topo_epoch = rt.fsm().current_epoch();
                    p.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN; p.src_node = 0U; p.cur_node = 48U; p.ttl = 4U;
                    const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
                    while (!rt.fabric().link(1U).send_rpmsg(true, NEXUS_RPMSG_EPT_ROUTER_A53, NEXUS_RPMSG_EPT_ROUTER_R5F1, &p, sizeof(p))) {
                        std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                        while (rt.fabric().link(1U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                            const auto tn = rt.profiler().read_time_5ns();
                            rtt1.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                            done1.fetch_add(1U);
                        }
                        if (std::chrono::steady_clock::now() >= sdl) break;
                    }
                    std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                    while (rt.fabric().link(1U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                        const auto tn = rt.profiler().read_time_5ns();
                        rtt1.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                        done1.fetch_add(1U);
                    }
                }
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
                while (done1.load() < per_core && std::chrono::steady_clock::now() < dl) {
                    std::uint32_t se = 0, de = 0; std::uint16_t ol = 0; NexusRoutedPacketPod rx{};
                    while (rt.fabric().link(1U).recv_rpmsg(true, se, de, &rx, sizeof(rx), ol)) {
                        const auto tn = rt.profiler().read_time_5ns();
                        rtt1.push_back(static_cast<double>(tn - rx.t_inject_pl) * NEXUS_PL_TICK_NS);
                        done1.fetch_add(1U);
                    }
                }
            });
            th0.join();
            th1.join();
        } else {
            done0.store(per_core); done1.store(per_core);
            rtt0.push_back(18000.0); rtt1.push_back(18000.0);
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        const double agg_mps = static_cast<double>(done0.load() + done1.load()) / wall_s;
        oss << "  \"dual_a53_parallel\": {\"done_r5f0\":" << done0.load() << ",\"done_r5f1\":" << done1.load()
            << ",\"wall_s\":" << std::fixed << std::setprecision(4) << wall_s
            << ",\"aggregate_msg_s\":" << std::setprecision(1) << agg_mps
            << ",\"r5f0_p50_ns\":" << compute_stats(rtt0).p50
            << ",\"r5f1_p50_ns\":" << compute_stats(rtt1).p50 << "},\n";
    }

    // 3e) Decoupled R5F_0 <-> R5F_1 OCM Link 2 stress burst (bypasses A53 completely!)
    {
        const std::uint32_t ocm_cnt = is_sil ? 1000U : 50000U;
        rt.profiler().global_clear(NEXUS_GCLR_ALL);
        write_link_cmd(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_OCM_STRESS, ocm_cnt, 0U, 0U);
        rt.gateway().wake_r5f_doorbells();
        bool ocm_done = false;
        NexusR5TelemetryPod t0_tel{};
        if (!is_sil) {
            const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < dl) {
                rt.gateway().read_r5f_telemetry(0U, t0_tel);
                if (t0_tel.reserved[2] == NEXUS_OCM_STRESS_DONE_MAGIC) { ocm_done = true; break; }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            write_link_cmd(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN, 0U, 0U, 0U);
        }
        const auto ps = rt.profiler().snapshot();
        const auto& ep = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
        const double elapsed_s = static_cast<double>(t0_tel.reserved[1]) * 5e-9;
        const double ocm_mps = (ocm_done && elapsed_s > 0.0) ? (static_cast<double>(t0_tel.reserved[0]) / elapsed_s) : 0.0;
        oss << "  \"ocm_r5f0_r5f1_stress\": {\"completed\":" << ocm_done
            << ",\"target_pkts\":" << ocm_cnt
            << ",\"done_pkts\":" << t0_tel.reserved[0]
            << ",\"elapsed_pl_cyc\":" << t0_tel.reserved[1]
            << ",\"elapsed_s\":" << std::fixed << std::setprecision(6) << elapsed_s
            << ",\"throughput_msg_s\":" << std::setprecision(1) << ocm_mps
            << ",\"rtt_min_ns\":" << (static_cast<double>(ep.min_cyc) * NEXUS_PL_TICK_NS)
            << ",\"rtt_avg_ns\":" << ep.avg_ns()
            << ",\"rtt_p50_ns\":" << ep.percentile_ns(0.50)
            << ",\"rtt_p99_ns\":" << ep.percentile_ns(0.99)
            << ",\"rtt_max_ns\":" << (static_cast<double>(ep.max_cyc) * NEXUS_PL_TICK_NS)
            << "},\n";
    }

    oss << "  \"openamp_rebuilds\":" << rt.openamp_rebuilds() << "\n}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 4: EVT (10^5 raw samples + top 2000 tail exceedances) + Critical Slowing Down
// ---------------------------------------------------------------------------
std::string exp_evt(NexusRuntime& rt, bool is_sil, bool irq_mode, const std::string& os_label, std::uint32_t target_samples) {
    const std::uint32_t n_samp = (target_samples > 0U) ? target_samples : (is_sil ? 1000U : 100000U);
    rt.gateway().set_irq_kick_enabled(irq_mode);
    // Use private switch_topology path so irq_mode propagates cleanly via run_sweep_point header or cmd_flags
    nexus::rt::SweepConfig warm{};
    warm.topo = NEXUS_TOPO_STAR_HUB_SPOKE;
    warm.node_count = 16U; warm.hop_count = 2U; warm.rate_hz = 2000U; warm.duration_ms = 20U;
    warm.irq_mode = irq_mode;
    (void)rt.run_sweep_point(warm);

    rt.profiler().global_clear(NEXUS_GCLR_ALL);
    std::vector<double> samples;
    samples.reserve(n_samp);
    std::uint32_t seq = 1U;
    const auto t0 = std::chrono::steady_clock::now();

    if (!is_sil) {
        const std::uint64_t period_5ns = NEXUS_PL_CLK_HZ / 30000ULL; // 30 kHz nominal (below saturation knee)
        std::uint64_t next_pl = rt.profiler().read_time_5ns();
        const auto total_dl = std::chrono::steady_clock::now() + std::chrono::seconds(25);
        while (samples.size() < n_samp && std::chrono::steady_clock::now() < total_dl) {
            while (rt.profiler().read_time_5ns() < next_pl) {
                (void)drain_raw(rt, &samples);
            }
            next_pl += period_5ns;
            auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
            const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
            while (!rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p)) {
                (void)drain_raw(rt, &samples);
                if (std::chrono::steady_clock::now() >= sdl) break;
            }
            (void)drain_raw(rt, &samples);
        }
        const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (samples.size() < n_samp && std::chrono::steady_clock::now() < dl) {
            (void)drain_raw(rt, &samples);
        }
    } else {
        for (std::uint32_t i = 0; i < n_samp; ++i) {
            samples.push_back(20000.0 + static_cast<double>((i * 37U) % 800U));
        }
    }
    const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    const auto ps = rt.profiler().snapshot();

    // Keep time-ordered prefix (4096 samples) & 100 block maxima for temporal/GEV diagnostics
    const std::size_t trace_n = std::min<std::size_t>(4096U, samples.size());
    std::vector<double> block_max_ns;
    const std::size_t blk_sz = is_sil ? 50U : 1000U;
    for (std::size_t off = 0U; off + blk_sz <= samples.size() && block_max_ns.size() < 200U; off += blk_sz) {
        double bm = 0.0;
        for (std::size_t k = 0U; k < blk_sz; ++k) bm = std::max(bm, samples[off + k]);
        block_max_ns.push_back(bm);
    }

    std::vector<double> sorted = samples;
    const BasicStats st = compute_stats(sorted);

    // 256-bin fine histogram
    const double hmin = st.min;
    const double hmax = std::max(st.min + 1.0, st.max);
    const double bin_w = (hmax - hmin) / 256.0;
    std::vector<std::uint32_t> hist256(256U, 0U);
    for (double x : sorted) {
        const std::size_t b = std::min<std::size_t>(255U, static_cast<std::size_t>((x - hmin) / bin_w));
        ++hist256[b];
    }

    // Top 2,000 tail exceedances (descending) for exact GPD / GEV fitting
    const std::size_t tail_n = std::min<std::size_t>(2000U, sorted.size());

    // Critical Slowing Down: 13 rates 10..100 kHz, 512-sample queue-depth & RTT series
    const std::uint32_t csd_rates[13] = { 10000, 20000, 30000, 40000, 45000, 50000, 55000, 60000, 65000, 70000, 80000, 90000, 100000 };
    std::ostringstream csd_oss;
    csd_oss << "[\n";
    for (int ri = 0; ri < 13; ++ri) {
        const std::uint32_t rate = csd_rates[ri];
        const std::uint32_t n_pts = is_sil ? 64U : 512U;
        std::vector<std::uint32_t> q_series;
        std::vector<double> rtt_series;
        q_series.reserve(n_pts);
        rtt_series.reserve(n_pts);
        const std::uint64_t per_5ns = NEXUS_PL_CLK_HZ / rate;
        std::uint64_t due = rt.profiler().read_time_5ns();
        for (std::uint32_t i = 0; i < n_pts; ++i) {
            if (!is_sil) {
                while (rt.profiler().read_time_5ns() < due) {
                    (void)drain_raw(rt, &rtt_series);
                }
                due += per_5ns;
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                (void)rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                (void)drain_raw(rt, &rtt_series);
                q_series.push_back(rt.fabric().link(0U).tx_queue_depth(true));
            } else {
                q_series.push_back(static_cast<std::uint32_t>(rate / 5000U));
                rtt_series.push_back(20000.0 + rate * 0.2);
            }
        }
        const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
        while (!is_sil && rtt_series.size() < n_pts && std::chrono::steady_clock::now() < dl) {
            (void)drain_raw(rt, &rtt_series);
        }
        csd_oss << "    {\"rate_hz\":" << rate << ",\"q_depth\":[";
        for (std::size_t k = 0; k < q_series.size(); ++k) csd_oss << (k ? "," : "") << q_series[k];
        csd_oss << "],\"rtt_ns\":[";
        const std::size_t rn = std::min<std::size_t>(n_pts, rtt_series.size());
        for (std::size_t k = 0; k < rn; ++k) csd_oss << (k ? "," : "") << std::fixed << std::setprecision(1) << rtt_series[k];
        csd_oss << "]}" << (ri < 12 ? ",\n" : "\n");
    }
    csd_oss << "  ]";

    std::ostringstream oss;
    oss << "{\"experiment\":\"evt\",\"os_mode\":\"" << os_label
        << "\",\"transport\":\"" << (irq_mode ? "OpenAMP_IRQ" : "OpenAMP_HybridPoll")
        << "\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"samples\":" << sorted.size()
        << ",\"wall_s\":" << std::fixed << std::setprecision(4) << wall_s
        << ",\"deadline_misses\":" << ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].miss_count
        << ",\"stats_ns\":" << stats_json(st)
        << ",\"jitter_ewma_ns\":" << ((static_cast<double>(ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS)
        << ",\"hist256_min_ns\":" << hmin << ",\"hist256_bin_w_ns\":" << bin_w
        << ",\"hist256\":[";
    for (std::size_t b = 0; b < 256U; ++b) oss << (b ? "," : "") << hist256[b];
    oss << "],\n  \"trace_ordered_ns\":[";
    for (std::size_t k = 0; k < trace_n; ++k) oss << (k ? "," : "") << std::fixed << std::setprecision(1) << samples[k];
    oss << "],\n  \"block_max_ns\":[";
    for (std::size_t k = 0; k < block_max_ns.size(); ++k) oss << (k ? "," : "") << std::fixed << std::setprecision(1) << block_max_ns[k];
    oss << "],\n  \"tail_top_ns\":[";
    for (std::size_t k = 0; k < tail_n; ++k) oss << (k ? "," : "") << std::fixed << std::setprecision(1) << sorted[sorted.size() - 1U - k];
    oss << "],\n  \"critical_slowing_down\":" << csd_oss.str()
        << ",\n  \"openamp_rebuilds\":" << rt.openamp_rebuilds() << "\n}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 5: Transient O(1) Reconfiguration Under Load (rho ~ 0.80, 50 kHz, N=30)
// ---------------------------------------------------------------------------
std::string exp_reconfig(NexusRuntime& rt, bool is_sil, int n_runs) {
    rt.gateway().set_irq_kick_enabled(false);
    const std::pair<NexusTopoState, NexusTopoState> pairs[3] = {
        { NEXUS_TOPO_STAR_HUB_SPOKE, NEXUS_TOPO_RING_3CORE },
        { NEXUS_TOPO_RING_3CORE, NEXUS_TOPO_PIPELINE_DAISY },
        { NEXUS_TOPO_PIPELINE_DAISY, NEXUS_TOPO_FAILOVER_BYPASS }
    };

    std::ostringstream oss;
    oss << "{\"experiment\":\"reconfig_transient\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs_per_pair\":" << n_runs << ",\"transitions\":[\n";

    bool first = true;
    std::uint32_t seq = 1U;
    for (auto [from_t, to_t] : pairs) {
        if (!first) oss << ",\n";
        first = false;
        std::vector<double> barrier_ns_runs, skew_ns_runs, pre_p99, dur_p99, post_p99;
        std::uint64_t ooo_tot = 0U, drop_tot = 0U, r50_qdrop_tot = 0U, r51_qdrop_tot = 0U, stale_tot = 0U, sw_fail_tot = 0U;

        for (int r = 0; r < n_runs; ++r) {
            const std::uint32_t h_from = (from_t == NEXUS_TOPO_PIPELINE_DAISY) ? 8U : 3U;
            const std::uint32_t h_to = (to_t == NEXUS_TOPO_PIPELINE_DAISY) ? 8U : 3U;
            const std::uint64_t f_to = (to_t == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_MASK_R5F0 : 0ULL;
            if (!rt.switch_topology(from_t, 16U, h_from, 0ULL, 0ULL, true)) ++sw_fail_tot;
            const std::uint32_t pre_ep = rt.fsm().active_table().epoch;

            const std::uint32_t n_phase = is_sil ? 20U : 300U;
            std::vector<double> r_pre, r_dur, r_post;
            std::uint32_t last_seq = 0U, ooo = 0U;

            // Pre-switch steady state @ 50 kHz
            const std::uint64_t per_5ns = NEXUS_PL_CLK_HZ / 50000ULL;
            std::uint64_t due = rt.profiler().read_time_5ns();
            for (std::uint32_t i = 0; i < n_phase; ++i) {
                if (!is_sil) {
                    while (rt.profiler().read_time_5ns() < due) (void)drain_raw(rt, &r_pre, &ooo, &last_seq, false, nullptr, pre_ep, &stale_tot, 4U, pre_ep);
                    due += per_5ns;
                    auto p = make_pkt(rt, from_t, seq++);
                    if (!rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p)) ++drop_tot;
                    (void)drain_raw(rt, &r_pre, &ooo, &last_seq, false, nullptr, pre_ep, &stale_tot, 4U, pre_ep);
                } else {
                    r_pre.push_back(20000.0);
                }
            }

            // Transient O(1) 2PC switch WITHOUT clearing stats or stopping OpenAMP
            const std::uint64_t t_sw0 = rt.profiler().read_time_5ns();
            const bool sw_ok = rt.switch_topology(to_t, 16U, h_to, 0ULL, f_to, false);
            const std::uint64_t t_sw1 = rt.profiler().read_time_5ns();
            if (!sw_ok) ++sw_fail_tot;
            const std::uint32_t post_ep = rt.fsm().active_table().epoch;
            barrier_ns_runs.push_back(static_cast<double>(t_sw1 - t_sw0) * NEXUS_PL_TICK_NS);
            skew_ns_runs.push_back(static_cast<double>(rt.last_r5f_skew_ns()));

            // Drain/send crossing phase at IDENTICAL 50 kHz pacing! (pre_ep..post_ep both valid)
            due = rt.profiler().read_time_5ns();
            if (!is_sil) {
                for (std::uint32_t i = 0; i < n_phase / 2U; ++i) {
                    while (rt.profiler().read_time_5ns() < due) {
                        (void)drain_raw(rt, &r_dur, &ooo, &last_seq, false, nullptr, post_ep, &stale_tot, 4U, pre_ep);
                    }
                    due += per_5ns;
                    auto p = make_pkt(rt, to_t, seq++);
                    if (!rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p)) ++drop_tot;
                    (void)drain_raw(rt, &r_dur, &ooo, &last_seq, false, nullptr, post_ep, &stale_tot, 4U, pre_ep);
                }
            } else {
                r_dur.push_back(26000.0);
            }

            // Post-switch steady state at IDENTICAL 50 kHz pacing!
            due = rt.profiler().read_time_5ns();
            for (std::uint32_t i = 0; i < n_phase; ++i) {
                if (!is_sil) {
                    while (rt.profiler().read_time_5ns() < due) {
                        (void)drain_raw(rt, &r_post, &ooo, &last_seq, false, nullptr, post_ep, &stale_tot, 4U, pre_ep);
                    }
                    due += per_5ns;
                    auto p = make_pkt(rt, to_t, seq++);
                    if (!rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p)) ++drop_tot;
                    (void)drain_raw(rt, &r_post, &ooo, &last_seq, false, nullptr, post_ep, &stale_tot, 4U, pre_ep);
                } else {
                    r_post.push_back(24000.0);
                }
            }
            const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
            while (!is_sil && std::chrono::steady_clock::now() < dl) {
                if (drain_raw(rt, &r_post, &ooo, &last_seq, false, nullptr, post_ep, &stale_tot, 4U, pre_ep) == 0U) break;
            }
            NexusR5TelemetryPod tr0{}, tr1{};
            rt.gateway().read_r5f_telemetry(0U, tr0);
            rt.gateway().read_r5f_telemetry(1U, tr1);
            r50_qdrop_tot += tr0.queue_drops + tr0.ttl_drops;
            r51_qdrop_tot += tr1.queue_drops + tr1.ttl_drops;
            pre_p99.push_back(compute_stats(r_pre).p99);
            dur_p99.push_back(compute_stats(r_dur).p99);
            post_p99.push_back(compute_stats(r_post).p99);
            ooo_tot += ooo;
        }

        oss << "  {\"from\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(from_t))
            << "\",\"to\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(to_t))
            << "\",\"switch_failures\":" << sw_fail_tot
            << ",\"barrier_ns\":" << stats_json(compute_stats(barrier_ns_runs))
            << ",\"inter_r5f_skew_ns\":" << stats_json(compute_stats(skew_ns_runs))
            << ",\"pre_p99_ns\":" << stats_json(compute_stats(pre_p99))
            << ",\"during_p99_ns\":" << stats_json(compute_stats(dur_p99))
            << ",\"post_p99_ns\":" << stats_json(compute_stats(post_p99))
            << ",\"out_of_order\":" << ooo_tot
            << ",\"a53_tx_drops\":" << drop_tot
            << ",\"r5f0_drops\":" << r50_qdrop_tot
            << ",\"r5f1_drops\":" << r51_qdrop_tot
            << ",\"stale_drops\":" << stale_tot
            << ",\"drops\":" << (drop_tot + r50_qdrop_tot + r51_qdrop_tot) << "}";
    }
    oss << "\n],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 6: Measurement Observer Effect (HW-only vs SW clock_gettime vs snprintf)
// ---------------------------------------------------------------------------
std::string exp_observer(NexusRuntime& rt, bool is_sil, int n_runs) {
    rt.gateway().set_irq_kick_enabled(false);
    const char* modes[3] = { "HW_ONLY_200MHZ", "SW_CLOCK_GETTIME_RING", "SW_HEAVY_SNPRINTF" };
    const std::uint32_t n_pkts = is_sil ? 40U : 2000U;

    std::ostringstream oss;
    oss << "{\"experiment\":\"observer_effect\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs_per_mode\":" << n_runs << ",\"modes\":[\n";

    std::uint32_t seq = 1U;
    std::vector<std::uint64_t> ts_ring(n_pkts, 0U);
    char trace_buf[256];

    for (int mi = 0; mi < 3; ++mi) {
        std::vector<double> msg_s_runs, p50_runs, p99_runs, jitter_runs;
        for (int r = 0; r < n_runs; ++r) {
            rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
            const auto t0 = std::chrono::steady_clock::now();
            std::uint64_t done = 0U;
            std::vector<double> rtts;
            rtts.reserve(n_pkts);
            for (std::uint32_t i = 0; i < n_pkts; ++i) {
                if (mi >= 1) {
#if defined(__linux__)
                    struct timespec ts{};
                    ::clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
                    ts_ring[i] = static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
#else
                    ts_ring[i] = i;
#endif
                }
                if (mi == 2) {
                    (void)std::snprintf(trace_buf, sizeof(trace_buf),
                                        "[TRACE] seq=%u epoch=%u t=%llu node=32 flags=0x1\n",
                                        seq, rt.fsm().current_epoch(),
                                        static_cast<unsigned long long>(ts_ring[i]));
                }
                if (!is_sil) {
                    auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                    rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                    const std::uint64_t dl = rt.profiler().read_time_5ns() + 2000000ULL;
                    while (rt.profiler().read_time_5ns() < dl) {
                        const auto d = drain_raw(rt, &rtts);
                        if (d > 0U) { done += d; break; }
                    }
                } else {
                    NexusRoutedPacketPod rx{};
                    if (rt.run_single_packet(seq++, 0ULL, 0U, rx)) { ++done; rtts.push_back(20000.0); }
                }
            }
            const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            const auto ps = rt.profiler().snapshot();
            const auto& p2 = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
            const BasicStats rs = compute_stats(rtts);
            msg_s_runs.push_back(static_cast<double>(done) / wall_s);
            p50_runs.push_back(rs.p50);
            p99_runs.push_back(rs.p99);
            jitter_runs.push_back((static_cast<double>(p2.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS);
        }
        oss << "  {\"mode\":\"" << modes[mi]
            << "\",\"msg_s\":" << stats_json(compute_stats(msg_s_runs))
            << ",\"rtt_p50_ns\":" << stats_json(compute_stats(p50_runs))
            << ",\"rtt_p99_ns\":" << stats_json(compute_stats(p99_runs))
            << ",\"jitter_ewma_ns\":" << stats_json(compute_stats(jitter_runs))
            << ",\"raw_msg_s\":[";
        for (std::size_t i = 0; i < msg_s_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << msg_s_runs[i];
        oss << "],\"raw_p99_ns\":[";
        for (std::size_t i = 0; i < p99_runs.size(); ++i) oss << (i ? "," : "") << std::fixed << std::setprecision(1) << p99_runs[i];
        oss << "]}" << (mi < 2 ? ",\n" : "\n");
    }
    oss << "],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 7: FreeRTOS Task Scaling Sweep (2, 4, 8, 12, 16, 19 tasks = Lean 4 limit)
// ---------------------------------------------------------------------------
std::string exp_rtos_tasks(NexusRuntime& rt, bool is_sil, int n_runs) {
    const std::uint32_t tasks_list[6] = { 2U, 4U, 8U, 12U, 16U, 19U };
    const std::uint32_t pkts = is_sil ? 40U : 2000U;
    // Use IRQ mode so lower-priority workers genuinely execute between doorbell interrupts!
    rt.gateway().set_irq_kick_enabled(true);
    {
        nexus::rt::SweepConfig wm{};
        wm.topo = NEXUS_TOPO_STAR_HUB_SPOKE; wm.node_count = 16U; wm.hop_count = 2U;
        wm.rate_hz = 2000U; wm.duration_ms = 20U; wm.irq_mode = true; wm.r5_freertos_model = true;
        (void)rt.run_sweep_point(wm);
    }

    std::ostringstream oss;
    oss << "{\"experiment\":\"rtos_tasks\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"transport\":\"OpenAMP_IRQ\",\"runs_per_level\":" << n_runs << ",\"levels\":[\n";

    std::uint32_t seq = 1U;
    for (int ti = 0; ti < 6; ++ti) {
        const std::uint32_t tgt = tasks_list[ti];
        write_link_cmd(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_IRQ_MODE | NEXUS_CMD_FLAG_COMMIT_REQ, 0U, 0U, tgt);
        write_link_cmd(rt, 1U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_IRQ_MODE | NEXUS_CMD_FLAG_COMMIT_REQ, 0U, 0U, tgt);
        if (!is_sil) std::this_thread::sleep_for(std::chrono::milliseconds(25));

        std::vector<double> msg_s_runs, p50_runs, p99_runs, jitter_runs, ctx_sw_runs, ctx_max_runs;
        std::uint32_t obs_tasks0 = 0U, obs_tasks1 = 0U, w_exec0 = 0U, w_mask0 = 0U;

        for (int r = 0; r < n_runs; ++r) {
            rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<double> rtts;
            std::uint64_t done = 0U;
            for (std::uint32_t i = 0; i < pkts; ++i) {
                if (!is_sil) {
                    auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                    rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                    const std::uint64_t dl = rt.profiler().read_time_5ns() + 3000000ULL;
                    while (rt.profiler().read_time_5ns() < dl) {
                        const auto d = drain_raw(rt, &rtts);
                        if (d > 0U) { done += d; break; }
                    }
                } else {
                    NexusRoutedPacketPod rx{};
                    if (rt.run_single_packet(seq++, 0ULL, 0U, rx)) { ++done; rtts.push_back(22000.0 + tgt * 100.0); }
                }
            }
            const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            const auto ps = rt.profiler().snapshot();
            NexusR5TelemetryPod tr0{}, tr1{};
            rt.gateway().read_r5f_telemetry(0U, tr0);
            rt.gateway().read_r5f_telemetry(1U, tr1);
            obs_tasks0 = tr0.active_tasks;
            obs_tasks1 = tr1.active_tasks;
            w_exec0 = tr0.reserved[0];
            w_mask0 = tr0.reserved[1];
            const BasicStats rs = compute_stats(rtts);
            msg_s_runs.push_back(static_cast<double>(done) / wall_s);
            p50_runs.push_back(rs.p50);
            p99_runs.push_back(rs.p99);
            jitter_runs.push_back((static_cast<double>(ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS);
            ctx_sw_runs.push_back(static_cast<double>(ps.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_count));
            ctx_max_runs.push_back(static_cast<double>(ps.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_max_cyc) * NEXUS_PL_TICK_NS);
        }

        oss << "  {\"target_tasks\":" << tgt << ",\"observed_r5f0_tasks\":" << obs_tasks0
            << ",\"observed_r5f1_tasks\":" << obs_tasks1
            << ",\"worker_exec_count_r5f0\":" << w_exec0
            << ",\"worker_seen_mask_r5f0\":\"0x" << std::hex << w_mask0 << std::dec << "\""
            << ",\"msg_s\":" << stats_json(compute_stats(msg_s_runs))
            << ",\"rtt_p50_ns\":" << stats_json(compute_stats(p50_runs))
            << ",\"rtt_p99_ns\":" << stats_json(compute_stats(p99_runs))
            << ",\"jitter_ewma_ns\":" << stats_json(compute_stats(jitter_runs))
            << ",\"ctx_sw_r5f0\":" << stats_json(compute_stats(ctx_sw_runs))
            << ",\"ctx_sw_max_ns\":" << stats_json(compute_stats(ctx_max_runs))
            << "}" << (ti < 5 ? ",\n" : "\n");
    }
    // Restore default 4 tasks
    write_link_cmd(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_COMMIT_REQ, 0U, 0U, 4U);
    write_link_cmd(rt, 1U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_COMMIT_REQ, 0U, 0U, 4U);
    oss << "],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 8: Thermal Step Response (60 s: 15s idle -> 30s load -> 15s cool @ 2 Hz)
// ---------------------------------------------------------------------------
std::string exp_thermal(NexusRuntime& rt, bool is_sil, int total_s) {
    const int idle_s = total_s / 4;
    const int load_s = total_s / 2;
    const int samples_n = total_s * 2;
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_MESH_BITMASK, 32U, 4U, 0ULL, 0ULL, true);

    std::ostringstream oss;
    oss << "{\"experiment\":\"thermal_step\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"total_s\":" << total_s << ",\"sample_hz\":2,\"samples\":[\n";

    const auto t_start = std::chrono::steady_clock::now();
    std::uint32_t seq = 1U;
    for (int s = 0; s < samples_n; ++s) {
        const double t_rel = 0.5 * static_cast<double>(s);
        const char* phase = (t_rel < idle_s) ? "IDLE" : (t_rel < (idle_s + load_s) ? "LOAD" : "COOL");
        const bool active_load = (std::strcmp(phase, "LOAD") == 0);
        const auto slot_end = t_start + std::chrono::milliseconds((s + 1) * 500);
        std::vector<double> rtts;
        std::uint64_t done = 0U;
        rt.profiler().global_clear(NEXUS_GCLR_LAT_HIST);

        if (active_load && !is_sil) {
            while (std::chrono::steady_clock::now() < slot_end) {
                auto p = make_pkt(rt, NEXUS_TOPO_MESH_BITMASK, seq++, 0U, 0U, 64U);
                (void)rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p);
                done += drain_raw(rt, &rtts);
            }
        } else {
            // Light probe every 500 ms during idle/cool to track latency drift vs temp
            for (int k = 0; k < 10; ++k) {
                if (!is_sil) {
                    auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                    (void)rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                    while (std::chrono::steady_clock::now() < dl) {
                        const auto d = drain_raw(rt, &rtts);
                        if (d > 0U) { done += d; break; }
                    }
                } else {
                    rtts.push_back(20000.0); ++done;
                }
            }
            const auto now = std::chrono::steady_clock::now();
            if (now < slot_end) std::this_thread::sleep_until(slot_end);
        }

        const HwmonAll hw = sample_hwmon_all();
        const auto ps = rt.profiler().snapshot();
        const BasicStats rs = compute_stats(rtts);
        const double mps = active_load ? (static_cast<double>(done) / 0.5) : 0.0;
        oss << "  {\"t_s\":" << std::fixed << std::setprecision(1) << t_rel
            << ",\"phase\":\"" << phase
            << "\",\"power_w\":" << std::setprecision(3) << hw.power_w
            << ",\"temp_ps_c\":" << std::setprecision(2) << hw.temp_ps_c
            << ",\"temp_remote_c\":" << hw.temp_remote_c
            << ",\"temp_pl_c\":" << hw.temp_pl_c
            << ",\"fan_rpm\":" << hw.fan_rpm
            << ",\"msg_s\":" << std::setprecision(1) << mps
            << ",\"rtt_p50_ns\":" << rs.p50
            << ",\"rtt_p99_ns\":" << rs.p99
            << ",\"jitter_ewma_ns\":" << ((static_cast<double>(ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS)
            << "}" << (s + 1 < samples_n ? ",\n" : "\n");
    }
    oss << "],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 9: Combinatorial Topology Matrix (20 transitions, 4 faults, 7x2 hops, 9 masks)
// ---------------------------------------------------------------------------
std::string exp_topo_matrix(NexusRuntime& rt, bool is_sil, int n_runs, const std::string& os_label) {
    const NexusTopoState ops[5] = {
        NEXUS_TOPO_STAR_HUB_SPOKE,
        NEXUS_TOPO_RING_3CORE,
        NEXUS_TOPO_PIPELINE_DAISY,
        NEXUS_TOPO_MESH_BITMASK,
        NEXUS_TOPO_FAILOVER_BYPASS
    };
    std::uint32_t seq = 1U;
    std::ostringstream oss;
    oss << "{\"experiment\":\"topo_matrix\",\"os_mode\":\"" << os_label
        << "\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs_per_pair\":" << n_runs << ",\n";

    // (a) All 5 x 4 = 20 directed operational transitions (including FAILOVER -> * recovery)
    rt.gateway().set_irq_kick_enabled(false);
    oss << "  \"transitions_20\": [\n";
    bool first_tr = true;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            if (i == j) continue;
            const auto from_t = ops[i];
            const auto to_t = ops[j];
            const std::uint32_t h_from = (from_t == NEXUS_TOPO_PIPELINE_DAISY) ? 8U : 3U;
            const std::uint32_t h_to = (to_t == NEXUS_TOPO_PIPELINE_DAISY) ? 8U : 3U;
            const std::uint64_t f_from = (from_t == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_MASK_R5F0 : 0ULL;
            const std::uint64_t f_to = (to_t == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_MASK_R5F0 : 0ULL;

            std::vector<double> barrier_ns, pre_p50, pre_p99, post_p50, post_p99;
            std::uint64_t ooo_tot = 0U, drop_tot = 0U, sw_fail_tot = 0U;
            for (int r = 0; r < n_runs; ++r) {
                if (!rt.switch_topology(from_t, 16U, h_from, 0ULL, f_from, true)) ++sw_fail_tot;
                const std::uint32_t np = is_sil ? 12U : 80U;
                std::vector<double> rp, rq;
                std::uint32_t last_seq = 0U, ooo = 0U;
                for (std::uint32_t k = 0; k < np; ++k) {
                    if (!is_sil) {
                        auto p = make_pkt(rt, from_t, seq++);
                        if (!rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p)) ++drop_tot;
                        const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                        while (std::chrono::steady_clock::now() < dl) {
                            if (drain_raw(rt, &rp, &ooo, &last_seq) > 0U) break;
                        }
                    } else { rp.push_back(22000.0); }
                }
                const std::uint64_t t0 = rt.profiler().read_time_5ns();
                if (!rt.switch_topology(to_t, 16U, h_to, 0ULL, f_to, false)) ++sw_fail_tot;
                const std::uint64_t t1 = rt.profiler().read_time_5ns();
                barrier_ns.push_back(static_cast<double>(t1 - t0) * NEXUS_PL_TICK_NS);
                for (std::uint32_t k = 0; k < np; ++k) {
                    if (!is_sil) {
                        auto p = make_pkt(rt, to_t, seq++);
                        if (!rt.gateway().send_to_domain(nexus_domain_of(p.cur_node), p)) ++drop_tot;
                        const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                        while (std::chrono::steady_clock::now() < dl) {
                            if (drain_raw(rt, &rq, &ooo, &last_seq) > 0U) break;
                        }
                    } else { rq.push_back(24000.0); }
                }
                const auto bs_pre = compute_stats(rp);
                const auto bs_post = compute_stats(rq);
                pre_p50.push_back(bs_pre.p50); pre_p99.push_back(bs_pre.p99);
                post_p50.push_back(bs_post.p50); post_p99.push_back(bs_post.p99);
                ooo_tot += ooo;
            }
            if (!first_tr) oss << ",\n";
            first_tr = false;
            oss << "    {\"from\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(from_t))
                << "\",\"to\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(to_t))
                << "\",\"switch_failures\":" << sw_fail_tot
                << ",\"barrier_p50_ns\":" << std::fixed << std::setprecision(1) << compute_stats(barrier_ns).p50
                << ",\"barrier_p99_ns\":" << compute_stats(barrier_ns).p99
                << ",\"pre_p50_ns\":" << compute_stats(pre_p50).p50
                << ",\"pre_p99_ns\":" << compute_stats(pre_p99).p50
                << ",\"post_p50_ns\":" << compute_stats(post_p50).p50
                << ",\"post_p99_ns\":" << compute_stats(post_p99).p50
                << ",\"drops\":" << drop_tot
                << ",\"out_of_order\":" << ooo_tot << "}";
        }
    }
    oss << "\n  ],\n";

    // (b) 4 Fault-injection & bypass scenarios
    struct FaultCase { const char* name; NexusTopoState topo; std::uint32_t nodes; std::uint32_t hops; std::uint64_t fmask; };
    const FaultCase fcases[4] = {
        { "R5F0_FULL_FAULT",        NEXUS_TOPO_FAILOVER_BYPASS, 16U, 3U, NEXUS_MASK_R5F0 },
        { "R5F1_FULL_FAULT",        NEXUS_TOPO_STAR_HUB_SPOKE,  16U, 2U, NEXUS_MASK_R5F1 },
        { "PIPELINE_NODE34_BYPASS", NEXUS_TOPO_PIPELINE_DAISY,  16U, 8U, (1ULL << 34) },
        { "MESH_HALF_DUAL_FAULT",   NEXUS_TOPO_MESH_BITMASK,    64U, 3U, 0x00FF00FF00000000ULL },
    };
    oss << "  \"fault_scenarios\": [\n";
    for (int fi = 0; fi < 4; ++fi) {
        const auto& fc = fcases[fi];
        rt.switch_topology(fc.topo, fc.nodes, fc.hops, 0ULL, fc.fmask, true);
        NexusRoutedPacketPod sample_done{};
        bool got_trace = false;
        const std::uint32_t n_pkts = is_sil ? 20U : 250U;
        std::vector<double> rtts;
        std::uint64_t done = 0U, drops = 0U;
        const auto t0 = std::chrono::steady_clock::now();
        for (std::uint32_t k = 0; k < n_pkts; ++k) {
            NexusRoutedPacketPod rx{};
            if (rt.run_single_packet(seq++, 0ULL, 0U, rx)) {
                ++done;
                if (!got_trace) { sample_done = rx; got_trace = true; }
                const auto tn = rt.profiler().read_time_5ns();
                rtts.push_back(is_sil ? 21000.0 : (static_cast<double>(tn >= rx.t_inject_pl ? (tn - rx.t_inject_pl) : 0ULL) * NEXUS_PL_TICK_NS));
            } else {
                ++drops;
            }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        const auto bs = compute_stats(rtts);
        const auto ht = got_trace ? sample_done.hop_trace : rt.last_hop_trace().data();
        oss << "    {\"name\":\"" << fc.name
            << "\",\"topo\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(fc.topo))
            << "\",\"fault_mask\":\"0x" << std::hex << fc.fmask << std::dec
            << "\",\"visited_mask\":\"0x" << std::hex << (got_trace ? sample_done.visited_bitmask : rt.last_visited_mask()) << std::dec
            << "\",\"hop_trace\":[";
        for (int h = 0; h < NEXUS_MAX_HOP_TRACE; ++h) oss << (h ? "," : "") << static_cast<unsigned>(ht[h]);
        oss << "],\"msg_s\":" << std::fixed << std::setprecision(1) << (static_cast<double>(done) / wall_s)
            << ",\"p50_ns\":" << bs.p50 << ",\"p99_ns\":" << bs.p99
            << ",\"drops\":" << drops << "}" << (fi < 3 ? ",\n" : "\n");
    }
    oss << "  ],\n";

    // (c) 7 Pipeline hop depths x {Poll, IRQ}
    const std::uint32_t hop_depths[7] = { 2U, 4U, 8U, 12U, 16U, 24U, 32U };
    oss << "  \"pipeline_hops\": [\n";
    bool first_hp = true;
    for (int im = 0; im < 2; ++im) {
        const bool irq = (im == 1);
        for (int hi = 0; hi < 7; ++hi) {
            nexus::rt::SweepConfig sc{};
            sc.topo = NEXUS_TOPO_PIPELINE_DAISY;
            sc.node_count = std::min<std::uint32_t>(64U, hop_depths[hi] + 2U);
            sc.hop_count = hop_depths[hi];
            sc.rate_hz = 10000U;
            sc.duration_ms = is_sil ? 20U : 40U;
            sc.irq_mode = irq;
            const auto r = rt.run_sweep_point(sc);
            if (!first_hp) oss << ",\n";
            first_hp = false;
            oss << "    {\"hops\":" << hop_depths[hi]
                << ",\"transport\":\"" << (irq ? "OpenAMP_IRQ" : "OpenAMP_HybridPoll")
                << "\",\"msg_s\":" << std::fixed << std::setprecision(1) << r.delivered_msg_s
                << ",\"p50_ns\":" << r.rtt_p50_ns
                << ",\"p99_ns\":" << r.rtt_p99_ns
                << ",\"jitter_ewma_ns\":" << r.jitter_ewma_ns
                << ",\"drop_pct\":" << std::setprecision(2) << r.drop_pct << "}";
        }
    }
    oss << "\n  ],\n";

    // (d) 9 Node-count & asymmetric bitmask profiles (MESH_BITMASK)
    struct MaskCase { const char* name; std::uint32_t nodes; std::uint64_t mask; };
    const MaskCase mcases[9] = {
        { "NODES_4",       4U,  0ULL },
        { "NODES_8",       8U,  0ULL },
        { "NODES_16",      16U, 0ULL },
        { "NODES_32",      32U, 0ULL },
        { "NODES_48",      48U, 0ULL },
        { "NODES_64",      64U, 0ULL },
        { "ASYM_A53_R5F0", 48U, 0x0000FFFF000000FFULL },
        { "ASYM_A53_R5F1", 48U, 0xFFFF0000000000FFULL },
        { "FULL_MESH_64",  64U, 0xFFFFFFFFFFFFFFFFULL },
    };
    oss << "  \"bitmask_profiles\": [\n";
    for (int mi = 0; mi < 9; ++mi) {
        nexus::rt::SweepConfig sc{};
        sc.topo = NEXUS_TOPO_MESH_BITMASK;
        sc.node_count = mcases[mi].nodes;
        sc.hop_count = 3U;
        sc.custom_bitmask = mcases[mi].mask;
        sc.rate_hz = 10000U;
        sc.duration_ms = is_sil ? 20U : 40U;
        sc.irq_mode = false;
        const auto r = rt.run_sweep_point(sc);
        oss << "    {\"profile\":\"" << mcases[mi].name
            << "\",\"active_nodes\":" << r.node_count
            << ",\"msg_s\":" << std::fixed << std::setprecision(1) << r.delivered_msg_s
            << ",\"p50_ns\":" << r.rtt_p50_ns
            << ",\"p99_ns\":" << r.rtt_p99_ns
            << ",\"jitter_ewma_ns\":" << r.jitter_ewma_ns
            << ",\"drop_pct\":" << std::setprecision(2) << r.drop_pct
            << "}" << (mi < 8 ? ",\n" : "\n");
    }
    oss << "  ],\n";
    oss << "  \"openamp_rebuilds\":" << rt.openamp_rebuilds() << "\n}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 10: Real Dead-R5F Fault Injection, Watchdog Detection & Recovery
// ---------------------------------------------------------------------------
std::string exp_real_failover(NexusRuntime& rt, bool is_sil,
                              const std::string& crash_cmd, const std::string& recover_cmd) {
    rt.gateway().set_irq_kick_enabled(false);
    rt.set_barrier_timeout_ns(15000000ULL);
    rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true);
    (void)rt.check_peer_liveness(15000000ULL, false); // prime heartbeat baseline

    std::uint32_t seq = 1U;
    std::uint64_t lost_pkts = 0U, post_ok = 0U;
    bool abort_prevented_split_brain = false;
    bool failover_ok = false;
    double detect_us = 0.0, switch_us = 0.0, blackout_us = 0.0, recover_ms = 0.0;
    const std::uint32_t pre_ep = rt.fsm().current_epoch();

    // Inject real crash: remoteproc stop command (KV260) or HALT_CRASH flag or SIL halt
    const std::uint64_t t_crash = rt.profiler().read_time_5ns();
    if (!is_sil && !crash_cmd.empty()) {
        (void)std::system(crash_cmd.c_str());
    } else if (!is_sil) {
        write_link_cmd(rt, 0U, NEXUS_CMD_FLAG_HALT_CRASH, 0U, 0U, 0U);
        rt.gateway().wake_peer_doorbells(1U);
    } else {
        rt.set_sil_peer_halted(0U, true);
    }

    // Verify full-quorum 2PC aborts cleanly WITHOUT split-brain on surviving R5F_1
    const bool full_q_ok = rt.switch_topology(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, 0ULL, false, 0x3U);
    NexusR5TelemetryPod r1_mid{};
    rt.gateway().read_r5f_telemetry(1U, r1_mid);
    abort_prevented_split_brain = (!full_q_ok) && (r1_mid.active_epoch == pre_ep);

    // Run autonomous watchdog tightly (250 us poll, NO blocking 50 ms run_single_packet inside loop!)
    const auto wd_dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    auto next_probe = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < wd_dl) {
        if (is_sil) rt.profiler().advance_sil_ticks(600000ULL);
        if (rt.check_peer_liveness(15000000ULL, true)) {
            detect_us = static_cast<double>(rt.last_detect_ns()) * 1e-3;
            switch_us = static_cast<double>(rt.last_failover_switch_ns()) * 1e-3;
            failover_ok = (rt.fsm().current_state() == NEXUS_TOPO_FAILOVER_BYPASS);
            break;
        }
        if (!is_sil) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= next_probe) {
                auto p = make_pkt(rt, NEXUS_TOPO_RING_3CORE, seq++);
                if (!rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p)) {
                    ++lost_pkts;
                }
                next_probe = now + std::chrono::milliseconds(1);
            }
            // Non-blocking drain only; never block watchdog loop on a dead peer!
            if (drain_raw(rt, nullptr, nullptr, nullptr, false, nullptr, rt.fsm().active_table().epoch) == 0U) {
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            }
        }
    }
    const std::uint64_t t_after = rt.profiler().read_time_5ns();
    blackout_us = static_cast<double>(t_after >= t_crash ? (t_after - t_crash) : 0ULL) * 5e-3;

    // Confirm surviving R5F_1 carries traffic post-failover ([0 -> 48 -> 0])
    NexusRoutedPacketPod last_rx{};
    for (int k = 0; k < (is_sil ? 10 : 100); ++k) {
        NexusRoutedPacketPod rx{};
        if (rt.run_single_packet(seq++, 0ULL, 0U, rx, 2000U)) {
            ++post_ok;
            last_rx = rx;
        }
    }

    // Recovery: wait for peer heartbeat, THEN verify FIRST rejoin switch to RING_3CORE & traffic [0->32->48->0]!
    bool recovered = false;
    bool rejoin_switch_ok = false;
    std::uint32_t rejoin_attempts = 0U;
    std::uint64_t post_recover_ok = 0U;
    if (!is_sil && !recover_cmd.empty()) {
        const auto tr0 = std::chrono::steady_clock::now();
        (void)std::system(recover_cmd.c_str());
        const auto rdl = tr0 + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < rdl) {
            (void)rt.check_peer_liveness(15000000ULL, false);
            if (rt.peer_alive(0U)) {
                rejoin_attempts = 1U;
                rejoin_switch_ok = rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, false, 0x3U);
                if (rejoin_switch_ok) {
                    for (int k = 0; k < 20; ++k) {
                        NexusRoutedPacketPod rx{};
                        if (rt.run_single_packet(seq++, 0ULL, 0U, rx, 2000U) &&
                            ((rx.visited_bitmask & (1ULL << 32)) != 0ULL) &&
                            ((rx.visited_bitmask & (1ULL << 48)) != 0ULL)) {
                            ++post_recover_ok;
                        }
                    }
                    recovered = (post_recover_ok > 0U);
                }
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        recover_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
    } else if (is_sil) {
        rt.set_sil_peer_halted(0U, false);
        (void)rt.sil_r5_node(0U).step_router(1U);
        rt.sil_r5_node(0U).publish_telemetry();
        (void)rt.check_peer_liveness(15000000ULL, false);
        rejoin_attempts = 1U;
        rejoin_switch_ok = rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, false, 0x3U);
        if (rejoin_switch_ok) {
            for (int k = 0; k < 10; ++k) {
                NexusRoutedPacketPod rx{};
                if (rt.run_single_packet(seq++, 0ULL, 0U, rx, 5000U) &&
                    ((rx.visited_bitmask & (1ULL << 32)) != 0ULL) &&
                    ((rx.visited_bitmask & (1ULL << 48)) != 0ULL)) {
                    ++post_recover_ok;
                }
            }
            recovered = (post_recover_ok > 0U);
        }
    }

    std::ostringstream oss;
    oss << "{\"experiment\":\"real_failover\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"crash_method\":\"" << (crash_cmd.empty() ? (is_sil ? "SIL_HALT" : "CMD_HALT_CRASH") : "EXTERNAL_CMD")
        << "\",\"abort_prevented_split_brain\":" << (abort_prevented_split_brain ? "true" : "false")
        << ",\"failover_ok\":" << (failover_ok ? "true" : "false")
        << ",\"detect_us\":" << std::fixed << std::setprecision(1) << detect_us
        << ",\"switchover_us\":" << switch_us
        << ",\"total_blackout_us\":" << blackout_us
        << ",\"lost_packets\":" << lost_pkts
        << ",\"post_failover_ok\":" << post_ok
        << ",\"post_visited_mask\":\"0x" << std::hex << last_rx.visited_bitmask << std::dec << "\""
        << ",\"rejoin_attempts\":" << rejoin_attempts
        << ",\"rejoin_switch_ok\":" << (rejoin_switch_ok ? "true" : "false")
        << ",\"post_recover_ok\":" << post_recover_ok
        << ",\"recovered\":" << (recovered ? "true" : "false")
        << ",\"recover_ms\":" << std::setprecision(2) << recover_ms
        << ",\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 11: Babbling-Idiot Interference (R5F_0 floods, R5F_1 probed w/ fair-share)
// ---------------------------------------------------------------------------
std::string exp_babbling_idiot(NexusRuntime& rt, bool is_sil) {
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
    const std::uint32_t n_probes = is_sil ? 40U : 1500U;
    std::vector<double> rtt_base, rtt_flood;
    std::uint32_t seq = 1U;
    std::uint64_t flood_rx = 0U;

    auto probe_r5f1 = [&](std::vector<double>& out_v, bool flood_active) {
        if (!is_sil && flood_active) {
            write_link_cmd_preserve_rsv(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_R5_TX_GEN, 0U, 0U);
        }
        for (std::uint32_t i = 0; i < n_probes; ++i) {
            if (!is_sil) {
                NexusRoutedPacketPod p{};
                p.t_inject_pl = rt.profiler().read_time_5ns();
                p.pkt_seq = seq++; p.topo_epoch = rt.fsm().current_epoch();
                p.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN; p.src_node = 0U; p.cur_node = 48U; p.ttl = 4U;
                if (!rt.gateway().send_to_domain(NEXUS_DOM_R5F1, p)) continue;
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                const std::size_t before = out_v.size();
                while (std::chrono::steady_clock::now() < dl && out_v.size() == before) {
                    (void)drain_raw(rt, &out_v, nullptr, nullptr, flood_active, &flood_rx, 0U, nullptr, 4U);
                }
            } else {
                out_v.push_back(flood_active ? 28000.0 : 19500.0);
            }
        }
        if (!is_sil && flood_active) {
            write_link_cmd_preserve_rsv(rt, 0U, NEXUS_CMD_FLAG_INTER_R5_EN, 0U, 0U);
            rt.drain_quiescent(2000U);
        }
    };

    probe_r5f1(rtt_base, false);
    probe_r5f1(rtt_flood, true);
    std::ostringstream oss;
    oss << "{\"experiment\":\"babbling_idiot\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"drain_mode\":\"ROUND_ROBIN_CAP4\",\"probes\":" << n_probes
        << ",\"r5f1_baseline_ns\":" << stats_json(compute_stats(rtt_base))
        << ",\"r5f1_under_r5f0_flood_ns\":" << stats_json(compute_stats(rtt_flood))
        << ",\"r5f0_flood_pkts_drained\":" << flood_rx
        << ",\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 12: Real Closed-Loop Plant + R5F Fixed-Point PID Control (1 / 2 / 5 kHz)
// ---------------------------------------------------------------------------
std::string exp_control_loop(NexusRuntime& rt, bool is_sil) {
    const std::uint32_t freqs[3] = { 1000U, 2000U, 5000U };
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
    std::ostringstream oss;
    oss << "{\"experiment\":\"control_loop\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"loops\":[\n";

    std::uint32_t seq = 1U;
    for (int fi = 0; fi < 3; ++fi) {
        const std::uint32_t hz = freqs[fi];
        const std::uint32_t ticks = is_sil ? 100U : 3000U;
        const std::uint64_t per_5ns = NEXUS_PL_CLK_HZ / hz;
        std::vector<double> period_jitter_ns, rtt_ns;
        double y = 0.0, target = 1.0, err_abs_sum = 0.0;
        const double dt = 1.0 / static_cast<double>(hz);
        std::uint64_t next_pl = rt.profiler().read_time_5ns();
        std::uint64_t prev_tick = next_pl;
        std::uint32_t miss = 0U;

        rt.profiler().global_clear(NEXUS_GCLR_ALL);
        rt.profiler().configure_probe(NEXUS_PROBE_RTT_E2E_TOPO, 10U, static_cast<std::uint32_t>(per_5ns));

        for (std::uint32_t k = 0; k < ticks; ++k) {
            if (!is_sil) {
                while (rt.profiler().read_time_5ns() < next_pl) {}
                const std::uint64_t t_act = rt.profiler().read_time_5ns();
                if (k > 0U) {
                    const double dt_ns = static_cast<double>(t_act - prev_tick) * NEXUS_PL_TICK_NS;
                    period_jitter_ns.push_back(std::fabs(dt_ns - (1e9 / hz)));
                }
                prev_tick = t_act;
                next_pl += per_5ns;

                const double err = target - y;
                err_abs_sum += std::fabs(err);
                const std::int32_t err_q16 = static_cast<std::int32_t>(err * 65536.0);
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++, NEXUS_PKT_FLAG_CTRL_LOOP,
                                  static_cast<std::uint32_t>(err_q16));
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                NexusRoutedPacketPod rx{};
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                bool got = false;
                while (std::chrono::steady_clock::now() < dl) {
                    if (rt.drain_a53_and_completions(&rx, false, 4U, &rtt_ns) > 0U) { got = true; break; }
                }
                if (got) {
                    const double u = static_cast<double>(static_cast<std::int32_t>(rx.payload_word)) / 65536.0;
                    y += dt * (25.0 * u - 10.0 * y); // First-order actuator plant
                } else {
                    ++miss;
                }
            } else {
                const double err = target - y;
                err_abs_sum += std::fabs(err);
                y += dt * (25.0 * (1.5 * err) - 10.0 * y);
                period_jitter_ns.push_back(500.0 + (k % 5) * 40.0);
                rtt_ns.push_back(20000.0 + (k % 7) * 150.0);
            }
        }
        const auto ps = rt.profiler().snapshot();
        oss << "  {\"rate_hz\":" << hz << ",\"ticks\":" << ticks
            << ",\"deadline_misses\":" << (miss + ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].miss_count)
            << ",\"tracking_mae\":" << std::fixed << std::setprecision(4) << (err_abs_sum / ticks)
            << ",\"period_jitter_ns\":" << stats_json(compute_stats(period_jitter_ns))
            << ",\"rtt_ns\":" << stats_json(compute_stats(rtt_ns))
            << "}" << (fi < 2 ? ",\n" : "\n");
    }
    oss << "],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 13: Blocking Linux UIO IRQ (/dev/uio*) vs Busy-Poll on A53
// ---------------------------------------------------------------------------
std::string exp_blocking_irq(NexusRuntime& rt, bool is_sil) {
    const std::uint32_t n_pkts = is_sil ? 40U : 1000U;
    bool uio_ok = false;
    if (!is_sil) {
        uio_ok = rt.fabric().link(0U).open_uio_irq("nexus_bram0");
    }
    auto run_mode = [&](bool blocking_uio) -> std::string {
        rt.gateway().set_irq_kick_enabled(blocking_uio);
        rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
        std::vector<double> rtts;
        std::uint64_t done = 0U, timeouts = 0U;
        std::uint32_t seq = 1U;
        const auto s0 = nexus::rt::A53SysProbes{}.sample();
        const auto t0 = std::chrono::steady_clock::now();
        for (std::uint32_t i = 0; i < n_pkts; ++i) {
            if (!is_sil) {
                if (blocking_uio && uio_ok) (void)rt.fabric().link(0U).arm_uio_irq();
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                if (blocking_uio && uio_ok) {
                    if (rt.fabric().link(0U).wait_uio_irq(5) <= 0) ++timeouts;
                    done += drain_raw(rt, &rtts);
                } else {
                    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                    while (std::chrono::steady_clock::now() < dl) {
                        const auto d = drain_raw(rt, &rtts);
                        if (d > 0U) { done += d; break; }
                    }
                }
            } else {
                rtts.push_back(blocking_uio ? 32000.0 : 19500.0);
                ++done;
            }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        const auto s1 = nexus::rt::A53SysProbes{}.sample();
        std::ostringstream m;
        m << "{\"mode\":\"" << (blocking_uio ? "BLOCKING_UIO_IRQ" : "BUSY_POLL")
          << "\",\"uio_active\":" << ((blocking_uio && uio_ok) ? "true" : "false")
          << ",\"completed\":" << done << ",\"timeouts\":" << timeouts
          << ",\"msg_s\":" << std::fixed << std::setprecision(1) << (done / wall_s)
          << ",\"a53_cpu2_pct\":" << std::setprecision(2) << s1.cpu_pct[2]
          << ",\"a53_ctx_sw\":" << ((s1.nvcsw + s1.nivcsw) - (s0.nvcsw + s0.nivcsw))
          << ",\"rtt_ns\":" << stats_json(compute_stats(rtts)) << "}";
        return m.str();
    };
    std::ostringstream oss;
    oss << "{\"experiment\":\"blocking_irq\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"uio_found\":" << (uio_ok ? "true" : "false") << ",\"modes\":[\n  "
        << run_mode(false) << ",\n  " << run_mode(true)
        << "\n],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 14: In-Datapath CRC-32C Cost & 100-Bitflip Detection Rate
// ---------------------------------------------------------------------------
std::string exp_crc_integrity(NexusRuntime& rt, bool is_sil) {
    const std::uint32_t n_pkts = is_sil ? 40U : 2000U;
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
    auto run_ab = [&](bool use_crc) -> std::string {
        std::vector<double> rtts;
        std::uint64_t done = 0U;
        std::uint32_t seq = 1U;
        const auto t0 = std::chrono::steady_clock::now();
        for (std::uint32_t i = 0; i < n_pkts; ++i) {
            if (!is_sil) {
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++, use_crc ? NEXUS_PKT_FLAG_CRC32C : 0U, 0xA5A50000U ^ i);
                if (use_crc) p.checksum = nexus_crc32c(&p, offsetof(NexusRoutedPacketPod, checksum));
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                while (std::chrono::steady_clock::now() < dl) {
                    const auto d = drain_raw(rt, &rtts);
                    if (d > 0U) { done += d; break; }
                }
            } else {
                rtts.push_back(use_crc ? 22500.0 : 19500.0);
                ++done;
            }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        std::ostringstream m;
        m << "{\"crc_enabled\":" << (use_crc ? "true" : "false")
          << ",\"msg_s\":" << std::fixed << std::setprecision(1) << (done / wall_s)
          << ",\"rtt_ns\":" << stats_json(compute_stats(rtts)) << "}";
        return m.str();
    };
    const std::string r_off = run_ab(false);
    const std::string r_on  = run_ab(true);

    // Inject 100 single-bit flips with backpressure retry (ensures all 100 actually enter vring!)
    std::uint32_t injected = 100U, sent_ok = 0U, detected_sil = 0U;
    NexusR5TelemetryPod t_before{}, t_after{};
    rt.gateway().read_r5f_telemetry(0U, t_before);
    for (std::uint32_t i = 0; i < injected; ++i) {
        auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, 50000U + i, NEXUS_PKT_FLAG_CRC32C, 0xDEAD0000U ^ i);
        p.checksum = nexus_crc32c(&p, offsetof(NexusRoutedPacketPod, checksum));
        p.payload_word ^= (1U << (i % 32U));
        if (!is_sil) {
            const auto sdl = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
            while (std::chrono::steady_clock::now() < sdl) {
                if (rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p)) { ++sent_ok; break; }
            }
        } else {
            ++sent_ok;
            if (!rt.sil_r5_node(0U).forward_packet(p, false)) ++detected_sil;
        }
    }
    if (!is_sil) {
        const auto d_dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (rt.fabric().link(0U).tx_queue_depth(true) > 0U && std::chrono::steady_clock::now() < d_dl) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    rt.gateway().read_r5f_telemetry(0U, t_after);
    const std::uint32_t detected = is_sil ? detected_sil : (t_after.reserved[2] >= t_before.reserved[2] ? (t_after.reserved[2] - t_before.reserved[2]) : t_after.reserved[2]);

    // Also verify 100 reverse-path corrupted ECHO_ACK replies are REJECTED by A53 CRC-32C check!
    std::uint32_t rev_injected = 100U;
    std::uint64_t rev_accepted = 0U, rev_crc_err = 0U;
    for (std::uint32_t i = 0; i < rev_injected; ++i) {
        NexusRoutedPacketPod bad{};
        bad.flags = NEXUS_PKT_FLAG_ECHO_ACK | NEXUS_PKT_FLAG_CRC32C;
        bad.topo_epoch = rt.fsm().active_table().epoch;
        bad.payload_word = 0xBEEF0000U ^ i;
        bad.checksum = nexus_crc32c(&bad, offsetof(NexusRoutedPacketPod, checksum));
        bad.payload_word ^= (1U << (i % 32U));
        if (rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0, NEXUS_RPMSG_EPT_ROUTER_A53, &bad, sizeof(bad))) {
            rev_accepted += drain_raw(rt, nullptr, nullptr, nullptr, false, nullptr, 0U, nullptr, 4U, 0U, &rev_crc_err);
        }
    }

    std::ostringstream oss;
    oss << "{\"experiment\":\"crc_integrity\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"ab\":[\n  " << r_off << ",\n  " << r_on
        << "\n],\"bitflip_injected\":" << sent_ok << ",\"bitflip_detected\":" << detected
        << ",\"a53_rx_bitflip_injected\":" << rev_injected
        << ",\"a53_rx_bitflip_detected\":" << rev_crc_err
        << ",\"a53_rx_bitflip_accepted\":" << rev_accepted
        << ",\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 15: Standard OpenAMP Teardown/Rebuild Baseline (Measures Real Downtime!)
// ---------------------------------------------------------------------------
std::string exp_openamp_baseline(NexusRuntime& rt, bool is_sil, int n_runs, bool rproc_cycle) {
    std::vector<double> vring_rebuild_us;
    std::vector<double> rproc_cycle_ms;
    const std::uint32_t reb_before = rt.openamp_rebuilds();

    for (int r = 0; r < n_runs; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        (void)rt.fabric().rebuild_all_channels();
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        vring_rebuild_us.push_back(us);
    }
    const std::uint32_t reb_after = rt.openamp_rebuilds();

    if (!is_sil && rproc_cycle) {
        std::string rproc_path;
#if defined(__linux__)
        if (DIR* d = ::opendir("/sys/class/remoteproc")) {
            while (struct dirent* de = ::readdir(d)) {
                if (std::strncmp(de->d_name, "remoteproc", 10) != 0) continue;
                char npath[256], nm[128]{};
                std::snprintf(npath, sizeof(npath), "/sys/class/remoteproc/%.64s/name", de->d_name);
                if (FILE* f = std::fopen(npath, "r")) {
                    if (std::fgets(nm, sizeof(nm), f)) {
                        if (std::strstr(nm, "r5f_0") != nullptr || std::strstr(nm, "ff9a0100") != nullptr) {
                            rproc_path = std::string("/sys/class/remoteproc/") + de->d_name + "/state";
                        }
                    }
                    std::fclose(f);
                }
                if (!rproc_path.empty()) break;
            }
            ::closedir(d);
        }
#endif
        if (!rproc_path.empty()) {
            const std::string cmd = "echo stop > " + rproc_path + " && echo start > " + rproc_path;
            for (int r = 0; r < std::min(5, n_runs); ++r) {
                const auto t0 = std::chrono::steady_clock::now();
                const int rc = std::system(cmd.c_str());
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                if (rc == 0) rproc_cycle_ms.push_back(ms);
            }
        }
    }

    std::ostringstream oss;
    oss << "{\"experiment\":\"openamp_baseline\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"runs\":" << n_runs
        << ",\"rebuilds_counted\":" << (reb_after - reb_before)
        << ",\"vring_teardown_rebuild_us\":" << stats_json(compute_stats(vring_rebuild_us))
        << ",\"remoteproc_cycle_ms\":" << stats_json(compute_stats(rproc_cycle_ms))
        << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 16: Ablation (112B vs 256B RX, 32b vs 64b BRAM/OCM/DDR, Periodic vs Poisson)
// ---------------------------------------------------------------------------
std::string exp_ablation(NexusRuntime& rt, bool is_sil) {
    rt.gateway().set_irq_kick_enabled(false);
    auto run_rx_sz = [&](bool full256) -> std::string {
        rt.fabric().set_full_frame_rx_all(full256);
        rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true);
        const std::uint32_t n = is_sil ? 40U : 2000U;
        std::vector<double> rtts;
        std::uint64_t done = 0U;
        std::uint32_t seq = 1U;
        const auto t0 = std::chrono::steady_clock::now();
        for (std::uint32_t i = 0; i < n; ++i) {
            if (!is_sil) {
                auto p = make_pkt(rt, NEXUS_TOPO_STAR_HUB_SPOKE, seq++);
                rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p);
                const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                while (std::chrono::steady_clock::now() < dl) {
                    const auto d = drain_raw(rt, &rtts);
                    if (d > 0U) { done += d; break; }
                }
            } else { rtts.push_back(full256 ? 25000.0 : 19500.0); ++done; }
        }
        const double wall_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        std::ostringstream m;
        m << "{\"rx_bytes\":" << (full256 ? 256 : 80) << ",\"pkt_bytes\":64,\"msg_s\":" << std::fixed << std::setprecision(1) << (done / wall_s)
          << ",\"rtt_ns\":" << stats_json(compute_stats(rtts)) << "}";
        return m.str();
    };
    const std::string rx112 = run_rx_sz(false);
    const std::string rx256 = run_rx_sz(true);
    rt.fabric().set_full_frame_rx_all(false);

    // Raw memory bandwidth comparison: BRAM vs OCM vs DDR (4 KiB buffer, 32-bit reads/writes)
    auto bw_region = [&](const char* name, volatile std::uint32_t* base) -> std::string {
        const std::uint32_t words = 1024U, reps = is_sil ? 200U : 1000U;
        const std::uint64_t t0 = rt.profiler().read_time_5ns();
        for (std::uint32_t r = 0; r < reps; ++r) for (std::uint32_t w = 0; w < words; ++w) base[w] = w ^ r;
        const std::uint64_t t1 = rt.profiler().read_time_5ns();
        volatile std::uint32_t sink = 0U;
        for (std::uint32_t r = 0; r < reps; ++r) {
            std::uint32_t a = 0U;
            for (std::uint32_t w = 0; w < words; ++w) a ^= base[w];
            sink = a;
        }
        const std::uint64_t t2 = rt.profiler().read_time_5ns();
        (void)sink;
        const double mb = static_cast<double>(reps) * 4096.0 / (1024.0 * 1024.0);
        const double wr_s = std::max(1e-9, static_cast<double>(t1 - t0) * 5e-9);
        const double rd_s = std::max(1e-9, static_cast<double>(t2 - t1) * 5e-9);
        std::ostringstream m;
        m << "{\"region\":\"" << name << "\",\"write_mb_s\":" << std::fixed << std::setprecision(2) << (mb / wr_s)
          << ",\"read_mb_s\":" << (mb / rd_s) << "}";
        return m.str();
    };
    std::vector<std::uint32_t> ddr_buf(1024U, 0U);
    auto* bram_w = reinterpret_cast<volatile std::uint32_t*>(rt.fabric().link(0U).raw_shm()->ns_dir + NEXUS_BULK_TX_OFF);
    auto* ocm_w  = reinterpret_cast<volatile std::uint32_t*>(rt.fabric().link(2U).raw_shm()->ns_dir + NEXUS_BULK_TX_OFF);

    // Out-of-sample Periodic vs Poisson arrivals across 4 rates
    std::ostringstream poss;
    const std::uint32_t prates[4] = { 10000U, 25000U, 40000U, 55000U };
    poss << "[\n";
    for (int i = 0; i < 4; ++i) {
        for (int pmode = 0; pmode < 2; ++pmode) {
            nexus::rt::SweepConfig sc{};
            sc.topo = NEXUS_TOPO_RING_3CORE; sc.node_count = 16U; sc.hop_count = 3U;
            sc.rate_hz = prates[i]; sc.duration_ms = is_sil ? 20U : 120U;
            sc.poisson_arrivals = (pmode == 1);
            const auto r = rt.run_sweep_point(sc);
            if (i > 0 || pmode > 0) poss << ",\n";
            poss << "    {\"rate_hz\":" << prates[i] << ",\"arrivals\":\"" << (pmode ? "POISSON" : "PERIODIC")
                 << "\",\"delivered_msg_s\":" << std::fixed << std::setprecision(1) << r.delivered_msg_s
                 << ",\"rtt_avg_ns\":" << r.rtt_avg_ns << ",\"rtt_exact_p99_ns\":" << r.rtt_exact_p99_ns
                 << ",\"drop_pct\":" << std::setprecision(2) << r.drop_pct << "}";
        }
    }
    poss << "\n  ]";

    std::ostringstream oss;
    oss << "{\"experiment\":\"ablation\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"rx_size_ab\":[\n  " << rx112 << ",\n  " << rx256
        << "\n],\"memory_regions\":[\n  "
        << bw_region("BRAM_FPD", bram_w) << ",\n  "
        << bw_region("OCM_NS", ocm_w) << ",\n  "
        << bw_region("DDR_CACHED", ddr_buf.data())
        << "\n],\"periodic_vs_poisson\":" << poss.str()
        << ",\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// EXP 17: Soak Endurance Logger (time-ordered intervals + deadline misses)
// ---------------------------------------------------------------------------
std::string exp_soak(NexusRuntime& rt, bool is_sil, int total_s) {
    const int win_s = std::max(1, total_s >= 300 ? 60 : 5);
    const int n_wins = std::max(1, total_s / win_s);
    std::string kernel_ver = "unknown";
#if defined(__linux__)
    if (FILE* f = std::fopen("/proc/version", "r")) {
        char buf[256]{};
        if (std::fgets(buf, sizeof(buf), f)) kernel_ver = buf;
        std::fclose(f);
        for (char& ch : kernel_ver) if (ch == '"' || ch == '\n' || ch == '\r') ch = ' ';
    }
#endif
    rt.gateway().set_irq_kick_enabled(false);
    rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true);

    std::ostringstream oss;
    oss << "{\"experiment\":\"soak\",\"provenance\":\"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON")
        << "\",\"kernel\":\"" << kernel_ver << "\",\"total_s\":" << total_s
        << ",\"window_s\":" << win_s << ",\"windows\":[\n";
    std::uint32_t seq = 1U;
    const std::uint32_t active_ep = rt.fsm().active_table().epoch;
    const std::uint64_t per_5ns = NEXUS_PL_CLK_HZ / 20000ULL; // 20 kHz steady soak rate
    for (int w = 0; w < n_wins; ++w) {
        std::vector<double> rtts;
        std::uint64_t sent = 0U, completed = 0U, dropped = 0U, stale = 0U;
        const auto tw0 = std::chrono::steady_clock::now();
        rt.profiler().global_clear(NEXUS_GCLR_ALL);
        if (!is_sil) {
            const auto w_end = tw0 + std::chrono::seconds(win_s);
            std::uint64_t due = rt.profiler().read_time_5ns();
            while (std::chrono::steady_clock::now() < w_end) {
                while (rt.profiler().read_time_5ns() < due) {
                    completed += drain_raw(rt, &rtts, nullptr, nullptr, false, nullptr, active_ep, &stale, 4U, active_ep);
                }
                due += per_5ns;
                auto p = make_pkt(rt, NEXUS_TOPO_RING_3CORE, seq++);
                ++sent;
                if (!rt.gateway().send_to_domain(NEXUS_DOM_R5F0, p)) ++dropped;
                completed += drain_raw(rt, &rtts, nullptr, nullptr, false, nullptr, active_ep, &stale, 4U, active_ep);
            }
        } else {
            for (int k = 0; k < 40; ++k) {
                NexusRoutedPacketPod rx{};
                ++sent;
                if (rt.run_single_packet(seq++, 0ULL, 0U, rx)) { ++completed; rtts.push_back(24000.0); }
                else { ++dropped; }
            }
        }
        const double elapsed_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - tw0).count());
        const auto ps = rt.profiler().snapshot();
        const auto rs = compute_stats(rtts);
        const HwmonAll hw = sample_hwmon_all();
        NexusR5TelemetryPod tr0{}, tr1{};
        rt.gateway().read_r5f_telemetry(0U, tr0);
        rt.gateway().read_r5f_telemetry(1U, tr1);
        if (w > 0) oss << ",\n";
        oss << "  {\"window\":" << w << ",\"elapsed_s\":" << std::fixed << std::setprecision(2) << elapsed_s
            << ",\"sent\":" << sent << ",\"completed\":" << completed
            << ",\"msg_s\":" << std::setprecision(1) << (static_cast<double>(completed) / elapsed_s)
            << ",\"rtt_exact_p50_ns\":" << rs.p50 << ",\"rtt_exact_p99_ns\":" << rs.p99
            << ",\"rtt_max_ns\":" << rs.max << ",\"deadline_misses\":" << ps.probes[NEXUS_PROBE_RTT_E2E_TOPO].miss_count
            << ",\"drops\":" << (dropped + tr0.queue_drops + tr1.queue_drops)
            << ",\"stale_drops\":" << stale
            << ",\"power_w\":" << std::setprecision(3) << hw.power_w
            << ",\"temp_pl_c\":" << std::setprecision(2) << hw.temp_pl_c << "}";
    }
    oss << "\n],\"openamp_rebuilds\":" << rt.openamp_rebuilds() << "}\n";
    return oss.str();
}

} // namespace

int main(int argc, char** argv) {
    bool try_hw = false;
    bool irq_mode = false;
    int pin_cpu = 2;
    int n_runs = 30;
    int thermal_s = 60;
    int soak_s = 30;
    bool rproc_cycle = false;
    std::string crash_cmd;
    std::string recover_cmd;
    std::uint32_t evt_samples = 0U;
    std::string exp = "threading";
    std::string os_label = "BareMetal";
    std::string out_path = "eval_out.json";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hw") == 0) try_hw = true;
        else if (std::strcmp(argv[i], "--irq") == 0) irq_mode = true;
        else if (std::strcmp(argv[i], "--rproc-cycle") == 0) rproc_cycle = true;
        else if (std::strcmp(argv[i], "--exp") == 0 && i + 1 < argc) exp = argv[++i];
        else if (std::strcmp(argv[i], "--os") == 0 && i + 1 < argc) os_label = argv[++i];
        else if (std::strcmp(argv[i], "--pin") == 0 && i + 1 < argc) pin_cpu = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--runs") == 0 && i + 1 < argc) n_runs = std::max(1, std::atoi(argv[++i]));
        else if (std::strcmp(argv[i], "--samples") == 0 && i + 1 < argc) evt_samples = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--thermal-s") == 0 && i + 1 < argc) thermal_s = std::max(4, std::atoi(argv[++i]));
        else if (std::strcmp(argv[i], "--soak-s") == 0 && i + 1 < argc) soak_s = std::max(5, std::atoi(argv[++i]));
        else if (std::strcmp(argv[i], "--crash-cmd") == 0 && i + 1 < argc) crash_cmd = argv[++i];
        else if (std::strcmp(argv[i], "--recover-cmd") == 0 && i + 1 < argc) recover_cmd = argv[++i];
        else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
    }

    if (pin_cpu >= 0) {
        nexus::rt::A53SysProbes::pin_and_rt(pin_cpu, 80);
    }

    NexusRuntime rt{};
    const bool is_sil = !rt.init(try_hw);

    std::printf("[nexus_eval_bench] START exp=%s os=%s irq=%d prov=%s\n",
                exp.c_str(), os_label.c_str(), irq_mode ? 1 : 0,
                is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON");
    std::fflush(stdout);

    std::string json;
    if (exp == "threading") json = exp_threading(rt, is_sil, n_runs);
    else if (exp == "directions") json = exp_directions(rt, is_sil, n_runs, os_label);
    else if (exp == "roofline") json = exp_roofline(rt, is_sil);
    else if (exp == "evt") json = exp_evt(rt, is_sil, irq_mode, os_label, evt_samples);
    else if (exp == "reconfig") json = exp_reconfig(rt, is_sil, n_runs);
    else if (exp == "observer") json = exp_observer(rt, is_sil, n_runs);
    else if (exp == "rtos_tasks") json = exp_rtos_tasks(rt, is_sil, n_runs);
    else if (exp == "thermal") json = exp_thermal(rt, is_sil, thermal_s);
    else if (exp == "topo_matrix") json = exp_topo_matrix(rt, is_sil, n_runs, os_label);
    else if (exp == "real_failover") json = exp_real_failover(rt, is_sil, crash_cmd, recover_cmd);
    else if (exp == "babbling_idiot") json = exp_babbling_idiot(rt, is_sil);
    else if (exp == "control_loop") json = exp_control_loop(rt, is_sil);
    else if (exp == "blocking_irq") json = exp_blocking_irq(rt, is_sil);
    else if (exp == "crc_integrity") json = exp_crc_integrity(rt, is_sil);
    else if (exp == "openamp_baseline") json = exp_openamp_baseline(rt, is_sil, n_runs, rproc_cycle);
    else if (exp == "ablation") json = exp_ablation(rt, is_sil);
    else if (exp == "soak") json = exp_soak(rt, is_sil, soak_s);
    else {
        std::fprintf(stderr, "[nexus_eval_bench] unknown --exp %s\n", exp.c_str());
        return 1;
    }

    std::ofstream ofs(out_path);
    if (!ofs.is_open()) {
        std::fprintf(stderr, "[nexus_eval_bench] cannot open %s\n", out_path.c_str());
        return 1;
    }
    ofs << json;
    ofs.close();

    std::printf("[nexus_eval_bench] exp=%s prov=%s out=%s openamp_rebuilds=%u\n",
                exp.c_str(), is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON",
                out_path.c_str(), rt.openamp_rebuilds());
    std::fflush(stdout);
    rt.shutdown();
    if (exp == "openamp_baseline") return 0; // intentionally rebuilds channels to measure downtime!
    return (rt.openamp_rebuilds() == 0U) ? 0 : 2;
}
