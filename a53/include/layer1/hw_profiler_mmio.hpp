// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 1: AXI-Lite 200 MHz FPGA Hardware Profiler Driver + Cycle-Accurate SIL Twin
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "nexus_hw_regs.h"

namespace nexus::hw {

struct ProbeSnapshot {
    std::uint32_t samples = 0U;
    std::uint32_t last_cyc = 0U;
    std::uint32_t min_cyc = 0U;
    std::uint32_t max_cyc = 0U;
    std::uint64_t sum_cyc = 0U;
    std::uint32_t jitter_last_cyc = 0U;
    std::uint32_t jitter_max_cyc = 0U;
    std::uint32_t jitter_ewma_q4 = 0U;
    std::uint32_t miss_count = 0U;
    std::uint32_t bin_shift = 2U;
    std::array<std::uint32_t, NEXUS_HIST_BINS> bins{};

    double avg_ns() const noexcept {
        return (samples > 0U) ? (static_cast<double>(sum_cyc) * NEXUS_PL_TICK_NS / static_cast<double>(samples)) : 0.0;
    }
    double percentile_ns(double frac) const noexcept {
        if (samples == 0U) return 0.0;
        const std::uint64_t tgt = static_cast<std::uint64_t>(static_cast<double>(samples) * frac);
        std::uint64_t acc = 0U;
        for (std::size_t i = 0U; i < NEXUS_HIST_BINS; ++i) {
            acc += bins[i];
            if (acc >= tgt) {
                return static_cast<double>((i + 1U) << bin_shift) * NEXUS_PL_TICK_NS;
            }
        }
        return static_cast<double>(NEXUS_HIST_BINS << bin_shift) * NEXUS_PL_TICK_NS;
    }
};

struct QueueTrackerSnapshot {
    std::uint32_t cur_depth = 0U;
    std::uint32_t max_hwm = 0U;
    std::uint32_t capacity = 32U;
    std::uint32_t drop_count = 0U;
    std::uint64_t occ_integral = 0U;
};

struct CpuProfSnapshot {
    std::uint32_t active = 0U;
    std::uint64_t busy_cyc = 0U;
    std::uint64_t win_cyc = 0U;
    std::uint32_t ctx_sw_count = 0U;
    std::uint32_t ctx_sw_last_cyc = 0U;
    std::uint32_t ctx_sw_max_cyc = 0U;
    std::uint32_t ctx_sw_sum_cyc = 0U;

    double busy_pct() const noexcept {
        return (win_cyc > 0U) ? (100.0 * static_cast<double>(busy_cyc) / static_cast<double>(win_cyc)) : 0.0;
    }
    double ctx_sw_avg_ns() const noexcept {
        return (ctx_sw_count > 0U) ? (static_cast<double>(ctx_sw_sum_cyc) * NEXUS_PL_TICK_NS / static_cast<double>(ctx_sw_count)) : 0.0;
    }
};

struct IrqChanSnapshot {
    std::uint32_t count = 0U;
    std::uint32_t misses = 0U;
    std::uint32_t last_lat_cyc = 0U;
    std::uint32_t max_lat_cyc = 0U;
    std::uint32_t pending = 0U;
};

struct FullProfilerSnapshot {
    bool is_silicon_hw = false;
    std::uint64_t time_ticks_5ns = 0U;
    std::uint32_t topo_hw_state = 0U;
    std::array<ProbeSnapshot, NEXUS_PROBE_COUNT> probes{};
    std::array<QueueTrackerSnapshot, NEXUS_Q_TRACKER_COUNT> queues{};
    std::array<CpuProfSnapshot, NEXUS_CPU_PROF_COUNT> cpus{};
    std::array<IrqChanSnapshot, NEXUS_IRQ_CH_COUNT> irqs{};
};

class HwProfiler {
public:
    HwProfiler() noexcept = default;
    ~HwProfiler() noexcept;

    HwProfiler(const HwProfiler&) = delete;
    HwProfiler& operator=(const HwProfiler&) = delete;

    // Attempts to map real KV260 AXI-Lite profiler @ 0xA001_0000; falls back to SIL twin if requested/absent.
    bool open(bool try_silicon_mmio) noexcept;
    void close() noexcept;

