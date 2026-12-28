// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "hw_profiler_mmio.hpp"

#include <chrono>
#include <cstring>

#include "nexus_dev_mmio.h"

#if defined(__linux__)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace nexus::hw {

HwProfiler::~HwProfiler() noexcept {
    close();
}

bool HwProfiler::open(bool try_silicon_mmio) noexcept {
    close();
    if (try_silicon_mmio) {
#if defined(__linux__)
        const int fd = ::open("/dev/mem", O_RDWR | O_SYNC);
        if (fd >= 0) {
            void* p = ::mmap(nullptr, NEXUS_FPD_PROF_SIZE, PROT_READ | PROT_WRITE,
                             MAP_SHARED, fd, static_cast<off_t>(NEXUS_FPD_PROF_BASE));
            if (p != MAP_FAILED) {
                auto* regs = static_cast<volatile std::uint32_t*>(p);
                if (nexus_mmio_r32(regs, NEXUS_REG_MAGIC) == NEXUS_PROF_MAGIC_VALUE) {
                    mmio_ = regs;
                    mem_fd_ = fd;
                    return true;
                }
                ::munmap(p, NEXUS_FPD_PROF_SIZE);
            }
            ::close(fd);
        }
#endif
    }
    const std::uint64_t now = read_time_5ns();
    for (auto& q : sil_queues_) q.last_tick = now;
    for (auto& c : sil_cpus_) c.last_tick = now;
    return true;
}

void HwProfiler::close() noexcept {
#if defined(__linux__)
    if (mmio_ != nullptr) {
        ::munmap(const_cast<std::uint32_t*>(mmio_), NEXUS_FPD_PROF_SIZE);
        mmio_ = nullptr;
    }
    if (mem_fd_ >= 0) {
        ::close(mem_fd_);
        mem_fd_ = -1;
    }
#else
    mmio_ = nullptr;
    mem_fd_ = -1;
#endif
}

std::uint64_t HwProfiler::read_time_5ns() const noexcept {
    if (mmio_ != nullptr) {
        const std::uint32_t lo = nexus_mmio_r32(mmio_, NEXUS_REG_TIME_LO);
        const std::uint32_t hi = nexus_mmio_r32(mmio_, NEXUS_REG_TIME_HI);
        return (static_cast<std::uint64_t>(hi) << 32) | static_cast<std::uint64_t>(lo);
    }
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const std::uint64_t ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    const std::uint64_t hw_eq = ns / 5ULL;
    const std::uint64_t man = sil_ticks_.load(std::memory_order_relaxed);
    return (man > hw_eq) ? man : hw_eq;
}

void HwProfiler::global_clear(std::uint32_t mask) noexcept {
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_REG_GLOBAL_CLEAR, mask);
        return;
    }
    const std::uint64_t now = read_time_5ns();
    if ((mask & NEXUS_GCLR_LAT_HIST) != 0U) {
        for (auto& p : sil_probes_) {
            p.samples = 0U;
            p.last_cyc = 0U;
            p.prev_cyc = 0U;
            p.min_cyc = 0xFFFFFFFFU;
            p.max_cyc = 0U;
            p.sum_cyc = 0U;
            p.jitter_last = 0U;
            p.jitter_max = 0U;
            p.jitter_ewma_q4 = 0U;
            p.miss_count = 0U;
            p.bins.fill(0U);
        }
    }
    if ((mask & NEXUS_GCLR_QUEUES) != 0U) {
        for (auto& q : sil_queues_) {
            q.max_hwm = q.cur_depth;
            q.drop_count = 0U;
            q.occ_integral = 0U;
            q.last_tick = now;
        }
    }
    if ((mask & NEXUS_GCLR_CPU_DUTY) != 0U) {
        for (auto& c : sil_cpus_) {
            c.busy_cyc = 0U;
            c.win_cyc = 0U;
            c.last_tick = now;
        }
    }
    if ((mask & NEXUS_GCLR_CTX_SW) != 0U) {
        for (auto& c : sil_cpus_) {
            c.ctx_sw_count = 0U;
            c.ctx_sw_last = 0U;
            c.ctx_sw_max = 0U;
            c.ctx_sw_sum = 0U;
        }
    }
}

