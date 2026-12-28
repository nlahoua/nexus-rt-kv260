// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 3: Heterogeneous Runtime & Empirical Saturation Sweep Engine
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "a53_sys_probes.hpp"
#include "hw_profiler_mmio.hpp"
#include "nexus_r5_router.hpp"
#include "node_controller.hpp"
#include "openamp_bus.hpp"
#include "openamp_gateway.hpp"
#include "topology_fsm.hpp"

namespace nexus::rt {

struct SweepConfig {
    NexusTopoState topo = NEXUS_TOPO_RING_3CORE;
    std::uint32_t node_count = 16U;
    std::uint32_t hop_count = 3U;
    std::uint64_t custom_bitmask = 0ULL;
    std::uint64_t fault_mask = 0ULL;
    std::uint32_t rate_hz = 20000U;
    std::uint32_t duration_ms = 200U;
    std::uint32_t compute_iters = 0U;
    bool irq_mode = false;
    bool r5_freertos_model = false;
    bool poisson_arrivals = false;
    std::uint32_t rng_seed = 42U;
};

struct SweepPointResult {
    std::string topo_name{};
    std::string os_mode{};
    std::string transport_mode{};
    std::uint32_t node_count = 0U;
    std::uint32_t hop_count = 0U;
    std::uint32_t target_rate_hz = 0U;
    double delivered_msg_s = 0.0;
    std::uint64_t sent_packets = 0U;
    std::uint64_t completed_packets = 0U;
    std::uint64_t dropped_packets = 0U;
    double drop_pct = 0.0;
    double rtt_min_ns = 0.0;
    double rtt_avg_ns = 0.0;
    double rtt_p50_ns = 0.0;
    double rtt_p99_ns = 0.0;
    double rtt_exact_p50_ns = 0.0;
    double rtt_exact_p99_ns = 0.0;
    double rtt_max_ns = 0.0;
    std::uint32_t deadline_misses = 0U;
    std::uint32_t r5f0_queue_drops = 0U;
    std::uint32_t r5f1_queue_drops = 0U;
    std::uint64_t stale_epoch_drops = 0U;
    std::uint32_t crc_errors = 0U;
    bool switch_ok = true;
    double jitter_last_ns = 0.0;
    double jitter_ewma_ns = 0.0;
    double jitter_max_ns = 0.0;
    double cpu_a53_pct = 0.0;
    double cpu_r5f0_pct = 0.0;
    double cpu_r5f1_pct = 0.0;
    std::uint32_t ctx_sw_r5f0 = 0U;
    std::uint32_t ctx_sw_r5f1 = 0U;
    std::uint64_t ctx_sw_a53 = 0U;
    double ctx_sw_max_ns = 0.0;
    std::array<double, NEXUS_Q_TRACKER_COUNT> q_hwm_pct{};
    std::uint32_t openamp_rebuilds = 0U;
    std::uint64_t last_visited_mask = 0U;
    std::array<std::uint8_t, NEXUS_MAX_HOP_TRACE> last_hop_trace{};
};

class NexusRuntime {
public:
    NexusRuntime() = default;

    // Initializes HW profiler + 3 persistent OpenAMP links + 32 A53 nodes (+ Dual-R5F SIL twins if not on silicon)
    bool init(bool try_silicon_hw) noexcept;
    void shutdown() noexcept;

    bool is_silicon_hw() const noexcept { return is_silicon_; }

    // Switch dynamic topology state & routing tables via 2PC WITHOUT rebuilding OpenAMP channels.
    bool switch_topology(NexusTopoState state,
                         std::uint32_t node_count = 16U,
                         std::uint32_t hop_count = 3U,
                         std::uint64_t custom_bitmask = 0ULL,
                         std::uint64_t fault_mask = 0ULL,
                         bool clear_stats = false,
                         std::uint8_t alive_peer_mask = 0x3U) noexcept;

    // Autonomous heartbeat watchdog: pings quiet peers at timeout/2, triggers degraded failover at timeout.
    // Returns true if an automatic failover transition was executed.
    bool check_peer_liveness(std::uint64_t timeout_ns = 15000000ULL, bool auto_failover = true) noexcept;
    void set_barrier_timeout_ns(std::uint64_t ns) noexcept { barrier_timeout_ticks_ = ns / 5ULL; }
    void set_sil_peer_halted(std::uint32_t core, bool halted) noexcept { sil_halted_[core & 1U] = halted; }
    bool peer_alive(std::uint32_t core) const noexcept { return peer_alive_[core & 1U]; }
    std::uint8_t alive_peer_mask() const noexcept {
        return static_cast<std::uint8_t>((peer_alive_[0] ? 1U : 0U) | (peer_alive_[1] ? 2U : 0U));
    }
    bool last_commit_confirmed() const noexcept { return last_commit_confirmed_; }
    std::uint32_t a53_crc_errors() const noexcept { return a53_crc_errors_; }
    std::uint64_t last_detect_ns() const noexcept { return last_detect_ns_; }
    std::uint64_t last_failover_switch_ns() const noexcept { return last_failover_switch_ns_; }
    std::uint64_t last_r5f_skew_ns() const noexcept { return last_r5f_skew_ns_; }
    std::uint64_t stale_epoch_drops() const noexcept { return stale_epoch_drops_; }
    void reset_stale_epoch_drops() noexcept { stale_epoch_drops_ = 0U; }
    void reset_a53_crc_errors() noexcept { a53_crc_errors_ = 0U; }
    void drain_quiescent(std::uint32_t quiet_us = 1000U) noexcept;
    r5::R5DynamicRouterNode& sil_r5_node(std::uint32_t core) noexcept { return sil_r5_[core & 1U]; }

