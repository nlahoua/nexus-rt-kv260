// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "topology_fsm.hpp"

#include <cstring>

namespace nexus::rt {

TopologyFsm::TopologyFsm() noexcept {
    std::memset(&active_tbl_, 0, sizeof(active_tbl_));
    std::memset(&staged_tbl_, 0, sizeof(staged_tbl_));
    active_tbl_.topo_state = NEXUS_TOPO_BOOT_INIT;
    active_tbl_.hop_limit = 32U;
}

void TopologyFsm::init_standby() noexcept {
    state_ = NEXUS_TOPO_IDLE_STANDBY;
    epoch_ = 1U;
    active_bank_ = 0U;
    active_tbl_ = build_table(NEXUS_TOPO_IDLE_STANDBY, 16U, 3U, 0ULL, 0ULL);
    active_tbl_.epoch = epoch_;
    staged_tbl_ = active_tbl_;
    barrier_ = BarrierState{};
}

std::uint64_t TopologyFsm::compute_active_mask(std::uint32_t node_count) noexcept {
    if (node_count == 0U) return 1ULL;
    if (node_count >= 64U) return 0xFFFFFFFFFFFFFFFFULL;
    // Distribute active nodes evenly across A53 (0..31), R5F_0 (32..47), R5F_1 (48..63)
    const std::uint32_t r50_n = (node_count >= 3U) ? ((node_count + 2U) / 4U) : (node_count >= 2U ? 1U : 0U);
    const std::uint32_t r51_n = (node_count >= 4U) ? (node_count / 4U) : (node_count >= 3U ? 1U : 0U);
    const std::uint32_t clamped_r50 = (r50_n > 16U) ? 16U : r50_n;
    const std::uint32_t clamped_r51 = (r51_n > 16U) ? 16U : r51_n;
    std::uint32_t a53_n = node_count - clamped_r50 - clamped_r51;
    if (a53_n > 32U) a53_n = 32U;
    if (a53_n == 0U) a53_n = 1U;

    std::uint64_t mask = 0ULL;
    mask |= (a53_n >= 32U) ? NEXUS_MASK_A53 : ((1ULL << a53_n) - 1ULL);
    if (clamped_r50 > 0U) {
        mask |= ((clamped_r50 >= 16U) ? 0xFFFFULL : ((1ULL << clamped_r50) - 1ULL)) << 32;
    }
    if (clamped_r51 > 0U) {
        mask |= ((clamped_r51 >= 16U) ? 0xFFFFULL : ((1ULL << clamped_r51) - 1ULL)) << 48;
    }
    return mask;
}

NexusRoutingTablePod TopologyFsm::build_table(NexusTopoState state,
                                              std::uint32_t node_count,
                                              std::uint32_t hop_count,
                                              std::uint64_t custom_bitmask,
                                              std::uint64_t fault_mask) const noexcept {
    NexusRoutingTablePod tbl{};
    tbl.epoch = epoch_ + 1U;
    tbl.topo_state = static_cast<std::uint32_t>(state);
    tbl.route_mode = (state == NEXUS_TOPO_MESH_BITMASK) ? NEXUS_RMODE_BITMASK :
                     (state == NEXUS_TOPO_FAILOVER_BYPASS) ? NEXUS_RMODE_HYBRID : NEXUS_RMODE_TABLE;
    tbl.fault_node_mask = fault_mask;
    tbl.port_reach_mask[NEXUS_DOM_A53] = NEXUS_MASK_A53;
    tbl.port_reach_mask[NEXUS_DOM_R5F0] = NEXUS_MASK_R5F0;
    tbl.port_reach_mask[NEXUS_DOM_R5F1] = NEXUS_MASK_R5F1;
    tbl.hop_limit = (hop_count > 0U && hop_count <= NEXUS_MAX_TTL) ? (hop_count + 4U) : 32U;
    if (tbl.hop_limit > NEXUS_MAX_TTL) tbl.hop_limit = NEXUS_MAX_TTL;

    if (custom_bitmask != 0ULL) {
        tbl.active_node_mask = custom_bitmask | 1ULL; // Always keep sink node 0 active
    } else {
        tbl.active_node_mask = compute_active_mask(node_count);
    }
    tbl.active_node_count = nexus_popcount64(tbl.active_node_mask);

    // Default all entries to return to sink 0
    for (std::uint32_t i = 0U; i < NEXUS_MAX_NODES; ++i) {
        tbl.entries[i].primary_next = NEXUS_NODE_SINK;
        tbl.entries[i].backup_next = NEXUS_NODE_SINK;
        tbl.entries[i].flags = 0x05U;
        tbl.entries[i].cost_weight = 1U;
    }

    switch (state) {
        case NEXUS_TOPO_STAR_HUB_SPOKE:
            // A53 hub (0) -> R5F_0 (32) -> A53 (0) and A53 (0) -> R5F_1 (48) -> A53 (0)
            tbl.entries[0].primary_next = 32U;
            tbl.entries[0].backup_next = 48U;
            tbl.entries[32].primary_next = 0U;
            tbl.entries[32].backup_next = 0U;
            tbl.entries[48].primary_next = 0U;
            tbl.entries[48].backup_next = 0U;
            break;

        case NEXUS_TOPO_RING_3CORE:
        case NEXUS_TOPO_FAILOVER_BYPASS:
            // 3-core closed ring: A53 (0) -> R5F_0 (32) -> R5F_1 (48) -> A53 (0)
            // Failover bypasses R5F_0 directly: A53 (0) -> R5F_1 (48) -> A53 (0)
            tbl.entries[0].primary_next = 32U;
            tbl.entries[0].backup_next = 48U;
            tbl.entries[32].primary_next = 48U;
            tbl.entries[32].backup_next = 0U;
            tbl.entries[48].primary_next = 0U;
            tbl.entries[48].backup_next = 0U;
            tbl.entries[32].cost_weight = 2U;
            tbl.entries[48].cost_weight = 2U;
            break;

        case NEXUS_TOPO_PIPELINE_DAISY:
        case NEXUS_TOPO_SATURATION_SWEEP: {
            // Deterministic H-hop chain across A53 -> R5F_0 internal hops -> R5F_1 internal hops -> A53
            std::uint32_t h = (hop_count < 2U) ? 2U : ((hop_count > 32U) ? 32U : hop_count);
            std::uint8_t chain[34]{};
            std::uint32_t clen = 0U;
            chain[clen++] = 0U;
            const std::uint32_t r50_hops = (h >= 2U) ? ((h - 1U + 1U) / 2U) : 1U;
            const std::uint32_t r51_hops = (h > r50_hops + 1U) ? (h - 1U - r50_hops) : 0U;
            for (std::uint32_t i = 0U; i < r50_hops && i < 16U; ++i) {
                chain[clen++] = static_cast<std::uint8_t>(32U + i);
            }
            for (std::uint32_t i = 0U; i < r51_hops && i < 16U; ++i) {
                chain[clen++] = static_cast<std::uint8_t>(48U + i);
            }
            for (std::uint32_t i = 0U; i < clen; ++i) {
                const std::uint8_t cur = chain[i];
                const std::uint8_t nxt = (i + 1U < clen) ? chain[i + 1U] : NEXUS_NODE_SINK;
                const std::uint8_t bkp = (i + 2U < clen) ? chain[i + 2U] : NEXUS_NODE_SINK;
                tbl.entries[cur].primary_next = nxt;
                tbl.entries[cur].backup_next = bkp;
                tbl.entries[cur].cost_weight = static_cast<std::uint8_t>((nexus_domain_of(cur) != nexus_domain_of(nxt)) ? 2U : 1U);
                tbl.active_node_mask |= (1ULL << cur);
            }
            tbl.active_node_count = nexus_popcount64(tbl.active_node_mask);
            break;
        }

        case NEXUS_TOPO_MESH_BITMASK:
            tbl.entries[0].primary_next = 32U;
            tbl.entries[0].backup_next = 48U;
            tbl.entries[32].primary_next = 48U;
            tbl.entries[32].backup_next = 0U;
            tbl.entries[48].primary_next = 0U;
            tbl.entries[48].backup_next = 0U;
            break;

        default:
            break;
    }

    return tbl;
}

bool TopologyFsm::begin_transition(NexusTopoState target_state,
                                   const NexusRoutingTablePod& staged_tbl,
                                   std::uint64_t now_ticks_5ns,
                                   std::uint64_t timeout_ticks_5ns,
                                   std::uint8_t required_peer_mask) noexcept {
    if (!nexus_topo_transition_allowed(static_cast<std::uint32_t>(state_),
                                       static_cast<std::uint32_t>(target_state))) {
        return false;
    }
    ++epoch_;
    staged_tbl_ = staged_tbl;
    staged_tbl_.epoch = epoch_;
    staged_tbl_.topo_state = static_cast<std::uint32_t>(target_state);

    barrier_.pending = true;
    barrier_.target_epoch = epoch_;
    barrier_.target_state = static_cast<std::uint8_t>(target_state);
    barrier_.required_peer_mask = required_peer_mask & 0x3U;
    barrier_.r5f0_ack = NEXUS_BARRIER_IDLE;
    barrier_.r5f1_ack = NEXUS_BARRIER_IDLE;
    barrier_.deadline_ticks_5ns = now_ticks_5ns + timeout_ticks_5ns;
    return true;
}

std::uint32_t TopologyFsm::poll_barrier(std::uint32_t r5f0_ack_epoch, std::uint32_t r5f0_status,
                                        std::uint32_t r5f1_ack_epoch, std::uint32_t r5f1_status,
                                        std::uint64_t now_ticks_5ns) noexcept {
    if (!barrier_.pending) return NEXUS_BARRIER_IDLE;

    const bool need0 = (barrier_.required_peer_mask & 1U) != 0U;
    const bool need1 = (barrier_.required_peer_mask & 2U) != 0U;

    if (need0 && r5f0_ack_epoch == barrier_.target_epoch) {
        barrier_.r5f0_ack = static_cast<std::uint8_t>(r5f0_status);
    }
    if (need1 && r5f1_ack_epoch == barrier_.target_epoch) {
        barrier_.r5f1_ack = static_cast<std::uint8_t>(r5f1_status);
    }

    // Reject from any required (alive) peer preempts timeout
    if ((need0 && barrier_.r5f0_ack == NEXUS_BARRIER_REJECTED) ||
        (need1 && barrier_.r5f1_ack == NEXUS_BARRIER_REJECTED)) {
        barrier_.pending = false;
        ++barrier_.rollbacks;
        ++epoch_;
        return NEXUS_BARRIER_REJECTED;
    }
    // Commit iff every required (alive) peer delivered fresh ACCEPTED ACK (0-quorum => immediate A53 sink failover)
    if ((!need0 || barrier_.r5f0_ack == NEXUS_BARRIER_ACCEPTED) &&
        (!need1 || barrier_.r5f1_ack == NEXUS_BARRIER_ACCEPTED)) {
        barrier_.pending = false;
        active_tbl_ = staged_tbl_;
        active_bank_ = (active_bank_ ^ 1U) & 1U;
        state_ = static_cast<NexusTopoState>(barrier_.target_state);
        ++barrier_.commits;
        ++switch_count_;
        return NEXUS_BARRIER_ACCEPTED;
    }
    if (now_ticks_5ns >= barrier_.deadline_ticks_5ns) {
        barrier_.pending = false;
        ++barrier_.timeouts;
        ++barrier_.rollbacks;
        ++epoch_;
        return NEXUS_BARRIER_TIMEOUT;
    }
    return NEXUS_BARRIER_IDLE;
}

void TopologyFsm::commit_immediate_sil(const NexusRoutingTablePod& tbl) noexcept {
    active_tbl_ = tbl;
    epoch_ = tbl.epoch;
    active_bank_ = (active_bank_ ^ 1U) & 1U;
    state_ = static_cast<NexusTopoState>(tbl.topo_state);
    ++switch_count_;
    ++barrier_.commits;
}

} // namespace nexus::rt
