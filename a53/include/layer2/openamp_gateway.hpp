// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 2: Persistent OpenAMP Gateway (Multiplexes 64 Nodes over 2 A53<->R5F Links)
#pragma once

#include <cstdint>

#include "hw_profiler_mmio.hpp"
#include "nexus_abi.h"
#include "openamp_bus.hpp"

namespace nexus::rt {

class OpenAmpGateway {
public:
    OpenAmpGateway(hw::OpenAmpFabric& fabric, hw::HwProfiler& prof) noexcept
        : fabric_(fabric), prof_(prof) {}

    bool send_to_domain(std::uint8_t dst_dom, const NexusRoutedPacketPod& pkt) noexcept;
    bool poll_from_r5f(std::uint32_t core_id, NexusRoutedPacketPod& out_pkt) noexcept;

    // Explicit 2-Phase Commit primitives (prevents split-brain when one R5F rejects or dies!)
    void prepare_table(const NexusRoutingTablePod& tbl, std::uint32_t next_bank,
                       std::uint32_t cmd_flags, std::uint8_t peer_mask = 0x3U) noexcept;
    void commit_prepared_table(std::uint32_t next_bank, std::uint32_t epoch,
                               std::uint32_t cmd_flags, std::uint8_t peer_mask = 0x3U) noexcept;
    void abort_prepared_table(std::uint32_t active_bank, std::uint32_t epoch,
                              std::uint32_t cmd_flags, std::uint8_t peer_mask = 0x3U) noexcept;
    void wake_peer_doorbells(std::uint8_t peer_mask = 0x3U) noexcept;

    void stage_and_commit_table(const NexusRoutingTablePod& tbl, std::uint32_t bank,
                                std::uint32_t cmd_flags) noexcept;

    bool read_r5f_telemetry(std::uint32_t core_id, NexusR5TelemetryPod& out) const noexcept;
    void update_hw_queue_depths() noexcept;

    void set_irq_kick_enabled(bool en) noexcept { irq_kick_enabled_ = en; }
    bool irq_kick_enabled() const noexcept { return irq_kick_enabled_; }
    void wake_r5f_doorbells() noexcept;

    std::uint64_t a53_to_r5f0_tx() const noexcept { return tx_r5f0_; }
    std::uint64_t a53_to_r5f1_tx() const noexcept { return tx_r5f1_; }
    std::uint64_t rx_from_r5f0() const noexcept { return rx_r5f0_; }
    std::uint64_t rx_from_r5f1() const noexcept { return rx_r5f1_; }

private:
    hw::OpenAmpFabric& fabric_;
    hw::HwProfiler& prof_;
    bool irq_kick_enabled_ = false;
    std::uint64_t tx_r5f0_ = 0U;
    std::uint64_t tx_r5f1_ = 0U;
    std::uint64_t rx_r5f0_ = 0U;
    std::uint64_t rx_r5f1_ = 0U;
};

} // namespace nexus::rt