void HwProfiler::set_topo_hw_state(std::uint8_t state, std::uint16_t epoch, std::uint8_t active_nodes) noexcept {
    const std::uint32_t packed = static_cast<std::uint32_t>(state) |
                                 (static_cast<std::uint32_t>(epoch) << 8) |
                                 (static_cast<std::uint32_t>(active_nodes) << 24);
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_REG_TOPO_HW_STATE, packed);
    } else {
        sil_topo_hw_state_ = packed;
    }
}

void HwProfiler::configure_probe(std::uint32_t p, std::uint32_t bin_shift, std::uint32_t deadline_cyc) noexcept {
    if (p >= NEXUS_PROBE_COUNT) return;
    const std::uint32_t cfg = (bin_shift & 0x0FU) | (((deadline_cyc >> 4) & 0x00FFFFFFU) << 8);
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_PROBE_CFG(p), cfg);
    } else {
        sil_probes_[p].bin_shift = bin_shift & 0x0FU;
        sil_probes_[p].deadline_cyc = (deadline_cyc >> 4) << 4;
    }
}

void HwProfiler::push_probe_cycles(std::uint32_t p, std::uint32_t delta_cyc) noexcept {
    if (p >= NEXUS_PROBE_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_PROBE_PUSH_CYCLES(p), delta_cyc);
        return;
    }
    auto& sp = sil_probes_[p];
    if (sp.samples > 0U) {
        const std::uint32_t j = (delta_cyc >= sp.prev_cyc) ? (delta_cyc - sp.prev_cyc) : (sp.prev_cyc - delta_cyc);
        sp.jitter_last = j;
        if (j > sp.jitter_max) sp.jitter_max = j;
        // RFC-3550 EWMA in Q4: J_q4 += |D|*16/16 - J_q4/16 == J_q4 + j - (J_q4 >> 4)
        const std::uint32_t d_q4 = j << 4;
        if (d_q4 >= sp.jitter_ewma_q4) {
            sp.jitter_ewma_q4 += (d_q4 - sp.jitter_ewma_q4) >> 4;
        } else {
            sp.jitter_ewma_q4 -= (sp.jitter_ewma_q4 - d_q4) >> 4;
        }
    }
    sp.prev_cyc = delta_cyc;
    sp.last_cyc = delta_cyc;
    if (delta_cyc < sp.min_cyc) sp.min_cyc = delta_cyc;
    if (delta_cyc > sp.max_cyc) sp.max_cyc = delta_cyc;
    sp.sum_cyc += delta_cyc;
    ++sp.samples;
    if (sp.deadline_cyc > 0U && delta_cyc > sp.deadline_cyc) {
        ++sp.miss_count;
    }
    std::uint32_t b = delta_cyc >> sp.bin_shift;
    if (b >= NEXUS_HIST_BINS) b = NEXUS_HIST_BINS - 1U;
    ++sp.bins[b];
}

void HwProfiler::update_queue_depth(std::uint32_t q, std::uint32_t cur_depth, std::uint32_t capacity) noexcept {
    if (q >= NEXUS_Q_TRACKER_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_Q_DEPTH_WRITE(q), (cur_depth & 0xFFFFU) | ((capacity & 0xFFFFU) << 16));
        return;
    }
    auto& sq = sil_queues_[q];
    const std::uint64_t now = read_time_5ns();
    if (now > sq.last_tick) {
        sq.occ_integral += (now - sq.last_tick) * static_cast<std::uint64_t>(sq.cur_depth);
        sq.last_tick = now;
    }
    sq.cur_depth = cur_depth & 0xFFFFU;
    sq.capacity = capacity & 0xFFFFU;
    if (sq.cur_depth > sq.max_hwm) sq.max_hwm = sq.cur_depth;
}

void HwProfiler::add_queue_drops(std::uint32_t q, std::uint32_t delta_drops) noexcept {
    if (q >= NEXUS_Q_TRACKER_COUNT || delta_drops == 0U) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_Q_DROP_PULSE(q), delta_drops);
    } else {
        sil_queues_[q].drop_count += delta_drops;
    }
}

