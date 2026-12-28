// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "nexus_r5_router.hpp"

#include "nexus_crc32c.h"
#include "nexus_dev_mmio.h"
#include "nexus_hw_regs.h"

namespace nexus::r5 {

static inline void copy_bytes(void* dst, const void* src, size_t n) noexcept {
    uint8_t* d = static_cast<uint8_t*>(dst);
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0U; i < n; ++i) d[i] = s[i];
}

static inline void zero_bytes(void* dst, size_t n) noexcept {
    uint8_t* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0U; i < n; ++i) d[i] = 0U;
}

uint64_t R5DynamicRouterNode::now_pl() const noexcept {
    if (hooks_.read_pl_ticks_fn != nullptr) {
        return hooks_.read_pl_ticks_fn();
    }
    if (hooks_.prof_mmio != nullptr) {
        const uint32_t lo_off = (core_id_ == 0U) ? NEXUS_REG_TIME_LO : NEXUS_REG_R5F1_TIME_LO;
        const uint32_t hi_off = (core_id_ == 0U) ? NEXUS_REG_TIME_HI : NEXUS_REG_R5F1_TIME_HI;
        const uint32_t lo = nexus_mmio_r32(hooks_.prof_mmio, lo_off);
        const uint32_t hi = nexus_mmio_r32(hooks_.prof_mmio, hi_off);
        return (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
    }
    return 0ULL;
}

static inline void finalize_pkt_crc(NexusRoutedPacketPod& pkt) noexcept {
    if ((pkt.flags & NEXUS_PKT_FLAG_CRC32C) != 0U) {
        pkt.checksum = nexus_crc32c(&pkt, offsetof(NexusRoutedPacketPod, checksum));
    }
}

void R5DynamicRouterNode::init(uint32_t core_id, uint32_t os_mode, const R5RouterHooks& hooks) noexcept {
    core_id_ = core_id & 1U;
    os_mode_ = os_mode;
    my_domain_ = (core_id_ == 0U) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1;
    my_dom_mask_ = nexus_domain_mask(my_domain_);
    hooks_ = hooks;

    zero_bytes(&active_tbl_, sizeof(active_tbl_));
    zero_bytes(&staged_tbl_, sizeof(staged_tbl_));
    zero_bytes(&telem_, sizeof(telem_));
    local_q_.reset();
    has_staged_ = false;
    stats_just_cleared_ = false;
    halt_requested_ = false;
    vring_tx_drops_ = 0U;
    crc_errors_ = 0U;
    worker_exec_count_ = 0U;
    worker_seen_mask_ = 0U;
    pid_integ_ = 0;
    pid_prev_err_ = 0;

    active_tbl_.epoch = 0U;
    active_tbl_.topo_state = NEXUS_TOPO_IDLE_STANDBY;
    active_tbl_.route_mode = NEXUS_RMODE_HYBRID;
    active_tbl_.active_node_mask = 0xFFFFFFFFFFFFFFFFULL;
    active_tbl_.fault_node_mask = 0ULL;
    active_tbl_.active_node_count = 64U;
    active_tbl_.port_reach_mask[NEXUS_DOM_A53] = NEXUS_MASK_A53;
    active_tbl_.port_reach_mask[NEXUS_DOM_R5F0] = NEXUS_MASK_R5F0;
    active_tbl_.port_reach_mask[NEXUS_DOM_R5F1] = NEXUS_MASK_R5F1;
    active_tbl_.hop_limit = 32U;

    telem_.magic = NEXUS_TELEM_MAGIC;
    telem_.core_id = core_id_;
    telem_.os_mode = os_mode_;
    telem_.active_state = NEXUS_TOPO_IDLE_STANDBY;
    telem_.ack_status = NEXUS_BARRIER_IDLE;
    telem_.openamp_rebuilds = 0U; // INVARIANT: persistent OpenAMP channels are never rebuilt

    last_cmd_seq_ = 0U;
    telem_seq_ = 0U;
    a53_tx_avail_ = 0U;
    a53_rx_last_ = 0U;
    peer_tx_avail_ = 0U;
    peer_rx_last_ = 0U;
    step_calls_ = 0U;
    ocm_stress_active_ = false;
    ocm_stress_target_ = 0U;
    ocm_stress_sent_ = 0U;
    ocm_stress_done_ = 0U;
    ocm_stress_t0_ = 0ULL;
    r5_tx_gen_active_ = false;
    r5_tx_gen_limit_ = 0U;
    r5_tx_gen_sent_ = 0U;
    r5_tx_gen_seq_ = 0U;
    owd_rx_count_ = 0U;
    owd_max_cyc_ = 0U;

    if (hooks_.link_a53 != nullptr) {
        // Reclaim any full-ring queued packets left behind during a crash/restart so A53 isn't stuck!
        a53_tx_avail_ = hooks_.link_a53->rx.avail.idx;
        a53_rx_last_ = hooks_.link_a53->tx.avail.idx;
        hooks_.link_a53->tx.used.idx = a53_rx_last_;
        hooks_.link_a53->hdr.ns_announced |= 2U;
        last_cmd_seq_ = hooks_.link_a53->hdr.host_cmd_seq;
        // Clear stuck odd telem_seqlock left if this core crashed mid-telemetry write
        if ((hooks_.link_a53->hdr.telem_seqlock & 1U) != 0U) {
            hooks_.link_a53->hdr.telem_seqlock = hooks_.link_a53->hdr.telem_seqlock + 1U;
        }
        telem_seq_ = (hooks_.link_a53->hdr.telem_seqlock >> 1);
        // Adopt current active routing table & epoch immediately when restarting onto a live link
        if (hooks_.link_a53->hdr.magic == NEXUS_OPENAMP_MAGIC) {
            const uint32_t ab = hooks_.link_a53->hdr.active_bank & 1U;
            NexusRoutingTablePod cur{};
            nexus_dev_copy_from32(&cur, &hooks_.link_a53->hdr.table_bank[ab], sizeof(cur));
            nexus_dmb();
            if (cur.epoch > 0U && cur.topo_state < NEXUS_TOPO_COUNT && cur.hop_limit <= NEXUS_MAX_TTL) {
                active_tbl_ = cur;
                telem_.active_epoch = cur.epoch;
                telem_.active_state = cur.topo_state;
                telem_.ack_epoch = cur.epoch;
                telem_.ack_status = NEXUS_BARRIER_ACCEPTED;
            }
        }
        nexus_dmb();
    }
    if (hooks_.link_peer != nullptr) {
        if (core_id_ == 0U) {
            peer_tx_avail_ = hooks_.link_peer->tx.avail.idx;
            peer_rx_last_ = hooks_.link_peer->rx.avail.idx;
            hooks_.link_peer->rx.used.idx = peer_rx_last_;
            hooks_.link_peer->hdr.ns_announced |= 1U;
        } else {
            peer_tx_avail_ = hooks_.link_peer->rx.avail.idx;
            peer_rx_last_ = hooks_.link_peer->tx.avail.idx;
            hooks_.link_peer->tx.used.idx = peer_rx_last_;
            hooks_.link_peer->hdr.ns_announced |= 2U;
        }
        nexus_dmb();
    }
    publish_telemetry();
}

void R5DynamicRouterNode::set_footprint(uint32_t btcm_used_b, uint32_t stack_hwm_b, uint32_t active_tasks) noexcept {
    telem_.btcm_used_bytes = btcm_used_b;
    telem_.stack_hwm_bytes = stack_hwm_b;
    telem_.active_tasks = active_tasks;
}

void R5DynamicRouterNode::record_ctx_switch_pl(uint32_t dur_pl_cyc) noexcept {
    ++telem_.ctx_sw_count;
    telem_.ctx_sw_last_pl_cyc = dur_pl_cyc;
    if (dur_pl_cyc > telem_.ctx_sw_max_pl_cyc) {
        telem_.ctx_sw_max_pl_cyc = dur_pl_cyc;
    }
    if (hooks_.prof_mmio != nullptr) {
        const uint32_t prof_cpu = (core_id_ == 0U) ? NEXUS_CPU_PROF_R5F0 : NEXUS_CPU_PROF_R5F1;
        nexus_mmio_w32(hooks_.prof_mmio, NEXUS_CPU_CTX_SW_CYCLES(prof_cpu), dur_pl_cyc);
    }
}

bool R5DynamicRouterNode::has_pending_work() const noexcept {
    if (local_q_.size() > 0U) return true;
    if (ocm_stress_active_ || r5_tx_gen_active_) return true;
    if (hooks_.link_a53 != nullptr) {
        if (hooks_.link_a53->hdr.host_cmd_seq != last_cmd_seq_) return true;
        if (hooks_.link_a53->tx.avail.idx != a53_rx_last_) return true;
    }
    if (hooks_.link_peer != nullptr) {
        const NexusVringChannel32* vc = (core_id_ != 0U) ? &hooks_.link_peer->tx : &hooks_.link_peer->rx;
        if (vc->avail.idx != peer_rx_last_) return true;
    }
    return false;
}

void R5DynamicRouterNode::poll_control() noexcept {
    if (hooks_.link_a53 == nullptr) return;
    NexusLinkShmHeader* hdr = &hooks_.link_a53->hdr;
    const uint32_t cmd_seq = hdr->host_cmd_seq;
    if (cmd_seq == last_cmd_seq_) return;

    const uint32_t cmd_flags = hdr->host_cmd_flags;

    // Controlled silent-halt crash injection for real dead-R5F failover testing
    if ((cmd_flags & NEXUS_CMD_FLAG_HALT_CRASH) != 0U) {
        last_cmd_seq_ = cmd_seq;
        halt_requested_ = true;
        return;
    }

    // 2PC Abort: discard staged table without touching active_tbl_ (prevents split-brain!)
    if ((cmd_flags & NEXUS_CMD_FLAG_ABORT_REQ) != 0U) {
        last_cmd_seq_ = cmd_seq;
        telem_.cmd_flags = cmd_flags;
        has_staged_ = false;
        telem_.ack_epoch = hdr->staged_epoch;
        telem_.ack_status = NEXUS_BARRIER_REJECTED;
        publish_telemetry();
        return;
    }

    // 2PC Phase 2 Commit of an already-staged table (atomic swap without re-reading BRAM table)
    const bool is_prepare = (cmd_flags & NEXUS_CMD_FLAG_PREPARE_REQ) != 0U;
    const bool is_commit  = (cmd_flags & NEXUS_CMD_FLAG_COMMIT_REQ) != 0U;
    if (!is_prepare && is_commit && has_staged_ && staged_tbl_.epoch == hdr->staged_epoch) {
        last_cmd_seq_ = cmd_seq;
        telem_.cmd_flags = cmd_flags;
        active_tbl_ = staged_tbl_;
        has_staged_ = false;
        telem_.active_epoch = active_tbl_.epoch;
        telem_.active_state = active_tbl_.topo_state;
        telem_.ack_epoch = active_tbl_.epoch;
        telem_.ack_status = NEXUS_BARRIER_ACCEPTED;
        if ((cmd_flags & NEXUS_CMD_FLAG_CLEAR_STATS) != 0U) {
            telem_.rx_packets = 0U;
            telem_.tx_packets = 0U;
            telem_.local_hops = 0U;
            telem_.ttl_drops = 0U;
            telem_.queue_drops = 0U;
            vring_tx_drops_ = 0U;
            crc_errors_ = 0U;
            worker_exec_count_ = 0U;
            worker_seen_mask_ = 0U;
            telem_.err_flags = 0U;
            pid_integ_ = 0;
            pid_prev_err_ = 0;
            stats_just_cleared_ = true;
            telem_.ctx_sw_count = 0U;
            telem_.ctx_sw_max_pl_cyc = 0U;
            telem_.queue_hwm_local = 0U;
            telem_.queue_hwm_inter_r5 = 0U;
            telem_.reserved[0] = 0U;
            telem_.reserved[1] = 0U;
            telem_.reserved[2] = 0U;
            owd_rx_count_ = 0U;
            owd_max_cyc_ = 0U;
            local_q_.hwm = 0U;
            local_q_.drops = 0U;
        }
        publish_telemetry();
        return;
    }

    const uint32_t s0 = hdr->table_seqlock;
    if ((s0 & 1U) != 0U) return; // A53 still writing table

    const uint32_t bank = hdr->active_bank & 1U;
    // During 2PC PREPARE, read the EXPLICIT bank specified by A53 (prevents bank-parity mismatch after recovery!)
    const uint32_t read_bank = is_prepare
                                   ? (((cmd_flags & NEXUS_CMD_FLAG_PREPARE_BANK1) != 0U) ? 1U : 0U)
                                   : bank;
    NexusRoutingTablePod candidate{};
    nexus_dev_copy_from32(&candidate, &hdr->table_bank[read_bank], sizeof(candidate));
    nexus_dmb();
    if (s0 != hdr->table_seqlock) return; // Torn read, retry next tick

    last_cmd_seq_ = cmd_seq;
    telem_.cmd_flags = cmd_flags;

    if ((cmd_flags & NEXUS_CMD_FLAG_CLEAR_STATS) != 0U) {
        // Clear stats request without touching openamp_rebuilds or persistent vrings
        telem_.rx_packets = 0U;
        telem_.tx_packets = 0U;
        telem_.local_hops = 0U;
        telem_.ttl_drops = 0U;
        telem_.queue_drops = 0U;
        vring_tx_drops_ = 0U;
        crc_errors_ = 0U;
        worker_exec_count_ = 0U;
        worker_seen_mask_ = 0U;
        telem_.err_flags = 0U;
        pid_integ_ = 0;
        pid_prev_err_ = 0;
        stats_just_cleared_ = true;
        telem_.ctx_sw_count = 0U;
        telem_.ctx_sw_max_pl_cyc = 0U;
        telem_.queue_hwm_local = 0U;
        telem_.queue_hwm_inter_r5 = 0U;
        telem_.reserved[0] = 0U;
        telem_.reserved[1] = 0U;
        telem_.reserved[2] = 0U;
        owd_rx_count_ = 0U;
        owd_max_cyc_ = 0U;
        local_q_.hwm = 0U;
        local_q_.drops = 0U;
    }

    // Autonomous decoupled R5F_0 <-> R5F_1 OCM Link 2 stress burst
    if ((cmd_flags & NEXUS_CMD_FLAG_OCM_STRESS) != 0U && core_id_ == 0U &&
        hooks_.link_peer != nullptr) {
        const uint32_t req_cnt = hdr->host_reserved[0];
        ocm_stress_target_ = (req_cnt > 0U) ? req_cnt : 10000U;
        ocm_stress_sent_ = 0U;
        ocm_stress_done_ = 0U;
        ocm_stress_t0_ = now_pl();
        ocm_stress_active_ = true;
        telem_.reserved[0] = 0U;
        telem_.reserved[1] = 0U;
        telem_.reserved[2] = 0U;
    } else if ((cmd_flags & NEXUS_CMD_FLAG_OCM_STRESS) == 0U) {
        ocm_stress_active_ = false;
    }

    // Autonomous reverse-direction R5F -> A53 BI-FULL generator
    if ((cmd_flags & NEXUS_CMD_FLAG_R5_TX_GEN) != 0U) {
        if (!r5_tx_gen_active_) {
            r5_tx_gen_sent_ = 0U;
        }
        r5_tx_gen_limit_ = hdr->host_reserved[1];
        r5_tx_gen_active_ = true;
    } else {
        r5_tx_gen_active_ = false;
    }

    // Validate routing table before staging (2PC PREPARE) or applying (legacy 1PC)
    if (candidate.topo_state < NEXUS_TOPO_COUNT && candidate.hop_limit <= NEXUS_MAX_TTL) {
        if (is_prepare) {
            // Phase 1: store in staged_tbl_ ONLY — do NOT modify active_tbl_ until COMMIT!
            staged_tbl_ = candidate;
            has_staged_ = true;
            telem_.ack_epoch = candidate.epoch;
            telem_.ack_status = NEXUS_BARRIER_ACCEPTED;
        } else {
            active_tbl_ = candidate;
            has_staged_ = false;
            telem_.active_epoch = candidate.epoch;
            telem_.active_state = candidate.topo_state;
            telem_.ack_epoch = candidate.epoch;
            telem_.ack_status = NEXUS_BARRIER_ACCEPTED;
        }
    } else {
        has_staged_ = false;
        telem_.ack_epoch = candidate.epoch;
        telem_.ack_status = NEXUS_BARRIER_REJECTED;
        telem_.err_flags |= NEXUS_ERR_STAGED_REJECT;
    }
    publish_telemetry();
}

bool R5DynamicRouterNode::send_vring(NexusOpenAmpShm32K* shm, bool use_tx_ring, uint16_t& avail_shadow,
                                     uint32_t src_ept, uint32_t dst_ept,
                                     const NexusRoutedPacketPod& pkt) noexcept {
    if (shm == nullptr) return false;
    NexusVringChannel32* vc = use_tx_ring ? &shm->tx : &shm->rx;
    const uint16_t used_idx = vc->used.idx;
    if (static_cast<uint16_t>(avail_shadow - used_idx) >= NEXUS_VRING_NUM_DESC) {
        ++vring_tx_drops_;
        telem_.err_flags |= NEXUS_ERR_VRING_DROP;
        telem_.queue_drops = local_q_.drops + vring_tx_drops_;
        return false;
    }
    const uint16_t slot = static_cast<uint16_t>(avail_shadow & (NEXUS_VRING_NUM_DESC - 1U));
    uint8_t frame[NEXUS_RPMSG_BUF_SIZE];
    zero_bytes(frame, sizeof(frame));
    NexusRpmsgHdr h{};
    h.src = src_ept;
    h.dst = dst_ept;
    h.len = static_cast<uint16_t>(sizeof(NexusRoutedPacketPod));
    copy_bytes(frame, &h, sizeof(h));
    copy_bytes(frame + sizeof(h), &pkt, sizeof(pkt));
    const size_t nbytes = (sizeof(h) + sizeof(pkt) + 3U) & ~3U;
    nexus_dev_copy_to32(vc->buf[slot], frame, nbytes);
    vc->desc[slot].len = static_cast<uint32_t>(sizeof(h) + sizeof(pkt));
    vc->avail.ring[slot] = slot;
    nexus_dmb();
    ++avail_shadow;
    vc->avail.idx = avail_shadow;
    nexus_dmb();
    ++telem_.tx_packets;
    return true;
}

bool R5DynamicRouterNode::recv_vring(NexusOpenAmpShm32K* shm, bool use_tx_ring, uint16_t& last_avail,
                                     NexusRoutedPacketPod& out_pkt) noexcept {
    if (shm == nullptr) return false;
    NexusVringChannel32* vc = use_tx_ring ? &shm->tx : &shm->rx;
    const uint16_t cur_avail = vc->avail.idx;
    if (cur_avail == last_avail) return false;
    nexus_dmb();
    const uint16_t slot = static_cast<uint16_t>(vc->avail.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)] &
                                                (NEXUS_VRING_NUM_DESC - 1U));
    uint8_t frame[NEXUS_RPMSG_BUF_SIZE];
    nexus_dev_copy_from32(frame, vc->buf[slot], sizeof(NexusRpmsgHdr) + sizeof(NexusRoutedPacketPod));
    copy_bytes(&out_pkt, frame + sizeof(NexusRpmsgHdr), sizeof(out_pkt));
    vc->used.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)].id = slot;
    vc->used.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)].len = static_cast<uint32_t>(
        sizeof(NexusRpmsgHdr) + sizeof(NexusRoutedPacketPod));
    nexus_dmb();
    ++last_avail;
    vc->used.idx = last_avail;
    nexus_dmb();
    ++telem_.rx_packets;
    return true;
}

