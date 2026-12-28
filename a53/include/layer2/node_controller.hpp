// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 2: Single-Owner Logical Node Controller (A53 Nodes 0..31)
#pragma once

#include <cstdint>

#include "bounded_ring_queue.hpp"
#include "nexus_abi.h"
#include "wakeup_notifier.hpp"

namespace nexus::rt {

static constexpr std::uint32_t kWakeIngress = (1U << 0);
static constexpr std::uint32_t kWakeConfig  = (1U << 1);
static constexpr std::uint32_t kWakeTick    = (1U << 2);

class NodeControllerBase {
public:
    explicit NodeControllerBase(std::uint8_t node_id) noexcept : node_id_(node_id) {}
    virtual ~NodeControllerBase() = default;

    NodeControllerBase(const NodeControllerBase&) = delete;
    NodeControllerBase& operator=(const NodeControllerBase&) = delete;

    virtual void init() noexcept = 0;
    virtual std::uint32_t step(std::uint32_t wake_mask, std::uint64_t now_ticks_5ns) noexcept = 0;

    std::uint8_t node_id() const noexcept { return node_id_; }
    WakeupNotifier& notifier() noexcept { return notifier_; }
    const WakeupNotifier& notifier() const noexcept { return notifier_; }

private:
    std::uint8_t node_id_ = 0U;
    WakeupNotifier notifier_{};
};

class A53LogicalNode final : public NodeControllerBase {
public:
    explicit A53LogicalNode(std::uint8_t node_id) noexcept : NodeControllerBase(node_id) {}

    void init() noexcept override {
        rx_ring_.reset();
        out_ring_.reset();
        processed_ = 0U;
        ttl_drops_ = 0U;
        last_visited_ = 0U;
    }

    bool enqueue(const NexusRoutedPacketPod& pkt) noexcept {
        const bool ok = rx_ring_.try_push(pkt);
        if (ok) notifier().notify(kWakeIngress);
        return ok;
    }

    bool pop_outgoing(NexusRoutedPacketPod& out) noexcept {
        return out_ring_.try_pop(out);
    }

    void set_routing_table(const NexusRoutingTablePod* tbl) noexcept {
        tbl_ = tbl;
        notifier().notify(kWakeConfig);
    }

    std::uint32_t step(std::uint32_t wake_mask, std::uint64_t now_ticks_5ns) noexcept override;

    std::uint64_t processed_count() const noexcept { return processed_; }
    std::uint64_t ttl_drop_count() const noexcept { return ttl_drops_; }
    std::uint32_t rx_depth() const noexcept { return static_cast<std::uint32_t>(rx_ring_.size()); }
    std::uint32_t rx_hwm() const noexcept { return static_cast<std::uint32_t>(rx_ring_.high_watermark()); }
    std::uint64_t rx_drops() const noexcept { return rx_ring_.drop_count(); }
    std::uint64_t last_visited() const noexcept { return last_visited_; }

private:
    const NexusRoutingTablePod* tbl_ = nullptr;
    BoundedRingQueue<NexusRoutedPacketPod, 32> rx_ring_{};
    BoundedRingQueue<NexusRoutedPacketPod, 32> out_ring_{};
    std::uint64_t processed_ = 0U;
    std::uint64_t ttl_drops_ = 0U;
    std::uint64_t last_visited_ = 0U;
};

} // namespace nexus::rt