    bool is_silicon() const noexcept { return mmio_ != nullptr; }
    std::uint64_t read_time_5ns() const noexcept;
    void global_clear(std::uint32_t mask = NEXUS_GCLR_ALL) noexcept;
    void set_topo_hw_state(std::uint8_t state, std::uint16_t epoch, std::uint8_t active_nodes) noexcept;

    // Probe RTT / IPDV / EWMA / Histogram
    void configure_probe(std::uint32_t p, std::uint32_t bin_shift, std::uint32_t deadline_cyc) noexcept;
    void push_probe_cycles(std::uint32_t p, std::uint32_t delta_cyc) noexcept;

    // Queue Fill-Level Tracker
    void update_queue_depth(std::uint32_t q, std::uint32_t cur_depth, std::uint32_t capacity) noexcept;
    void add_queue_drops(std::uint32_t q, std::uint32_t delta_drops) noexcept;

    // CPU Duty-Cycle & Context Switch Tracker
    void set_cpu_active(std::uint32_t c, bool active) noexcept;
    void record_ctx_switch_cycles(std::uint32_t c, std::uint32_t dur_cyc) noexcept;

    // Doorbell / Timer IRQ Channels
    void fire_doorbell(std::uint32_t ch, std::uint32_t r5_src_mask = 0U) noexcept;
    void ack_irq(std::uint32_t ch) noexcept;
    void configure_periodic_irq(std::uint32_t ch, std::uint32_t period_cyc, bool enable) noexcept;
    void advance_sil_ticks(std::uint64_t dt_ticks_5ns) noexcept;

    FullProfilerSnapshot snapshot() const noexcept;

private:
    volatile std::uint32_t* mmio_ = nullptr;
    int mem_fd_ = -1;

    // Cycle-accurate Host SIL twin state mirroring nexus_axilite_profiler.v
    struct SilProbe {
        std::uint32_t bin_shift = 2U;
        std::uint32_t deadline_cyc = 0U;
        std::uint32_t samples = 0U;
        std::uint32_t last_cyc = 0U;
        std::uint32_t prev_cyc = 0U;
        std::uint32_t min_cyc = 0xFFFFFFFFU;
        std::uint32_t max_cyc = 0U;
        std::uint64_t sum_cyc = 0U;
        std::uint32_t jitter_last = 0U;
        std::uint32_t jitter_max = 0U;
        std::uint32_t jitter_ewma_q4 = 0U;
        std::uint32_t miss_count = 0U;
        std::array<std::uint32_t, NEXUS_HIST_BINS> bins{};
    };
    struct SilQueue {
        std::uint32_t cur_depth = 0U;
        std::uint32_t max_hwm = 0U;
        std::uint32_t capacity = 32U;
        std::uint32_t drop_count = 0U;
        std::uint64_t occ_integral = 0U;
        std::uint64_t last_tick = 0U;
    };
    struct SilCpu {
        std::uint32_t active = 0U;
        std::uint64_t busy_cyc = 0U;
        std::uint64_t win_cyc = 0U;
        std::uint64_t last_tick = 0U;
        std::uint32_t ctx_sw_count = 0U;
        std::uint32_t ctx_sw_last = 0U;
        std::uint32_t ctx_sw_max = 0U;
        std::uint32_t ctx_sw_sum = 0U;
    };
    struct SilIrq {
        std::uint32_t ctrl = 0U;
        std::uint32_t period = 10000U;
        std::uint32_t pending = 0U;
        std::uint64_t rise_tick = 0U;
        std::uint32_t last_lat = 0U;
        std::uint32_t max_lat = 0U;
        std::uint32_t count = 0U;
        std::uint32_t misses = 0U;
    };

    mutable std::atomic<std::uint64_t> sil_ticks_{0U};
    std::uint32_t sil_topo_hw_state_ = 0U;
    std::array<SilProbe, NEXUS_PROBE_COUNT> sil_probes_{};
    std::array<SilQueue, NEXUS_Q_TRACKER_COUNT> sil_queues_{};
    std::array<SilCpu, NEXUS_CPU_PROF_COUNT> sil_cpus_{};
    std::array<SilIrq, NEXUS_IRQ_CH_COUNT> sil_irqs_{};
};

} // namespace nexus::hw