void R5DynamicRouterNode::stamp_hop(NexusRoutedPacketPod& pkt) noexcept {
    if (pkt.hop_count < NEXUS_MAX_HOP_TRACE) {
        pkt.hop_trace[pkt.hop_count] = pkt.cur_node;
    }
    if (pkt.cur_node < 64U) {
        pkt.visited_bitmask |= (1ULL << pkt.cur_node);
    }
    ++pkt.hop_count;

    telem_.last_hop_trace_lo = static_cast<uint32_t>(pkt.hop_trace[0]) |
                               (static_cast<uint32_t>(pkt.hop_trace[1]) << 8) |
                               (static_cast<uint32_t>(pkt.hop_trace[2]) << 16) |
                               (static_cast<uint32_t>(pkt.hop_trace[3]) << 24);
    telem_.last_hop_trace_hi = static_cast<uint32_t>(pkt.hop_trace[4]) |
                               (static_cast<uint32_t>(pkt.hop_trace[5]) << 8) |
                               (static_cast<uint32_t>(pkt.hop_trace[6]) << 16) |
                               (static_cast<uint32_t>(pkt.hop_trace[7]) << 24);
    telem_.last_visited_lo = static_cast<uint32_t>(pkt.visited_bitmask & 0xFFFFFFFFULL);
    telem_.last_visited_hi = static_cast<uint32_t>(pkt.visited_bitmask >> 32);
}

