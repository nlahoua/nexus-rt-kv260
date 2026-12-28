// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 3: Dynamic Topology State Machine & All-or-Nothing DualPeerBarrier
// Hot-switches routing tables and 64-bit destination bitmasks with ZERO OpenAMP rebuilds.
#pragma once

#include <cstdint>

#include "nexus_abi.h"

namespace nexus::rt {

struct BarrierState {
    bool pending = false;
    std::uint32_t target_epoch = 0U;
    std::uint8_t target_state = NEXUS_TOPO_IDLE_STANDBY;
    std::uint8_t required_peer_mask = 0x3U; // bit0=R5F_0, bit1=R5F_1
    std::uint8_t r5f0_ack = NEXUS_BARRIER_IDLE;
    std::uint8_t r5f1_ack = NEXUS_BARRIER_IDLE;
    std::uint64_t deadline_ticks_5ns = 0U;
    std::uint64_t commits = 0U;
    std::uint64_t rollbacks = 0U;
    std::uint64_t timeouts = 0U;
};

class TopologyFsm {
public:
    TopologyFsm() noexcept;

    void init_standby() noexcept;
    void sync_from_hw(std::uint32_t hw_epoch, std::uint32_t hw_bank) noexcept {
        if (hw_epoch > epoch_) epoch_ = hw_epoch;
        active_bank_ = hw_bank & 1U;
    }

    // Build a deterministic, loop-free routing table for any topology preset.
    NexusRoutingTablePod build_table(NexusTopoState state,
                                     std::uint32_t node_count,
                                     std::uint32_t hop_count,
                                     std::uint64_t custom_bitmask,
                                     std::uint64_t fault_mask) const noexcept;

    // Begin atomic two-peer (or degraded-quorum) transition (returns false if forbidden by FSM).
    bool begin_transition(NexusTopoState target_state,
                          const NexusRoutingTablePod& staged_tbl,
                          std::uint64_t now_ticks_5ns,
                          std::uint64_t timeout_ticks_5ns = 2000000ULL,
                          std::uint8_t required_peer_mask = 0x3U) noexcept;

    // Evaluate R5F_0 & R5F_1 barrier ACKs. Returns:
    //   NEXUS_BARRIER_IDLE (still pending or idle),
    //   NEXUS_BARRIER_ACCEPTED (both fresh ACCEPTED -> committed!),
    //   NEXUS_BARRIER_REJECTED (either rejected -> rolled back!),
    //   NEXUS_BARRIER_TIMEOUT  (deadline exceeded -> rolled back!)
    std::uint32_t poll_barrier(std::uint32_t r5f0_ack_epoch, std::uint32_t r5f0_status,
                               std::uint32_t r5f1_ack_epoch, std::uint32_t r5f1_status,
                               std::uint64_t now_ticks_5ns) noexcept;

    void commit_immediate_sil(const NexusRoutingTablePod& tbl) noexcept;

    NexusTopoState current_state() const noexcept { return state_; }
    std::uint32_t current_epoch() const noexcept { return epoch_; }
    std::uint32_t active_bank() const noexcept { return active_bank_; }
    const NexusRoutingTablePod& active_table() const noexcept { return active_tbl_; }
    const NexusRoutingTablePod& staged_table() const noexcept { return staged_tbl_; }
    const BarrierState& barrier() const noexcept { return barrier_; }
    std::uint64_t switch_count() const noexcept { return switch_count_; }

    static std::uint64_t compute_active_mask(std::uint32_t node_count) noexcept;

private:
    NexusTopoState state_ = NEXUS_TOPO_BOOT_INIT;
    std::uint32_t epoch_ = 0U;
    std::uint32_t active_bank_ = 0U;
    std::uint64_t switch_count_ = 0U;
    NexusRoutingTablePod active_tbl_{};
    NexusRoutingTablePod staged_tbl_{};
    BarrierState barrier_{};
};

} // namespace nexus::rt
