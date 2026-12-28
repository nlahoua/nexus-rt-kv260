// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "node_controller.hpp"

namespace nexus::rt {

std::uint32_t A53LogicalNode::step(std::uint32_t wake_mask, std::uint64_t now_ticks_5ns) noexcept {
    (void)wake_mask;
    (void)now_ticks_5ns;
    std::uint32_t count = 0U;
    NexusRoutedPacketPod pkt{};

    while (rx_ring_.try_pop(pkt)) {
        if (pkt.ttl == 0U) {
            ++ttl_drops_;
            continue;
        }
        --pkt.ttl;
        if (pkt.hop_count < NEXUS_MAX_HOP_TRACE) {
            pkt.hop_trace[pkt.hop_count] = node_id();
        }
        pkt.visited_bitmask |= (1ULL << node_id());
        ++pkt.hop_count;
        last_visited_ = pkt.visited_bitmask;

        if (pkt.compute_iters > 0U) {
            std::uint32_t acc = pkt.payload_word ^ 0xA5A55A5AU;
            for (std::uint32_t i = 0U; i < pkt.compute_iters; ++i) {
                acc = (acc * 1664525U) + 1013904223U;
            }
            pkt.payload_word = acc;
        }

        if (tbl_ != nullptr && (pkt.flags & NEXUS_PKT_FLAG_UNICAST_CHAIN) != 0U) {
            const auto& e = tbl_->entries[node_id()];
            std::uint8_t next = e.primary_next;
            if (next < NEXUS_MAX_NODES && ((tbl_->fault_node_mask & (1ULL << next)) != 0ULL)) {
                next = e.backup_next;
            }
            if (next >= NEXUS_MAX_NODES || next == node_id() || next == NEXUS_NODE_SINK ||
                ((tbl_->fault_node_mask & (1ULL << next)) != 0ULL)) {
                pkt.flags |= NEXUS_PKT_FLAG_ECHO_ACK;
                pkt.cur_node = pkt.src_node;
            } else {
                pkt.cur_node = next;
            }
        }
        out_ring_.try_push(pkt);
        ++processed_;
        ++count;
    }
    return count;
}

} // namespace nexus::rt