void HwProfiler::set_cpu_active(std::uint32_t c, bool active) noexcept {
    if (c >= NEXUS_CPU_PROF_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_CPU_ACTIVE(c), active ? 1U : 0U);
        return;
    }
    auto& sc = sil_cpus_[c];
    const std::uint64_t now = read_time_5ns();
    if (now > sc.last_tick) {
        const std::uint64_t dt = now - sc.last_tick;
        sc.win_cyc += dt;
        if (sc.active != 0U) sc.busy_cyc += dt;
        sc.last_tick = now;
    }
    sc.active = active ? 1U : 0U;
}

void HwProfiler::record_ctx_switch_cycles(std::uint32_t c, std::uint32_t dur_cyc) noexcept {
    if (c >= NEXUS_CPU_PROF_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_CPU_CTX_SW_CYCLES(c), dur_cyc);
        return;
    }
    auto& sc = sil_cpus_[c];
    ++sc.ctx_sw_count;
    sc.ctx_sw_last = dur_cyc;
    if (dur_cyc > sc.ctx_sw_max) sc.ctx_sw_max = dur_cyc;
    sc.ctx_sw_sum += dur_cyc;
}

void HwProfiler::fire_doorbell(std::uint32_t ch, std::uint32_t r5_src_mask) noexcept {
    if (ch >= NEXUS_IRQ_CH_COUNT) return;
    if (mmio_ != nullptr) {
        if (ch == NEXUS_IRQ_CH_TO_R5F0_DB && r5_src_mask != 0U) {
            nexus_mmio_w32(mmio_, NEXUS_REG_DOORBELL_SRC_R5F0, r5_src_mask);
        } else if (ch == NEXUS_IRQ_CH_TO_R5F1_DB && r5_src_mask != 0U) {
            nexus_mmio_w32(mmio_, NEXUS_REG_DOORBELL_SRC_R5F1, r5_src_mask);
        }
        nexus_mmio_w32(mmio_, NEXUS_IRQ_CTRL(ch), NEXUS_IRQ_CTRL_SW_FIRE);
        return;
    }
    auto& si = sil_irqs_[ch];
    if (si.pending == 0U) {
        si.pending = 1U;
        si.rise_tick = read_time_5ns();
        ++si.count;
    } else {
        ++si.misses;
    }
}

void HwProfiler::ack_irq(std::uint32_t ch) noexcept {
    if (ch >= NEXUS_IRQ_CH_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_IRQ_ACK(ch), 1U);
        return;
    }
    auto& si = sil_irqs_[ch];
    if (si.pending != 0U) {
        const std::uint64_t now = read_time_5ns();
        const std::uint32_t lat = (now >= si.rise_tick) ? static_cast<std::uint32_t>(now - si.rise_tick) : 0U;
        si.last_lat = lat;
        if (lat > si.max_lat) si.max_lat = lat;
        si.pending = 0U;
    }
}

void HwProfiler::configure_periodic_irq(std::uint32_t ch, std::uint32_t period_cyc, bool enable) noexcept {
    if (ch >= NEXUS_IRQ_CH_COUNT) return;
    if (mmio_ != nullptr) {
        nexus_mmio_w32(mmio_, NEXUS_IRQ_PERIOD(ch), period_cyc);
        nexus_mmio_w32(mmio_, NEXUS_IRQ_CTRL(ch), enable ? NEXUS_IRQ_CTRL_ENABLE : 0U);
    } else {
        sil_irqs_[ch].period = (period_cyc > 0U) ? period_cyc : 1U;
        sil_irqs_[ch].ctrl = enable ? NEXUS_IRQ_CTRL_ENABLE : 0U;
    }
}

void HwProfiler::advance_sil_ticks(std::uint64_t dt_ticks_5ns) noexcept {
    if (mmio_ != nullptr) return;
    const std::uint64_t prev = read_time_5ns();
    sil_ticks_.store(prev + dt_ticks_5ns, std::memory_order_relaxed);
    for (auto& q : sil_queues_) {
        q.occ_integral += dt_ticks_5ns * static_cast<std::uint64_t>(q.cur_depth);
        q.last_tick = prev + dt_ticks_5ns;
    }
    for (auto& c : sil_cpus_) {
        c.win_cyc += dt_ticks_5ns;
        if (c.active != 0U) c.busy_cyc += dt_ticks_5ns;
        c.last_tick = prev + dt_ticks_5ns;
    }
}

