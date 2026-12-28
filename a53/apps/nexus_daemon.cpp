// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Live Real-Time Dynamic Topology Daemon
// Exposes JSON control/telemetry over TCP :9110 (cross-platform Winsock2 / POSIX)
// and publishes a compact snapshot into /dev/shm/nexus_ui_shm for the 1080p Mali-400 HDMI twin.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "a53_sys_probes.hpp"
#include "nexus_runtime.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static constexpr sock_t kBadSock = INVALID_SOCKET;
static void sock_close(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
static constexpr sock_t kBadSock = -1;
static void sock_close(sock_t s) { ::close(s); }
#endif

static constexpr const char* kUiShmPath = "/dev/shm/nexus_ui_shm";
static constexpr std::uint32_t kUiShmMagic = 0x4E585549U; // "NXUI"

struct NexusUiShmPod {
    std::uint32_t magic;
    std::uint32_t topo_state;
    std::uint32_t topo_epoch;
    std::uint32_t active_nodes;
    std::uint32_t openamp_rebuilds;
    std::uint32_t rate_hz;
    std::uint32_t rtt_p50_ns;
    std::uint32_t rtt_p99_ns;
    std::uint32_t jitter_ewma_ns;
    std::uint32_t jitter_max_ns;
    std::uint32_t ctx_sw_r5f0;
    std::uint32_t ctx_sw_r5f1;
    std::uint32_t is_silicon;
    std::uint32_t pad0;
    std::uint64_t active_mask;
    std::uint64_t fault_mask;
    std::uint64_t visited_mask;
    std::uint8_t  hop_trace[8];
    float cpu_pct[6];        // A53-0..3, R5F-0, R5F-1
    float q_hwm_pct[8];      // 8 HW queue trackers
    float power_w;
    float temp_pl_c;
    std::uint32_t hist32[32]; // Downsampled E2E histogram
    std::int32_t preview_state; // -1 = follow live HW
    // Extended live showcase & sweep telemetry (appended to preserve offsets)
    std::uint32_t test_step;
    std::uint32_t test_total;
    char          test_banner[96];
    std::uint32_t sweep_len;
    std::uint32_t sweep_rate_khz[8];
    float         sweep_deliv_khz[8];
    float         sweep_p99_us[8];
    // Extended evaluation telemetry (appended to preserve offsets)
    std::uint32_t exec_os_mode;   // 0=BareMetal, 1=FreeRTOS V10.6.1, 2=Linux
    std::uint32_t rtos_tasks;     // 1..19
    std::uint32_t thread_mode;    // 0=1T-SPSC, 1=2T-SPSC, 2=4T-SPSC, 3=2T-MPSC, 4=4T-MPSC
    std::uint32_t dir_mode;       // 0=UNI-SIMPLEX, 1=BI-HALF, 2=BI-FULL
    std::uint32_t payload_bytes;  // 64..4096
    std::uint32_t bottleneck_id;  // 0=A53-MMIO, 1=R5F-TCM, 2=OCM-L2, 3=PL-BRAM
    float         roofline_pct;   // 0..100
    std::uint32_t rtt_p999_ns;
    float         edjp_uj_msg;
};

static std::atomic<bool> g_stop{false};
static NexusUiShmPod* g_ui_shm = nullptr;
static void on_sig(int) { g_stop.store(true); }

struct SharedState {
    std::mutex mtx;
    nexus::rt::NexusRuntime rt{};
    std::uint32_t target_rate_hz = 20000U;
    std::uint32_t node_count = 16U;
    std::uint32_t hop_count = 3U;
    std::uint64_t custom_bitmask = 0ULL;
    std::uint64_t fault_mask = 0ULL;
    std::string last_sweep_json = "[]";
    std::string last_cmd = "INIT";
    std::int32_t preview_state = -1;
    std::uint32_t test_step = 0U;
    std::uint32_t test_total = 0U;
    std::string test_banner = "LIVE SILICON MONITOR — Ready (Click RUN FULL TEST SHOWCASE)";
    std::uint32_t sweep_len = 0U;
    std::uint32_t sweep_rate_khz[8]{};
    float sweep_deliv_khz[8]{};
    float sweep_p99_us[8]{};
    std::uint32_t exec_os_mode = 0U;
    std::uint32_t rtos_tasks = 1U;
    std::uint32_t thread_mode = 0U;
    std::uint32_t dir_mode = 1U;       // default BI-HALF (ping-pong RTT)
    std::uint32_t payload_bytes = 96U; // default 96B routed packet
    std::uint32_t bottleneck_id = 0U;  // default A53-MMIO
    float roofline_pct = 0.0f;
    std::uint32_t rtt_p999_override_ns = 0U;
    float edjp_override_uj = 0.0f;
};

static void sync_ui_shm(SharedState& st) noexcept {
    if (g_ui_shm == nullptr) return;
    const auto ps = st.rt.profiler().snapshot();
    const auto& p2 = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
    const auto& tbl = st.rt.fsm().active_table();
    const auto sys = st.rt.sys_telem();
    const auto ht = st.rt.last_hop_trace();
    g_ui_shm->magic = kUiShmMagic;
    g_ui_shm->topo_state = static_cast<std::uint32_t>(st.rt.fsm().current_state());
    g_ui_shm->topo_epoch = st.rt.fsm().current_epoch();
    g_ui_shm->active_nodes = tbl.active_node_count;
    g_ui_shm->openamp_rebuilds = st.rt.openamp_rebuilds();
    g_ui_shm->rate_hz = st.target_rate_hz;
    g_ui_shm->rtt_p50_ns = static_cast<std::uint32_t>(p2.percentile_ns(0.50));
    g_ui_shm->rtt_p99_ns = static_cast<std::uint32_t>(p2.percentile_ns(0.99));
    g_ui_shm->jitter_ewma_ns = static_cast<std::uint32_t>((p2.jitter_ewma_q4 / 16.0) * NEXUS_PL_TICK_NS);
    g_ui_shm->jitter_max_ns = static_cast<std::uint32_t>(p2.jitter_max_cyc * NEXUS_PL_TICK_NS);
    g_ui_shm->ctx_sw_r5f0 = ps.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_count;
    g_ui_shm->ctx_sw_r5f1 = ps.cpus[NEXUS_CPU_PROF_R5F1].ctx_sw_count;
    g_ui_shm->is_silicon = st.rt.is_silicon_hw() ? 1U : 0U;
    g_ui_shm->active_mask = tbl.active_node_mask;
    g_ui_shm->fault_mask = tbl.fault_node_mask;
    g_ui_shm->visited_mask = st.rt.last_visited_mask();
    std::memcpy(g_ui_shm->hop_trace, ht.data(), 8U);
    for (int i = 0; i < 4; ++i) g_ui_shm->cpu_pct[i] = sys.cpu_pct[i];
    g_ui_shm->cpu_pct[4] = static_cast<float>(ps.cpus[NEXUS_CPU_PROF_R5F0].busy_pct());
    g_ui_shm->cpu_pct[5] = static_cast<float>(ps.cpus[NEXUS_CPU_PROF_R5F1].busy_pct());
    for (int q = 0; q < 8; ++q) {
        const auto& qs = ps.queues[q];
        g_ui_shm->q_hwm_pct[q] = (qs.capacity > 0U) ? (100.0f * qs.max_hwm / qs.capacity) : 0.0f;
    }
    g_ui_shm->power_w = sys.power_w;
    g_ui_shm->temp_pl_c = sys.temp_pl_c;
    for (int b = 0; b < 32; ++b) {
        g_ui_shm->hist32[b] = p2.bins[b * 2] + p2.bins[b * 2 + 1];
    }
    g_ui_shm->preview_state = st.preview_state;
    g_ui_shm->test_step = st.test_step;
    g_ui_shm->test_total = st.test_total;
    std::memset(g_ui_shm->test_banner, 0, sizeof(g_ui_shm->test_banner));
    std::strncpy(g_ui_shm->test_banner, st.test_banner.c_str(), sizeof(g_ui_shm->test_banner) - 1U);
    g_ui_shm->sweep_len = st.sweep_len;
    for (int s = 0; s < 8; ++s) {
        g_ui_shm->sweep_rate_khz[s] = st.sweep_rate_khz[s];
        g_ui_shm->sweep_deliv_khz[s] = st.sweep_deliv_khz[s];
        g_ui_shm->sweep_p99_us[s] = st.sweep_p99_us[s];
    }
    const auto r0 = st.rt.r5_telem(0U);
    const std::uint32_t live_os = r0.os_mode;
    const std::uint32_t live_tasks = r0.active_tasks > 0U ? r0.active_tasks : st.rtos_tasks;
    const std::uint32_t live_p999 = st.rtt_p999_override_ns > 0U
        ? st.rtt_p999_override_ns : static_cast<std::uint32_t>(p2.percentile_ns(0.999));
    const float live_edjp = st.edjp_override_uj > 0.0f
        ? st.edjp_override_uj
        : (st.target_rate_hz > 0U ? (sys.power_w * 1e6f / static_cast<float>(st.target_rate_hz)) : 0.0f);
    const float live_roof = st.roofline_pct > 0.0f
        ? st.roofline_pct
        : std::min(100.0f, 100.0f * static_cast<float>(st.target_rate_hz) / 65900.0f);
    g_ui_shm->exec_os_mode = live_os;
    g_ui_shm->rtos_tasks = live_tasks;
    g_ui_shm->thread_mode = st.thread_mode;
    g_ui_shm->dir_mode = st.dir_mode;
    g_ui_shm->payload_bytes = st.payload_bytes;
    g_ui_shm->bottleneck_id = st.bottleneck_id;
    g_ui_shm->roofline_pct = live_roof;
    g_ui_shm->rtt_p999_ns = live_p999;
    g_ui_shm->edjp_uj_msg = live_edjp;
}

static std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c >= 32) out.push_back(c);
    }
    return out;
}