bool R5DynamicRouterNode::forward_packet(NexusRoutedPacketPod& pkt, bool came_from_peer_r5) noexcept {
    const uint64_t t_entry = now_pl();
    const uint32_t my_ept = (core_id_ == 0U) ? NEXUS_RPMSG_EPT_ROUTER_R5F0 : NEXUS_RPMSG_EPT_ROUTER_R5F1;
    const uint32_t peer_ept = (core_id_ == 0U) ? NEXUS_RPMSG_EPT_ROUTER_R5F1 : NEXUS_RPMSG_EPT_ROUTER_R5F0;

    // Fast path: Decoupled R5F_0 <-> R5F_1 OCM Link 2 stress burst (bypasses A53 completely)
    if ((pkt.flags & NEXUS_PKT_FLAG_OCM_STRESS) != 0U && came_from_peer_r5) {
        if (core_id_ == 1U) {
            pkt.flags |= NEXUS_PKT_FLAG_ECHO_ACK;
            pkt.cur_node = 32U;
            ++telem_.local_hops;
            send_vring(hooks_.link_peer, false, peer_tx_avail_, my_ept, peer_ept, pkt);
            if (hooks_.kick_peer_r5_fn != nullptr) hooks_.kick_peer_r5_fn();
        } else if (ocm_stress_active_ && ((pkt.flags & NEXUS_PKT_FLAG_ECHO_ACK) != 0U)) {
            ++ocm_stress_done_;
            if (hooks_.prof_mmio != nullptr && pkt.t_inject_pl > 0ULL && t_entry >= pkt.t_inject_pl) {
                nexus_mmio_w32(hooks_.prof_mmio, NEXUS_PROBE_PUSH_CYCLES(NEXUS_PROBE_RTT_E2E_TOPO),
                               static_cast<uint32_t>(t_entry - pkt.t_inject_pl));
            }
            if (ocm_stress_done_ >= ocm_stress_target_) {
                ocm_stress_active_ = false;
                telem_.reserved[0] = ocm_stress_done_;
                telem_.reserved[1] = (t_entry >= ocm_stress_t0_)
                    ? static_cast<uint32_t>(t_entry - ocm_stress_t0_) : 0U;
                telem_.reserved[2] = NEXUS_OCM_STRESS_DONE_MAGIC;
                publish_telemetry();
            }
        }
        return true;
    }

    // Optional end-to-end CRC-32C integrity verification BEFORE mutating ttl/hop fields
    if ((pkt.flags & NEXUS_PKT_FLAG_CRC32C) != 0U) {
        const uint32_t expected_crc = nexus_crc32c(&pkt, offsetof(NexusRoutedPacketPod, checksum));
        if (expected_crc != pkt.checksum) {
            ++crc_errors_;
            telem_.err_flags |= NEXUS_ERR_CRC_MISMATCH;
            return false;
        }
    }

    if (pkt.ttl == 0U) {
        ++telem_.ttl_drops;
        return false;
    }
    --pkt.ttl;

    // Optional deterministic fixed-point PID control step (Q16.16 error -> Q16.16 actuator u)
    if ((pkt.flags & NEXUS_PKT_FLAG_CTRL_LOOP) != 0U) {
        const int32_t err = static_cast<int32_t>(pkt.payload_word);
        pid_integ_ += err;
        const int32_t kMaxInteg = 65536 * 16;
        if (pid_integ_ > kMaxInteg) pid_integ_ = kMaxInteg;
        if (pid_integ_ < -kMaxInteg) pid_integ_ = -kMaxInteg;
        const int32_t deriv = err - pid_prev_err_;
        pid_prev_err_ = err;
        // Kp = 1.5 (384/256), Ki = 0.125 (32/256), Kd = 0.25 (64/256)
        const int64_t u_q8 = static_cast<int64_t>(err) * 384LL +
                             static_cast<int64_t>(pid_integ_) * 32LL +
                             static_cast<int64_t>(deriv) * 64LL;
        pkt.payload_word = static_cast<uint32_t>(static_cast<int32_t>(u_q8 >> 8));
    }

    // Optional Bulk Payload (64 B..4 KiB) word-wise BRAM copy + checksum inside ns_dir
    if ((pkt.flags & NEXUS_PKT_FLAG_BULK_4K) != 0U && hooks_.link_a53 != nullptr) {
        uint32_t len = pkt.payload_word;
        if (len < 64U || len > NEXUS_BULK_MAX_BYTES) len = NEXUS_BULK_MAX_BYTES;
        len &= ~3U;
        const uint32_t words = len >> 2;
        volatile const uint32_t* src_w = reinterpret_cast<volatile const uint32_t*>(
            hooks_.link_a53->ns_dir + NEXUS_BULK_TX_OFF);
        volatile uint32_t* dst_w = reinterpret_cast<volatile uint32_t*>(
            hooks_.link_a53->ns_dir + NEXUS_BULK_RX_OFF);
        uint32_t acc = 0x811C9DC5U;
        for (uint32_t i = 0U; i < words; ++i) {
            const uint32_t w = src_w[i];
            dst_w[i] = w;
            acc = (acc * 1664525U) ^ w;
        }
        nexus_dmb();
        pkt.checksum = acc;
    }

    // Optional deterministic per-hop MAC work for scaling/load sweeps
    if ((pkt.flags & NEXUS_PKT_FLAG_BULK_4K) == 0U && pkt.compute_iters > 0U) {
        uint32_t acc = pkt.payload_word ^ 0x9E3779B9U;
        for (uint32_t i = 0U; i < pkt.compute_iters; ++i) {
            acc = (acc * 1664525U) + 1013904223U;
        }
        pkt.payload_word = acc;
    }

    // Fast path: UNI-SIMPLEX one-way latency measurement (no return echo packet)
    if ((pkt.flags & NEXUS_PKT_FLAG_UNI_SIMPLEX) != 0U &&
        (pkt.flags & NEXUS_PKT_FLAG_BITMASK_MCAST) == 0U &&
        !came_from_peer_r5) {
        stamp_hop(pkt);
        ++telem_.local_hops;
        ++owd_rx_count_;
        if (t_entry >= pkt.t_inject_pl && pkt.t_inject_pl > 0ULL) {
            const uint32_t owd = static_cast<uint32_t>(t_entry - pkt.t_inject_pl);
            if (owd > owd_max_cyc_) owd_max_cyc_ = owd;
            telem_.reserved[0] = owd;
            telem_.reserved[1] = owd_rx_count_;
            telem_.reserved[2] = owd_max_cyc_;
            if (hooks_.prof_mmio != nullptr) {
                const uint32_t pid = (core_id_ == 0U) ? NEXUS_PROBE_RTT_A53_R5F0 : NEXUS_PROBE_RTT_A53_R5F1;
                nexus_mmio_w32(hooks_.prof_mmio, NEXUS_PROBE_PUSH_CYCLES(pid), owd);
            }
        }
        return true;
    }

    // Mode 1: 64-bit Bitmask Multicast Fan-Out
    if ((pkt.flags & NEXUS_PKT_FLAG_BITMASK_MCAST) != 0U) {
        uint64_t eff = pkt.dst_bitmask & active_tbl_.active_node_mask & ~active_tbl_.fault_node_mask;
        uint64_t local_bits = eff & my_dom_mask_;
        while (local_bits != 0ULL) {
            const uint8_t nid = nexus_ctz64(local_bits);
            pkt.cur_node = nid;
            stamp_hop(pkt);
            ++telem_.local_hops;
            local_bits &= (local_bits - 1ULL);
        }
        const uint64_t rem = eff & ~my_dom_mask_;
        pkt.dst_bitmask = rem;

        const uint64_t peer_mask = (core_id_ == 0U) ? NEXUS_MASK_R5F1 : NEXUS_MASK_R5F0;
        const uint64_t to_peer = rem & peer_mask;
        const uint64_t to_a53 = rem & NEXUS_MASK_A53;

        if (to_peer != 0ULL && hooks_.link_peer != nullptr) {
            NexusRoutedPacketPod fwd = pkt;
            fwd.dst_bitmask = to_peer;
            fwd.cur_node = nexus_ctz64(to_peer);
            finalize_pkt_crc(fwd);
            send_vring(hooks_.link_peer, (core_id_ == 0U), peer_tx_avail_, my_ept, peer_ept, fwd);
            if (hooks_.kick_peer_r5_fn != nullptr) hooks_.kick_peer_r5_fn();
        }
        if (to_a53 != 0ULL || to_peer == 0ULL) {
            NexusRoutedPacketPod ack = pkt;
            ack.dst_bitmask = to_a53;
            ack.flags |= (to_a53 == 0ULL) ? NEXUS_PKT_FLAG_ECHO_ACK : 0U;
            ack.cur_node = (to_a53 != 0ULL) ? nexus_ctz64(to_a53) : pkt.src_node;
            finalize_pkt_crc(ack);
            send_vring(hooks_.link_a53, false, a53_tx_avail_, my_ept, NEXUS_RPMSG_EPT_ROUTER_A53, ack);
            if (hooks_.kick_a53_fn != nullptr) hooks_.kick_a53_fn();
        }
    } else {
        // Mode 2: Local Routing Table with Fault-Bypass Failover
        stamp_hop(pkt);
        const uint8_t cur = (pkt.cur_node < NEXUS_MAX_NODES) ? pkt.cur_node : 0U;
        const NexusRouteEntry& e = active_tbl_.entries[cur];
        uint8_t next = e.primary_next;
        if (next < NEXUS_MAX_NODES && ((active_tbl_.fault_node_mask & (1ULL << next)) != 0ULL)) {
            next = e.backup_next;
        }
        if (next >= NEXUS_MAX_NODES || next == cur || next == NEXUS_NODE_SINK ||
            ((active_tbl_.fault_node_mask & (1ULL << next)) != 0ULL)) {
            pkt.cur_node = pkt.src_node;
            pkt.flags |= NEXUS_PKT_FLAG_ECHO_ACK;
            finalize_pkt_crc(pkt);
            send_vring(hooks_.link_a53, false, a53_tx_avail_, my_ept, NEXUS_RPMSG_EPT_ROUTER_A53, pkt);
            if (hooks_.kick_a53_fn != nullptr) hooks_.kick_a53_fn();
        } else {
            const uint8_t ndom = nexus_domain_of(next);
            pkt.cur_node = next;
            if (ndom == my_domain_) {
                ++telem_.local_hops;
                finalize_pkt_crc(pkt);
                local_q_.push(pkt);
            } else if (ndom == NEXUS_DOM_A53) {
                finalize_pkt_crc(pkt);
                send_vring(hooks_.link_a53, false, a53_tx_avail_, my_ept, NEXUS_RPMSG_EPT_ROUTER_A53, pkt);
                if (hooks_.kick_a53_fn != nullptr) hooks_.kick_a53_fn();
            } else if (hooks_.link_peer != nullptr) {
                finalize_pkt_crc(pkt);
                send_vring(hooks_.link_peer, (core_id_ == 0U), peer_tx_avail_, my_ept, peer_ept, pkt);
                if (hooks_.kick_peer_r5_fn != nullptr) hooks_.kick_peer_r5_fn();
            } else {
                // Fallback via A53 hub if inter-R5 link absent
                finalize_pkt_crc(pkt);
                send_vring(hooks_.link_a53, false, a53_tx_avail_, my_ept, NEXUS_RPMSG_EPT_ROUTER_A53, pkt);
                if (hooks_.kick_a53_fn != nullptr) hooks_.kick_a53_fn();
            }
        }
    }

    if (hooks_.prof_mmio != nullptr && t_entry > 0ULL) {
        const uint64_t t_exit = now_pl();
        if (t_exit >= t_entry) {
            nexus_mmio_w32(hooks_.prof_mmio, NEXUS_PROBE_PUSH_CYCLES(NEXUS_PROBE_HOP_PROCESS),
                           static_cast<uint32_t>(t_exit - t_entry));
        }
    }
    return true;
}