    // Inject and complete a single routed packet, returning true on completion.
    bool run_single_packet(std::uint32_t seq, std::uint64_t custom_bitmask,
                           std::uint32_t compute_iters, NexusRoutedPacketPod& out_done,
                           std::uint32_t timeout_us = 50000U) noexcept;

    // Public round-robin fair-share drain with optional epoch filtering (exposed for tests & bench)
    std::uint32_t drain_a53_and_completions(NexusRoutedPacketPod* last_done = nullptr,
                                            bool filter_epoch = true,
                                            std::uint32_t max_per_core = 4U,
                                            std::vector<double>* rtt_out = nullptr) noexcept;

    // Run a bounded rate-paced sweep step (for saturation curves & live UI).
    SweepPointResult run_sweep_point(const SweepConfig& cfg);

    // Non-blocking tick for daemon live mode.
    void daemon_tick(std::uint32_t inject_count, std::uint64_t custom_bitmask,
                     std::uint32_t compute_iters) noexcept;

    hw::HwProfiler& profiler() noexcept { return prof_; }
    hw::OpenAmpFabric& fabric() noexcept { return fabric_; }
    TopologyFsm& fsm() noexcept { return fsm_; }
    const TopologyFsm& fsm() const noexcept { return fsm_; }
    OpenAmpGateway& gateway() noexcept { return *gateway_; }

    std::uint32_t openamp_rebuilds() const noexcept;
    std::uint64_t last_visited_mask() const noexcept { return last_visited_mask_; }
    const std::array<std::uint8_t, NEXUS_MAX_HOP_TRACE>& last_hop_trace() const noexcept { return last_hop_trace_; }
    std::uint64_t total_completed() const noexcept { return total_completed_; }
    std::uint64_t total_dropped() const noexcept { return total_dropped_; }
    NexusR5TelemetryPod r5_telem(std::uint32_t core) const noexcept { return r5_telem_[core & 1U]; }
    A53SysTelemetry sys_telem() const noexcept { return sys_telem_; }

private:
    void pump_sil_r5f(std::uint32_t budget = 32U) noexcept;

    bool is_silicon_ = false;
    bool active_irq_mode_ = false;
    std::uint64_t barrier_timeout_ticks_ = 40000000ULL; // 200 ms @ 200 MHz
    std::array<bool, 2> peer_alive_{{ true, true }};
    std::array<bool, 2> sil_halted_{{ false, false }};
    std::array<bool, 2> peer_ping_sent_{{ false, false }};
    std::array<std::uint32_t, 2> peer_last_hb_{{ 0U, 0U }};
    std::array<std::uint64_t, 2> peer_last_hb_pl_{{ 0U, 0U }};
    std::uint64_t last_detect_ns_ = 0U;
    std::uint64_t last_failover_switch_ns_ = 0U;
    std::uint64_t last_r5f_skew_ns_ = 0U;
    std::uint64_t stale_epoch_drops_ = 0U;
    std::uint32_t min_valid_epoch_ = 0U;
    std::uint32_t a53_crc_errors_ = 0U;
    bool last_commit_confirmed_ = true;
    std::uint32_t drain_rr_start_ = 0U;
    hw::HwProfiler prof_{};
    hw::OpenAmpFabric fabric_{};
    TopologyFsm fsm_{};
    A53SysProbes sys_probes_{};
    std::unique_ptr<OpenAmpGateway> gateway_{};
    std::array<std::unique_ptr<A53LogicalNode>, NEXUS_MAX_A53_NODES> a53_nodes_{};

    // Host SIL twins running the exact same R5DynamicRouterNode C++20 code!
    std::array<r5::R5DynamicRouterNode, 2> sil_r5_{};
    std::uint64_t pkt_seq_ = 0U;
    std::uint64_t total_completed_ = 0U;
    std::uint64_t total_dropped_ = 0U;
    std::uint64_t last_visited_mask_ = 0U;
    std::array<std::uint8_t, NEXUS_MAX_HOP_TRACE> last_hop_trace_{};
    std::array<NexusR5TelemetryPod, 2> r5_telem_{};
    A53SysTelemetry sys_telem_{};
    std::uint32_t sil_ctx_sw_mode_ = 0U;
};

} // namespace nexus::rt