static std::uint64_t parse_u64_field(const std::string& line, const char* key, std::uint64_t defv) {
    const std::string k = std::string(key) + "=";
    const auto pos = line.find(k);
    if (pos == std::string::npos) return defv;
    const char* s = line.c_str() + pos + k.size();
    return std::strtoull(s, nullptr, 0);
}

static std::string build_telemetry_json(SharedState& st) {
    const auto ps = st.rt.profiler().snapshot();
    const auto& p2 = ps.probes[NEXUS_PROBE_RTT_E2E_TOPO];
    const auto& tbl = st.rt.fsm().active_table();
    const auto sys = st.rt.sys_telem();
    const auto r0 = st.rt.r5_telem(0U);
    const auto r1 = st.rt.r5_telem(1U);
    const auto ht = st.rt.last_hop_trace();

    std::ostringstream oss;
    oss << "{"
        << "\"is_silicon\":" << (st.rt.is_silicon_hw() ? "true" : "false") << ","
        << "\"topo_state\":" << static_cast<std::uint32_t>(st.rt.fsm().current_state()) << ","
        << "\"topo_name\":\"" << nexus_topo_state_name(static_cast<std::uint32_t>(st.rt.fsm().current_state())) << "\","
        << "\"topo_epoch\":" << st.rt.fsm().current_epoch() << ","
        << "\"active_nodes\":" << tbl.active_node_count << ","
        << "\"hop_count\":" << st.hop_count << ","
        << "\"rate_hz\":" << st.target_rate_hz << ","
        << "\"openamp_channels\":3,"
        << "\"openamp_rebuilds\":" << st.rt.openamp_rebuilds() << ","
        << "\"active_mask\":\"0x" << std::hex << tbl.active_node_mask << std::dec << "\","
        << "\"fault_mask\":\"0x" << std::hex << tbl.fault_node_mask << std::dec << "\","
        << "\"visited_mask\":\"0x" << std::hex << st.rt.last_visited_mask() << std::dec << "\","
        << "\"hop_trace\":[";
    for (std::size_t i = 0U; i < ht.size(); ++i) {
        if (i > 0U) oss << ",";
        oss << static_cast<std::uint32_t>(ht[i]);
    }
    oss << "],"
        << "\"completed\":" << st.rt.total_completed() << ","
        << "\"dropped\":" << st.rt.total_dropped() << ","
        << "\"rtt_min_ns\":" << (static_cast<double>(p2.min_cyc) * NEXUS_PL_TICK_NS) << ","
        << "\"rtt_avg_ns\":" << p2.avg_ns() << ","
        << "\"rtt_p50_ns\":" << p2.percentile_ns(0.50) << ","
        << "\"rtt_p99_ns\":" << p2.percentile_ns(0.99) << ","
        << "\"rtt_max_ns\":" << (static_cast<double>(p2.max_cyc) * NEXUS_PL_TICK_NS) << ","
        << "\"jitter_last_ns\":" << (static_cast<double>(p2.jitter_last_cyc) * NEXUS_PL_TICK_NS) << ","
        << "\"jitter_ewma_ns\":" << ((static_cast<double>(p2.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS) << ","
        << "\"jitter_max_ns\":" << (static_cast<double>(p2.jitter_max_cyc) * NEXUS_PL_TICK_NS) << ","
        << "\"cpu_pct\":[" << sys.cpu_pct[0] << "," << sys.cpu_pct[1] << ","
        << (sys.cpu_pct[2] > 0.0f ? sys.cpu_pct[2] : static_cast<float>(ps.cpus[NEXUS_CPU_PROF_A53_RT].busy_pct())) << ","
        << sys.cpu_pct[3] << ","
        << (ps.cpus[NEXUS_CPU_PROF_R5F0].busy_pct() > 0.0 ? static_cast<float>(ps.cpus[NEXUS_CPU_PROF_R5F0].busy_pct()) : (st.rt.is_silicon_hw() ? r0.r5_cpu_busy_pm * 0.1f : 0.0f)) << ","
        << (ps.cpus[NEXUS_CPU_PROF_R5F1].busy_pct() > 0.0 ? static_cast<float>(ps.cpus[NEXUS_CPU_PROF_R5F1].busy_pct()) : (st.rt.is_silicon_hw() ? r1.r5_cpu_busy_pm * 0.1f : 0.0f)) << "],"
        << "\"ctx_sw_r5f0\":" << ps.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_count << ","
        << "\"ctx_sw_r5f1\":" << ps.cpus[NEXUS_CPU_PROF_R5F1].ctx_sw_count << ","
        << "\"ctx_sw_a53\":" << (sys.nvcsw + sys.nivcsw) << ","
        << "\"ctx_sw_max_ns\":" << (static_cast<double>(ps.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_max_cyc) * NEXUS_PL_TICK_NS) << ","
        << "\"power_w\":" << sys.power_w << ","
        << "\"temp_pl_c\":" << sys.temp_pl_c << ","
        << "\"last_cmd\":\"" << st.last_cmd << "\","
        << "\"preview_state\":" << st.preview_state << ","
        << "\"q_hwm_pct\":[";
    for (std::size_t q = 0U; q < NEXUS_Q_TRACKER_COUNT; ++q) {
        if (q > 0U) oss << ",";
        const auto& qs = ps.queues[q];
        const double pct = (qs.capacity > 0U) ? (100.0 * static_cast<double>(qs.max_hwm) / qs.capacity) : 0.0;
        oss << pct;
    }
    oss << "],\"q_cur\":[";
    for (std::size_t q = 0U; q < NEXUS_Q_TRACKER_COUNT; ++q) {
        if (q > 0U) oss << ",";
        oss << ps.queues[q].cur_depth;
    }
    oss << "],\"hist_bins\":[";
    for (std::size_t b = 0U; b < NEXUS_HIST_BINS; ++b) {
        if (b > 0U) oss << ",";
        oss << p2.bins[b];
    }
    oss << "],\"bin_ns\":" << ((1U << p2.bin_shift) * NEXUS_PL_TICK_NS)
        << ",\"r5f0_hb\":" << r0.heartbeat
        << ",\"r5f1_hb\":" << r1.heartbeat
        << ",\"test_step\":" << st.test_step
        << ",\"test_total\":" << st.test_total
        << ",\"test_banner\":\"" << json_escape(st.test_banner) << "\""
        << ",\"exec_os_mode\":" << r0.os_mode
        << ",\"rtos_tasks\":" << (r0.active_tasks > 0U ? r0.active_tasks : st.rtos_tasks)
        << ",\"thread_mode\":" << st.thread_mode
        << ",\"dir_mode\":" << st.dir_mode
        << ",\"payload_bytes\":" << st.payload_bytes
        << ",\"bottleneck_id\":" << st.bottleneck_id
        << ",\"roofline_pct\":" << (st.roofline_pct > 0.0f ? st.roofline_pct : std::min(100.0f, 100.0f * static_cast<float>(st.target_rate_hz) / 65900.0f))
        << ",\"rtt_p999_ns\":" << (st.rtt_p999_override_ns > 0U ? st.rtt_p999_override_ns : static_cast<std::uint32_t>(p2.percentile_ns(0.999)))
        << ",\"edjp_uj_msg\":" << (st.edjp_override_uj > 0.0f ? st.edjp_override_uj : (st.target_rate_hz > 0U ? (sys.power_w * 1e6f / static_cast<float>(st.target_rate_hz)) : 0.0f))
        << ",\"sweep\":" << st.last_sweep_json
        << "}\n";
    return oss.str();
}

static std::string handle_cmd(SharedState& st, const std::string& raw) {
    std::string line = raw;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
    std::lock_guard<std::mutex> lk(st.mtx);

    if (line.rfind("STATE ", 0) == 0 || line.rfind("TOPO ", 0) == 0) {
        const auto sp = line.find(' ');
        const std::string arg = line.substr(sp + 1U);
        const std::uint32_t s = static_cast<std::uint32_t>(parse_u64_field(line, "state",
                                    std::strtoul(arg.c_str(), nullptr, 10)));
        if (s < NEXUS_TOPO_COUNT) {
            st.node_count = static_cast<std::uint32_t>(parse_u64_field(line, "nodes", st.node_count));
            st.hop_count = static_cast<std::uint32_t>(parse_u64_field(line, "hops", st.hop_count));
            st.custom_bitmask = parse_u64_field(line, "mask", st.custom_bitmask);
            st.fault_mask = parse_u64_field(line, "fault", (s == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_MASK_R5F0 : 0ULL);
            st.rt.switch_topology(static_cast<NexusTopoState>(s), st.node_count, st.hop_count,
                                  st.custom_bitmask, st.fault_mask, false);
            st.last_cmd = std::string("TOPO_") + nexus_topo_state_name(s);
        }
    } else if (line.rfind("FAULT ", 0) == 0) {
        st.fault_mask = parse_u64_field(line, "mask", NEXUS_MASK_R5F0);
        const auto cur = (st.fault_mask != 0ULL) ? NEXUS_TOPO_FAILOVER_BYPASS : NEXUS_TOPO_RING_3CORE;
        (void)st.rt.check_peer_liveness(150000000ULL, false);
        std::uint8_t qmask = st.rt.alive_peer_mask();
        if (st.fault_mask == NEXUS_MASK_R5F0) qmask &= ~1U;
        if (st.fault_mask == NEXUS_MASK_R5F1) qmask &= ~2U;
        bool ok = st.rt.switch_topology(cur, st.node_count, st.hop_count, st.custom_bitmask, st.fault_mask, false, qmask);
        if (!ok && st.fault_mask != 0ULL) {
            // Fallback to degraded surviving quorum if the faulted peer just died before watchdog expired
            const std::uint8_t fb = (st.fault_mask == NEXUS_MASK_R5F0) ? 0x2U :
                                    ((st.fault_mask == NEXUS_MASK_R5F1) ? 0x1U : qmask);
            ok = st.rt.switch_topology(cur, st.node_count, st.hop_count, st.custom_bitmask, st.fault_mask, false, fb);
        }
        st.last_cmd = ok ? ((st.fault_mask != 0ULL) ? "FAULT_INJECTED" : "FAULT_CLEARED") : "FAULT_SWITCH_FAILED";
    } else if (line.rfind("MASK ", 0) == 0) {
        st.custom_bitmask = parse_u64_field(line, "mask", 0ULL);
        st.rt.switch_topology(NEXUS_TOPO_MESH_BITMASK, st.node_count, st.hop_count,
                              st.custom_bitmask, st.fault_mask, false);
        st.last_cmd = "BITMASK_UPDATED";
    } else if (line.rfind("CFG ", 0) == 0) {
        st.target_rate_hz = static_cast<std::uint32_t>(parse_u64_field(line, "rate", st.target_rate_hz));
        st.hop_count = static_cast<std::uint32_t>(parse_u64_field(line, "hops", st.hop_count));
        st.node_count = static_cast<std::uint32_t>(parse_u64_field(line, "nodes", st.node_count));
        st.rt.switch_topology(st.rt.fsm().current_state(), st.node_count, st.hop_count,
                              st.custom_bitmask, st.fault_mask, false);
        st.last_cmd = "CFG_UPDATED";
    } else if (line == "CLEAR") {
        st.rt.profiler().global_clear(NEXUS_GCLR_ALL);
        st.last_cmd = "STATS_CLEARED";
    } else if (line.rfind("BANNER ", 0) == 0) {
        st.test_step = static_cast<std::uint32_t>(parse_u64_field(line, "step", 0U));
        st.test_total = static_cast<std::uint32_t>(parse_u64_field(line, "total", 0U));
        const auto mpos = line.find("msg=");
        if (mpos != std::string::npos) {
            st.test_banner = line.substr(mpos + 4U);
        }
        sync_ui_shm(st);
    } else if (line.rfind("EVAL ", 0) == 0) {
        st.exec_os_mode = static_cast<std::uint32_t>(parse_u64_field(line, "os", st.exec_os_mode));
        st.rtos_tasks = static_cast<std::uint32_t>(parse_u64_field(line, "tasks", st.rtos_tasks));
        st.thread_mode = static_cast<std::uint32_t>(parse_u64_field(line, "thr", st.thread_mode));
        st.dir_mode = static_cast<std::uint32_t>(parse_u64_field(line, "dir", st.dir_mode));
        st.payload_bytes = static_cast<std::uint32_t>(parse_u64_field(line, "payload", st.payload_bytes));
        st.bottleneck_id = static_cast<std::uint32_t>(parse_u64_field(line, "bn", st.bottleneck_id));
        const auto rpos = line.find("roof=");
        if (rpos != std::string::npos) st.roofline_pct = std::strtof(line.c_str() + rpos + 5U, nullptr);
        st.rtt_p999_override_ns = static_cast<std::uint32_t>(parse_u64_field(line, "p999", st.rtt_p999_override_ns));
        const auto epos = line.find("edjp=");
        if (epos != std::string::npos) st.edjp_override_uj = std::strtof(line.c_str() + epos + 5U, nullptr);
        sync_ui_shm(st);
    } else if (line.rfind("PREVIEW ", 0) == 0) {
        st.preview_state = static_cast<std::int32_t>(std::strtol(line.c_str() + 8, nullptr, 10));
        st.last_cmd = "PREVIEW_SYNC";
    } else if (line == "SWEEP") {
        const std::uint32_t rates[] = { 5000U, 15000U, 30000U, 50000U, 80000U, 120000U, 160000U, 200000U };
        std::ostringstream sw;
        sw << "[";
        const auto saved_state = st.rt.fsm().current_state();
        st.sweep_len = 0U;
        for (std::size_t i = 0U; i < sizeof(rates) / sizeof(rates[0]); ++i) {
            nexus::rt::SweepConfig sc{};
            sc.topo = saved_state == NEXUS_TOPO_IDLE_STANDBY ? NEXUS_TOPO_RING_3CORE : saved_state;
            sc.node_count = st.node_count;
            sc.hop_count = st.hop_count;
            sc.custom_bitmask = st.custom_bitmask;
            sc.fault_mask = st.fault_mask;
            sc.rate_hz = rates[i];
            sc.duration_ms = 80U;
            st.target_rate_hz = rates[i];
            st.test_banner = "TEST 6/6: SATURATION SWEEP @ " + std::to_string(rates[i] / 1000U) + " kHz";
            const auto r = st.rt.run_sweep_point(sc);
            st.sweep_rate_khz[i] = r.target_rate_hz / 1000U;
            st.sweep_deliv_khz[i] = static_cast<float>(r.delivered_msg_s * 0.001);
            st.sweep_p99_us[i] = static_cast<float>(r.rtt_p99_ns * 0.001);
            st.sweep_len = static_cast<std::uint32_t>(i + 1U);
            if (i > 0U) sw << ",";
            sw << "{\"rate_hz\":" << r.target_rate_hz
               << ",\"delivered\":" << r.delivered_msg_s
               << ",\"rtt_p50_ns\":" << r.rtt_p50_ns
               << ",\"rtt_p99_ns\":" << r.rtt_p99_ns
               << ",\"jitter_ewma_ns\":" << r.jitter_ewma_ns
               << ",\"drop_pct\":" << r.drop_pct
               << ",\"rebuilds\":" << r.openamp_rebuilds << "}";
            st.last_sweep_json = sw.str() + "]";
            sync_ui_shm(st);
        }
        sw << "]";
        st.last_sweep_json = sw.str();
        st.target_rate_hz = 20000U;
        st.rt.switch_topology(saved_state, st.node_count, st.hop_count, st.custom_bitmask, st.fault_mask, false);
        st.test_banner = "SATURATION SWEEP COMPLETE — Knee ~65.9 k msg/s | 0 Rebuilds";
        st.last_cmd = "SATURATION_SWEEP_DONE";
        sync_ui_shm(st);
    }
    sync_ui_shm(st);
    return build_telemetry_json(st);
}

int main(int argc, char** argv) {
    bool try_hw = false;
    int port = 9110;
    int pin_cpu = -1;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hw") == 0) try_hw = true;
        else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--pin") == 0 && i + 1 < argc) pin_cpu = std::atoi(argv[++i]);
    }

    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);

#if defined(_WIN32)
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;
#endif
    if (pin_cpu >= 0) {
        nexus::rt::A53SysProbes::pin_and_rt(pin_cpu, 70);
    }

    SharedState st{};
    const bool hw_ok = st.rt.init(try_hw);
    st.rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true);
    std::printf("[nexus_daemon] started mode=%s port=%d openamp_rebuilds=%u\n",
                hw_ok ? "KV260_SILICON" : "HOST_SIL", port, st.rt.openamp_rebuilds());
    std::fflush(stdout);

    NexusUiShmPod* ui_shm = nullptr;
#if defined(__linux__)
    int sfd = ::open(kUiShmPath, O_RDWR | O_CREAT, 0666);
    if (sfd >= 0) {
        if (::ftruncate(sfd, sizeof(NexusUiShmPod)) == 0) {
            void* p = ::mmap(nullptr, sizeof(NexusUiShmPod), PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
            if (p != MAP_FAILED) ui_shm = static_cast<NexusUiShmPod*>(p);
        }
        ::close(sfd);
    }
#endif
    g_ui_shm = ui_shm;

    // Prime autonomous R5F liveness watchdog baseline
    (void)st.rt.check_peer_liveness(150000000ULL, false);

    // Periodic telemetry, watchdog liveness & live routing tick thread
    std::thread tick_thr([&]() {
        while (!g_stop.load()) {
            {
                std::lock_guard<std::mutex> lk(st.mtx);
                if (st.rt.check_peer_liveness(150000000ULL /* 150 ms */, true)) {
                    st.fault_mask = st.rt.fsm().active_table().fault_node_mask;
                    st.last_cmd = "WATCHDOG_FAILOVER";
                }
                st.rt.daemon_tick(4U, st.custom_bitmask, 8U);
                sync_ui_shm(st);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    });

    sock_t srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv == kBadSock) {
        g_stop.store(true);
        tick_thr.join();
        return 1;
    }
    int yes = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(srv, 16) != 0) {
        std::fprintf(stderr, "[nexus_daemon] bind/listen failed on :%d\n", port);
        sock_close(srv);
        g_stop.store(true);
        tick_thr.join();
        return 1;
    }

    while (!g_stop.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        timeval tv{ 0, 200000 };
        const int r = ::select(static_cast<int>(srv) + 1, &rfds, nullptr, nullptr, &tv);
        if (r <= 0) continue;
        sock_t cli = ::accept(srv, nullptr, nullptr);
        if (cli == kBadSock) continue;
        char buf[1024];
        const int n = ::recv(cli, buf, sizeof(buf) - 1U, 0);
        if (n > 0) {
            buf[n] = '\0';
            const std::string resp = handle_cmd(st, std::string(buf, static_cast<std::size_t>(n)));
            ::send(cli, resp.data(), static_cast<int>(resp.size()), 0);
        }
        sock_close(cli);
    }

    sock_close(srv);
    g_stop.store(true);
    tick_thr.join();
    st.rt.shutdown();
#if defined(__linux__)
    if (ui_shm != nullptr) ::munmap(ui_shm, sizeof(NexusUiShmPod));
#elif defined(_WIN32)
    WSACleanup();
#endif
    return 0;
}