void R5DynamicRouterNode::prof_update_queues() noexcept {
    if (local_q_.hwm > telem_.queue_hwm_local) telem_.queue_hwm_local = local_q_.hwm;
    if (hooks_.link_peer != nullptr) {
        const NexusVringChannel32* vc = (core_id_ == 0U) ? &hooks_.link_peer->tx : &hooks_.link_peer->rx;
        const uint32_t d = static_cast<uint16_t>(vc->avail.idx - vc->used.idx);
        if (d > telem_.queue_hwm_inter_r5) telem_.queue_hwm_inter_r5 = d;
        if (hooks_.prof_mmio != nullptr) {
            const uint32_t qid = (core_id_ == 0U) ? NEXUS_Q_R5F0_TO_R5F1 : NEXUS_Q_R5F1_TO_R5F0;
            nexus_mmio_w32(hooks_.prof_mmio, NEXUS_Q_DEPTH_WRITE(qid), (d & 0xFFFFU) | (NEXUS_VRING_NUM_DESC << 16));
        }
    }
    if (hooks_.prof_mmio != nullptr) {
        const uint32_t lqid = (core_id_ == 0U) ? NEXUS_Q_R5F0_LOCAL_POOL : NEXUS_Q_R5F1_LOCAL_POOL;
        nexus_mmio_w32(hooks_.prof_mmio, NEXUS_Q_DEPTH_WRITE(lqid),
                       (local_q_.size() & 0xFFFFU) | (LocalPktRing::kCap << 16));
    }
}

