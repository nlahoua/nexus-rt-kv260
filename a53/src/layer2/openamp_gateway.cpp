// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "openamp_gateway.hpp"

namespace nexus::rt {

bool OpenAmpGateway::send_to_domain(std::uint8_t dst_dom, const NexusRoutedPacketPod& pkt) noexcept {
    if (dst_dom == NEXUS_DOM_R5F0) {
        const bool ok = fabric_.link(0U).send_rpmsg(
            true, NEXUS_RPMSG_EPT_ROUTER_A53, NEXUS_RPMSG_EPT_ROUTER_R5F0,
            &pkt, static_cast<std::uint16_t>(sizeof(pkt)));
        if (ok) {
            ++tx_r5f0_;
            if (irq_kick_enabled_) {
                prof_.fire_doorbell(NEXUS_IRQ_CH_TO_R5F0_DB, NEXUS_DB_SRC_A53);
            }
        } else {
            prof_.add_queue_drops(NEXUS_Q_A53_TO_R5F0, 1U);
        }
        return ok;
    }
    if (dst_dom == NEXUS_DOM_R5F1) {
        const bool ok = fabric_.link(1U).send_rpmsg(
            true, NEXUS_RPMSG_EPT_ROUTER_A53, NEXUS_RPMSG_EPT_ROUTER_R5F1,
            &pkt, static_cast<std::uint16_t>(sizeof(pkt)));
        if (ok) {
            ++tx_r5f1_;
            if (irq_kick_enabled_) {
                prof_.fire_doorbell(NEXUS_IRQ_CH_TO_R5F1_DB, NEXUS_DB_SRC_A53);
            }
        } else {
            prof_.add_queue_drops(NEXUS_Q_A53_TO_R5F1, 1U);
        }
        return ok;
    }
    return false;
}

void OpenAmpGateway::wake_peer_doorbells(std::uint8_t peer_mask) noexcept {
    if ((peer_mask & 1U) != 0U) prof_.fire_doorbell(NEXUS_IRQ_CH_TO_R5F0_DB, NEXUS_DB_SRC_A53);
    if ((peer_mask & 2U) != 0U) prof_.fire_doorbell(NEXUS_IRQ_CH_TO_R5F1_DB, NEXUS_DB_SRC_A53);
}

void OpenAmpGateway::wake_r5f_doorbells() noexcept {
    wake_peer_doorbells(0x3U);
}

bool OpenAmpGateway::poll_from_r5f(std::uint32_t core_id, NexusRoutedPacketPod& out_pkt) noexcept {
    const std::uint32_t link_id = core_id & 1U;
    std::uint32_t src = 0U, dst = 0U;
    std::uint16_t len = 0U;
    const bool ok = fabric_.link(link_id).recv_rpmsg(
        true, src, dst, &out_pkt, static_cast<std::uint16_t>(sizeof(out_pkt)), len);
    if (ok) {
        if (link_id == 0U) {
            ++rx_r5f0_;
            prof_.ack_irq(NEXUS_IRQ_CH_R5F0_TO_A53);
        } else {
            ++rx_r5f1_;
            prof_.ack_irq(NEXUS_IRQ_CH_R5F1_TO_A53);
        }
    }
    return ok && (len == sizeof(NexusRoutedPacketPod));
}

void OpenAmpGateway::prepare_table(const NexusRoutingTablePod& tbl, std::uint32_t next_bank,
                                   std::uint32_t cmd_flags, std::uint8_t peer_mask) noexcept {
    const std::int32_t target_bank = static_cast<std::int32_t>(next_bank & 1U);
    std::uint32_t prep_flags = (cmd_flags | NEXUS_CMD_FLAG_PREPARE_REQ) &
                               ~(NEXUS_CMD_FLAG_COMMIT_REQ | NEXUS_CMD_FLAG_ABORT_REQ | NEXUS_CMD_FLAG_PREPARE_BANK1);
    if (target_bank == 1) {
        prep_flags |= NEXUS_CMD_FLAG_PREPARE_BANK1;
    }
    if ((peer_mask & 1U) != 0U) fabric_.link(0U).stage_routing_table(tbl, target_bank);
    if ((peer_mask & 2U) != 0U) fabric_.link(1U).stage_routing_table(tbl, target_bank);
    // Keep active_bank pointing at OLD bank during Phase 1!
    if ((peer_mask & 1U) != 0U) fabric_.link(0U).send_control_cmd(tbl.epoch, prep_flags);
    if ((peer_mask & 2U) != 0U) fabric_.link(1U).send_control_cmd(tbl.epoch, prep_flags);
    wake_peer_doorbells(peer_mask);
}

void OpenAmpGateway::commit_prepared_table(std::uint32_t next_bank, std::uint32_t epoch,
                                           std::uint32_t cmd_flags, std::uint8_t peer_mask) noexcept {
    const std::uint32_t com_flags = (cmd_flags | NEXUS_CMD_FLAG_COMMIT_REQ) &
                                    ~(NEXUS_CMD_FLAG_PREPARE_REQ | NEXUS_CMD_FLAG_ABORT_REQ);
    if ((peer_mask & 1U) != 0U) fabric_.link(0U).commit_routing_table(next_bank & 1U, epoch, com_flags);
    if ((peer_mask & 2U) != 0U) fabric_.link(1U).commit_routing_table(next_bank & 1U, epoch, com_flags);
    wake_peer_doorbells(peer_mask);
}

void OpenAmpGateway::abort_prepared_table(std::uint32_t active_bank, std::uint32_t epoch,
                                          std::uint32_t cmd_flags, std::uint8_t peer_mask) noexcept {
    const std::uint32_t ab_flags = (cmd_flags | NEXUS_CMD_FLAG_ABORT_REQ) &
                                   ~(NEXUS_CMD_FLAG_PREPARE_REQ | NEXUS_CMD_FLAG_COMMIT_REQ);
    if ((peer_mask & 1U) != 0U) fabric_.link(0U).commit_routing_table(active_bank & 1U, epoch, ab_flags);
    if ((peer_mask & 2U) != 0U) fabric_.link(1U).commit_routing_table(active_bank & 1U, epoch, ab_flags);
    wake_peer_doorbells(peer_mask);
}

void OpenAmpGateway::stage_and_commit_table(const NexusRoutingTablePod& tbl, std::uint32_t bank,
                                            std::uint32_t cmd_flags) noexcept {
    // Stage into the EXACT target bank on both R5F links, then flip bank atomically (0 OpenAMP rebuilds)
    const std::int32_t target_bank = static_cast<std::int32_t>(bank & 1U);
    fabric_.link(0U).stage_routing_table(tbl, target_bank);
    fabric_.link(1U).stage_routing_table(tbl, target_bank);
    fabric_.link(0U).commit_routing_table(bank & 1U, tbl.epoch, cmd_flags);
    fabric_.link(1U).commit_routing_table(bank & 1U, tbl.epoch, cmd_flags);
}

bool OpenAmpGateway::read_r5f_telemetry(std::uint32_t core_id, NexusR5TelemetryPod& out) const noexcept {
    return fabric_.link(core_id & 1U).read_telemetry(out);
}

void OpenAmpGateway::update_hw_queue_depths() noexcept {
    prof_.update_queue_depth(NEXUS_Q_A53_TO_R5F0, fabric_.link(0U).tx_queue_depth(true), NEXUS_VRING_NUM_DESC);
    prof_.update_queue_depth(NEXUS_Q_R5F0_TO_A53, fabric_.link(0U).rx_queue_depth(true), NEXUS_VRING_NUM_DESC);
    prof_.update_queue_depth(NEXUS_Q_A53_TO_R5F1, fabric_.link(1U).tx_queue_depth(true), NEXUS_VRING_NUM_DESC);
    prof_.update_queue_depth(NEXUS_Q_R5F1_TO_A53, fabric_.link(1U).rx_queue_depth(true), NEXUS_VRING_NUM_DESC);
    prof_.update_queue_depth(NEXUS_Q_R5F0_TO_R5F1, fabric_.link(2U).tx_queue_depth(true), NEXUS_VRING_NUM_DESC);
    prof_.update_queue_depth(NEXUS_Q_R5F1_TO_R5F0, fabric_.link(2U).rx_queue_depth(true), NEXUS_VRING_NUM_DESC);
}

} // namespace nexus::rt