FullProfilerSnapshot HwProfiler::snapshot() const noexcept {
    FullProfilerSnapshot out{};
    out.is_silicon_hw = (mmio_ != nullptr);
    out.time_ticks_5ns = read_time_5ns();

    if (mmio_ != nullptr) {
        out.topo_hw_state = nexus_mmio_r32(mmio_, NEXUS_REG_TOPO_HW_STATE);
        for (std::uint32_t p = 0U; p < NEXUS_PROBE_COUNT; ++p) {
            auto& dst = out.probes[p];
            dst.samples = nexus_mmio_r32(mmio_, NEXUS_PROBE_SAMPLES(p));
            dst.last_cyc = nexus_mmio_r32(mmio_, NEXUS_PROBE_LAST_CYC(p));
            dst.min_cyc = nexus_mmio_r32(mmio_, NEXUS_PROBE_MIN_CYC(p));
            dst.max_cyc = nexus_mmio_r32(mmio_, NEXUS_PROBE_MAX_CYC(p));
            const std::uint32_t slo = nexus_mmio_r32(mmio_, NEXUS_PROBE_SUM_LO(p));
            const std::uint32_t shi = nexus_mmio_r32(mmio_, NEXUS_PROBE_SUM_HI(p));
            dst.sum_cyc = (static_cast<std::uint64_t>(shi) << 32) | slo;
            dst.jitter_last_cyc = nexus_mmio_r32(mmio_, NEXUS_PROBE_JITTER_LAST(p));
            dst.jitter_max_cyc = nexus_mmio_r32(mmio_, NEXUS_PROBE_JITTER_MAX(p));
            dst.jitter_ewma_q4 = nexus_mmio_r32(mmio_, NEXUS_PROBE_JITTER_EWMA_Q4(p));
            dst.miss_count = nexus_mmio_r32(mmio_, NEXUS_PROBE_MISS_COUNT(p));
            dst.bin_shift = nexus_mmio_r32(mmio_, NEXUS_PROBE_CFG(p)) & 0x0FU;
            for (std::uint32_t b = 0U; b < NEXUS_HIST_BINS; ++b) {
                dst.bins[b] = nexus_mmio_r32(mmio_, NEXUS_HIST_BASE(p) + b * 4U);
            }
        }
        for (std::uint32_t q = 0U; q < NEXUS_Q_TRACKER_COUNT; ++q) {
            auto& dst = out.queues[q];
            dst.cur_depth = nexus_mmio_r32(mmio_, NEXUS_Q_CUR_DEPTH(q));
            dst.max_hwm = nexus_mmio_r32(mmio_, NEXUS_Q_MAX_HWM(q));
            dst.drop_count = nexus_mmio_r32(mmio_, NEXUS_Q_DROP_COUNT(q));
            dst.capacity = nexus_mmio_r32(mmio_, NEXUS_Q_CAPACITY(q));
            const std::uint32_t olo = nexus_mmio_r32(mmio_, NEXUS_Q_OCC_INT_LO(q));
            const std::uint32_t ohi = nexus_mmio_r32(mmio_, NEXUS_Q_OCC_INT_HI(q));
            dst.occ_integral = (static_cast<std::uint64_t>(ohi) << 32) | olo;
        }
        for (std::uint32_t c = 0U; c < NEXUS_CPU_PROF_COUNT; ++c) {
            auto& dst = out.cpus[c];
            dst.active = nexus_mmio_r32(mmio_, NEXUS_CPU_ACTIVE(c));
            const std::uint32_t blo = nexus_mmio_r32(mmio_, NEXUS_CPU_BUSY_LO(c));
            const std::uint32_t bhi = nexus_mmio_r32(mmio_, NEXUS_CPU_BUSY_HI(c));
            const std::uint32_t wlo = nexus_mmio_r32(mmio_, NEXUS_CPU_WIN_LO(c));
            const std::uint32_t whi = nexus_mmio_r32(mmio_, NEXUS_CPU_WIN_HI(c));
            dst.busy_cyc = (static_cast<std::uint64_t>(bhi) << 32) | blo;
            dst.win_cyc = (static_cast<std::uint64_t>(whi) << 32) | wlo;
            dst.ctx_sw_count = nexus_mmio_r32(mmio_, NEXUS_CPU_CTX_SW_COUNT(c));
            dst.ctx_sw_last_cyc = nexus_mmio_r32(mmio_, NEXUS_CPU_CTX_SW_LAST(c));
            dst.ctx_sw_max_cyc = nexus_mmio_r32(mmio_, NEXUS_CPU_CTX_SW_MAX(c));
            dst.ctx_sw_sum_cyc = nexus_mmio_r32(mmio_, NEXUS_CPU_CTX_SW_SUM_LO(c));
        }
        for (std::uint32_t ch = 0U; ch < NEXUS_IRQ_CH_COUNT; ++ch) {
            auto& dst = out.irqs[ch];
            dst.count = nexus_mmio_r32(mmio_, NEXUS_IRQ_COUNT(ch));
            dst.misses = nexus_mmio_r32(mmio_, NEXUS_IRQ_MISS_COUNT(ch));
            dst.last_lat_cyc = nexus_mmio_r32(mmio_, NEXUS_IRQ_LAST_LAT(ch));
            dst.max_lat_cyc = nexus_mmio_r32(mmio_, NEXUS_IRQ_MAX_LAT(ch));
            dst.pending = nexus_mmio_r32(mmio_, NEXUS_IRQ_STATUS(ch)) & 1U;
        }
        return out;
    }

    out.topo_hw_state = sil_topo_hw_state_;
    for (std::uint32_t p = 0U; p < NEXUS_PROBE_COUNT; ++p) {
        const auto& sp = sil_probes_[p];
        auto& dst = out.probes[p];
        dst.samples = sp.samples;
        dst.last_cyc = sp.last_cyc;
        dst.min_cyc = (sp.samples > 0U) ? sp.min_cyc : 0U;
        dst.max_cyc = sp.max_cyc;
        dst.sum_cyc = sp.sum_cyc;
        dst.jitter_last_cyc = sp.jitter_last;
        dst.jitter_max_cyc = sp.jitter_max;
        dst.jitter_ewma_q4 = sp.jitter_ewma_q4;
        dst.miss_count = sp.miss_count;
        dst.bin_shift = sp.bin_shift;
        dst.bins = sp.bins;
    }
    for (std::uint32_t q = 0U; q < NEXUS_Q_TRACKER_COUNT; ++q) {
        const auto& sq = sil_queues_[q];
        auto& dst = out.queues[q];
        dst.cur_depth = sq.cur_depth;
        dst.max_hwm = sq.max_hwm;
        dst.capacity = sq.capacity;
        dst.drop_count = sq.drop_count;
        dst.occ_integral = sq.occ_integral;
    }
    for (std::uint32_t c = 0U; c < NEXUS_CPU_PROF_COUNT; ++c) {
        const auto& sc = sil_cpus_[c];
        auto& dst = out.cpus[c];
        dst.active = sc.active;
        dst.busy_cyc = sc.busy_cyc;
        dst.win_cyc = sc.win_cyc;
        dst.ctx_sw_count = sc.ctx_sw_count;
        dst.ctx_sw_last_cyc = sc.ctx_sw_last;
        dst.ctx_sw_max_cyc = sc.ctx_sw_max;
        dst.ctx_sw_sum_cyc = sc.ctx_sw_sum;
    }
    for (std::uint32_t ch = 0U; ch < NEXUS_IRQ_CH_COUNT; ++ch) {
        const auto& si = sil_irqs_[ch];
        auto& dst = out.irqs[ch];
        dst.count = si.count;
        dst.misses = si.misses;
        dst.last_lat_cyc = si.last_lat;
        dst.max_lat_cyc = si.max_lat;
        dst.pending = si.pending;
    }
    return out;
}

} // namespace nexus::hw