uint32_t R5DynamicRouterNode::step_router(uint32_t budget) noexcept {
    ++telem_.heartbeat;
    ++step_calls_;
    poll_control();

    uint32_t handled = 0U;
    NexusRoutedPacketPod pkt{};

    // 1. Drain local internal hops first (lowest latency)
    while (handled < budget && local_q_.pop(pkt)) {
        forward_packet(pkt, false);
        ++handled;
    }
    // 2. Drain direct Inter-R5 OpenAMP channel (OCM Link 2), flushing local internal hops immediately
    while (handled < budget && hooks_.link_peer != nullptr &&
           recv_vring(hooks_.link_peer, (core_id_ != 0U), peer_rx_last_, pkt)) {
        forward_packet(pkt, true);
        ++handled;
        while (handled < budget && local_q_.pop(pkt)) {
            forward_packet(pkt, false);
            ++handled;
        }
    }
    // 3. Drain A53 OpenAMP channel (BRAM_CH0 / BRAM_CH1), flushing local internal hops immediately
    while (handled < budget && hooks_.link_a53 != nullptr &&
           recv_vring(hooks_.link_a53, true, a53_rx_last_, pkt)) {
        forward_packet(pkt, false);
        ++handled;
        while (handled < budget && local_q_.pop(pkt)) {
            forward_packet(pkt, false);
            ++handled;
        }
    }

    // 4. Autonomous decoupled R5F_0 -> R5F_1 OCM Link 2 burst injection
    if (ocm_stress_active_ && core_id_ == 0U && hooks_.link_peer != nullptr) {
        uint32_t burst = 0U;
        while (burst < 8U && ocm_stress_sent_ < ocm_stress_target_ &&
               static_cast<uint16_t>(peer_tx_avail_ - hooks_.link_peer->tx.used.idx) < 24U) {
            NexusRoutedPacketPod sp{};
            sp.t_inject_pl = now_pl();
            sp.pkt_seq = ocm_stress_sent_;
            sp.topo_epoch = active_tbl_.epoch;
            sp.flags = NEXUS_PKT_FLAG_OCM_STRESS;
            sp.src_node = 32U;
            sp.cur_node = 48U;
            sp.ttl = 4U;
            if (!send_vring(hooks_.link_peer, true, peer_tx_avail_,
                            NEXUS_RPMSG_EPT_ROUTER_R5F0, NEXUS_RPMSG_EPT_ROUTER_R5F1, sp)) {
                break;
            }
            if (hooks_.kick_peer_r5_fn != nullptr) hooks_.kick_peer_r5_fn();
            ++ocm_stress_sent_;
            ++burst;
            ++handled;
        }
    }

    // 5. Autonomous reverse-direction R5F -> A53 BI-FULL generator
    if (r5_tx_gen_active_ && hooks_.link_a53 != nullptr) {
        const uint32_t my_ept = (core_id_ == 0U) ? NEXUS_RPMSG_EPT_ROUTER_R5F0 : NEXUS_RPMSG_EPT_ROUTER_R5F1;
        uint32_t gen = 0U;
        while (gen < 4U &&
               (r5_tx_gen_limit_ == 0U || r5_tx_gen_sent_ < r5_tx_gen_limit_) &&
               static_cast<uint16_t>(a53_tx_avail_ - hooks_.link_a53->rx.used.idx) < 20U) {
            NexusRoutedPacketPod gp{};
            gp.t_inject_pl = now_pl();
            gp.pkt_seq = ++r5_tx_gen_seq_;
            gp.topo_epoch = active_tbl_.epoch;
            gp.flags = NEXUS_PKT_FLAG_FULL_DUPLEX | NEXUS_PKT_FLAG_UNI_SIMPLEX;
            gp.src_node = (core_id_ == 0U) ? 32U : 48U;
            gp.cur_node = 0U;
            gp.ttl = 4U;
            if (!send_vring(hooks_.link_a53, false, a53_tx_avail_,
                            my_ept, NEXUS_RPMSG_EPT_ROUTER_A53, gp)) {
                break;
            }
            if (hooks_.kick_a53_fn != nullptr) hooks_.kick_a53_fn();
            ++r5_tx_gen_sent_;
            ++gen;
            ++handled;
        }
    }

    prof_update_queues();
    if (handled > 0U || (telem_.cmd_flags & NEXUS_CMD_FLAG_IRQ_MODE) != 0U || (step_calls_ & 63U) == 0U) {
        publish_telemetry();
    }
    return handled;
}

void R5DynamicRouterNode::publish_telemetry() noexcept {
    if (hooks_.link_a53 == nullptr) return;
    if (local_q_.drops > 0U) telem_.err_flags |= NEXUS_ERR_LOCAL_Q_DROP;
    if (vring_tx_drops_ > 0U) telem_.err_flags |= NEXUS_ERR_VRING_DROP;
    telem_.queue_drops = local_q_.drops + vring_tx_drops_;
    telem_.queue_hwm_local = local_q_.hwm;
    if (!ocm_stress_active_ && owd_rx_count_ == 0U && telem_.reserved[2] != NEXUS_OCM_STRESS_DONE_MAGIC) {
        telem_.reserved[0] = worker_exec_count_;
        telem_.reserved[1] = worker_seen_mask_;
        telem_.reserved[2] = crc_errors_;
    }
    const uint32_t s = ++telem_seq_;
    hooks_.link_a53->hdr.telem_seqlock = (s << 1) | 1U;
    nexus_dmb();
    nexus_dev_copy_to32(&hooks_.link_a53->hdr.telem, &telem_, sizeof(telem_));
    nexus_dmb();
    hooks_.link_a53->hdr.telem_seqlock = (s << 1) + 2U;
    nexus_dmb();
}

} // namespace nexus::r5
