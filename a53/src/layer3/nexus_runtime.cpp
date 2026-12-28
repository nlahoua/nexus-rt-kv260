// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "nexus_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <thread>

#include "nexus_crc32c.h"

namespace nexus::rt {

static hw::HwProfiler* g_sil_prof_cb = nullptr;
static uint64_t sil_read_pl_ticks_trampoline() {
    return (g_sil_prof_cb != nullptr) ? g_sil_prof_cb->read_time_5ns() : 0ULL;
}

bool NexusRuntime::init(bool try_silicon_hw) noexcept {
    shutdown();
    const bool prof_sil = prof_.open(try_silicon_hw) && prof_.is_silicon();
    const bool fab_sil = fabric_.init(try_silicon_hw);
    is_silicon_ = prof_sil && fab_sil;

    prof_.global_clear(NEXUS_GCLR_ALL);
    // Unclipped 64-bin LUTRAM histograms: bin_shift=10 -> 5.12 us/bin (0..327.68 us)
    prof_.configure_probe(NEXUS_PROBE_RTT_A53_R5F0, 10U, 40000U);   // 200 us deadline
    prof_.configure_probe(NEXUS_PROBE_RTT_A53_R5F1, 10U, 40000U);
    prof_.configure_probe(NEXUS_PROBE_RTT_E2E_TOPO, 10U, 60000U);   // 300 us deadline
    prof_.configure_probe(NEXUS_PROBE_HOP_PROCESS, 4U, 2000U);      // 80 ns/bin (0..5.12 us), 10 us deadline

    peer_alive_ = {{ true, true }};
    sil_halted_ = {{ false, false }};
    peer_ping_sent_ = {{ false, false }};
    peer_last_hb_ = {{ 0U, 0U }};
    peer_last_hb_pl_ = {{ 0U, 0U }};
    stale_epoch_drops_ = 0U;
    min_valid_epoch_ = 0U;
    a53_crc_errors_ = 0U;
    last_commit_confirmed_ = true;
    last_detect_ns_ = 0U;
    last_failover_switch_ns_ = 0U;
    last_r5f_skew_ns_ = 0U;
    drain_rr_start_ = 0U;

    gateway_ = std::make_unique<OpenAmpGateway>(fabric_, prof_);
    fsm_.init_standby();

    for (std::uint32_t i = 0U; i < NEXUS_MAX_A53_NODES; ++i) {
        a53_nodes_[i] = std::make_unique<A53LogicalNode>(static_cast<std::uint8_t>(i));
        a53_nodes_[i]->init();
        a53_nodes_[i]->set_routing_table(&fsm_.active_table());
    }

    if (is_silicon_) {
        NexusR5TelemetryPod t0{}, t1{};
        gateway_->read_r5f_telemetry(0U, t0);
        gateway_->read_r5f_telemetry(1U, t1);
        const auto* h0 = &fabric_.link(0U).raw_shm()->hdr;
        const std::uint32_t staged_ep = h0->staged_epoch;
        const std::uint32_t max_ep = std::max(std::max(t0.ack_epoch, t1.ack_epoch), staged_ep);
        fsm_.sync_from_hw(max_ep, h0->active_bank);
    } else {
        g_sil_prof_cb = &prof_;
        for (std::uint32_t c = 0U; c < 2U; ++c) {
            r5::R5RouterHooks hk{};
            hk.link_a53 = fabric_.link(c).raw_shm();
            hk.link_peer = fabric_.link(2U).raw_shm();
            hk.read_pl_ticks_fn = &sil_read_pl_ticks_trampoline;
            sil_r5_[c].init(c, 0U, hk);
            sil_r5_[c].set_footprint(24576U, 1024U, 4U);
        }
    }

    const auto star_tbl = fsm_.build_table(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 3U, 0ULL, 0ULL);
    switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 3U, 0ULL, 0ULL, true);
    (void)star_tbl;
    sys_telem_ = sys_probes_.sample();
    return is_silicon_;
}

void NexusRuntime::shutdown() noexcept {
    gateway_.reset();
    fabric_.shutdown();
    prof_.close();
    is_silicon_ = false;
    g_sil_prof_cb = nullptr;
}

std::uint32_t NexusRuntime::openamp_rebuilds() const noexcept {
    return fabric_.channel_rebuild_count() + r5_telem_[0].openamp_rebuilds + r5_telem_[1].openamp_rebuilds;
}

bool NexusRuntime::switch_topology(NexusTopoState state,
                                   std::uint32_t node_count,
                                   std::uint32_t hop_count,
                                   std::uint64_t custom_bitmask,
                                   std::uint64_t fault_mask,
                                   bool clear_stats,
                                   std::uint8_t alive_peer_mask) noexcept {
    if (state == NEXUS_TOPO_FAILOVER_BYPASS && fault_mask == 0ULL) {
        // Default failover fault: knock out R5F_0 entry node 32 so traffic bypasses directly A53->R5F_1
        fault_mask = NEXUS_MASK_R5F0;
    }
    // Auto-exclude already-detected dead peer when explicitly failing over to it
    std::uint8_t req_mask = alive_peer_mask & 0x3U;
    if (fault_mask == NEXUS_MASK_R5F0 && !peer_alive_[0]) req_mask &= ~1U;
    if (fault_mask == NEXUS_MASK_R5F1 && !peer_alive_[1]) req_mask &= ~2U;

    const auto tbl = fsm_.build_table(state, node_count, hop_count, custom_bitmask, fault_mask);
    const std::uint64_t now_pl = prof_.read_time_5ns();
    if (!fsm_.begin_transition(state, tbl, now_pl, barrier_timeout_ticks_, req_mask)) {
        return false;
    }

    const std::uint32_t cur_bank = fsm_.active_bank();
    const std::uint32_t next_bank = (cur_bank ^ 1U) & 1U;
    std::uint32_t cmd_flags = NEXUS_CMD_FLAG_INTER_R5_EN;
    if (active_irq_mode_) {
        cmd_flags |= NEXUS_CMD_FLAG_IRQ_MODE;
    }
    if (clear_stats) {
        cmd_flags |= NEXUS_CMD_FLAG_CLEAR_STATS;
        drain_quiescent(1000U);
        prof_.global_clear(NEXUS_GCLR_ALL);
        total_completed_ = 0U;
        total_dropped_ = 0U;
        stale_epoch_drops_ = 0U;
    }

    // Capture pre-switch active epoch BEFORE poll_barrier commits active_tbl_!
    const std::uint32_t pre_active_ep = fsm_.active_table().epoch;

    // 2PC Phase 1: PREPARE on required (alive) peers without flipping active_bank!
    const std::uint32_t target_ep = fsm_.staged_table().epoch;
    if (req_mask != 0U) {
        gateway_->prepare_table(fsm_.staged_table(), next_bank, cmd_flags, req_mask);
    }

    // Poll Phase 1 ACKs with tight spin for first 2 ms (no artificial 50 us quantization!)
    const std::uint64_t spin_until = now_pl + 400000ULL; // 2 ms @ 200 MHz
    const std::uint64_t dl = now_pl + barrier_timeout_ticks_;
    std::uint64_t t_ack0 = 0ULL, t_ack1 = 0ULL;
    for (;;) {
        if (!is_silicon_) {
            if (!sil_halted_[0] && (req_mask & 1U) != 0U) sil_r5_[0].poll_control();
            if (!sil_halted_[1] && (req_mask & 2U) != 0U) sil_r5_[1].poll_control();
            prof_.advance_sil_ticks(10ULL);
        }
        NexusR5TelemetryPod t0{}, t1{};
        gateway_->read_r5f_telemetry(0U, t0);
        gateway_->read_r5f_telemetry(1U, t1);
        r5_telem_[0] = t0;
        r5_telem_[1] = t1;
        const std::uint64_t tnow = prof_.read_time_5ns();
        if (t_ack0 == 0ULL && t0.ack_epoch == target_ep && t0.ack_status != NEXUS_BARRIER_IDLE) t_ack0 = tnow;
        if (t_ack1 == 0ULL && t1.ack_epoch == target_ep && t1.ack_status != NEXUS_BARRIER_IDLE) t_ack1 = tnow;

        const std::uint32_t res = fsm_.poll_barrier(t0.ack_epoch, t0.ack_status,
                                                    t1.ack_epoch, t1.ack_status, tnow);
        if (res == NEXUS_BARRIER_ACCEPTED) {
            if (t_ack0 > 0ULL && t_ack1 > 0ULL) {
                last_r5f_skew_ns_ = ((t_ack0 >= t_ack1) ? (t_ack0 - t_ack1) : (t_ack1 - t_ack0)) * 5ULL;
            } else {
                last_r5f_skew_ns_ = 0ULL;
            }
            // 2PC Phase 2: COMMIT atomically on all required (alive) peers & REQUIRE confirmation!
            bool commit_confirmed = (req_mask == 0U);
            bool ok0 = ((req_mask & 1U) == 0U);
            bool ok1 = ((req_mask & 2U) == 0U);
            if (req_mask != 0U) {
                gateway_->commit_prepared_table(next_bank, target_ep, cmd_flags, req_mask);
                const std::uint64_t c_dl = tnow + 400000ULL; // 2 ms max spin
                while (prof_.read_time_5ns() < c_dl) {
                    if (!is_silicon_) {
                        if (!sil_halted_[0] && (req_mask & 1U) != 0U) sil_r5_[0].poll_control();
                        if (!sil_halted_[1] && (req_mask & 2U) != 0U) sil_r5_[1].poll_control();
                        prof_.advance_sil_ticks(5ULL);
                    }
                    gateway_->read_r5f_telemetry(0U, r5_telem_[0]);
                    gateway_->read_r5f_telemetry(1U, r5_telem_[1]);
                    ok0 = ((req_mask & 1U) == 0U) || (r5_telem_[0].active_epoch == target_ep);
                    ok1 = ((req_mask & 2U) == 0U) || (r5_telem_[1].active_epoch == target_ep);
                    if (ok0 && ok1) {
                        commit_confirmed = true;
                        break;
                    }
                }
            }
            last_commit_confirmed_ = commit_confirmed;
            if (!commit_confirmed) {
                if (!ok0) peer_alive_[0] = false;
                if (!ok1) peer_alive_[1] = false;
                // Keep A53 routing table updated only on confirmed commit; report failure honestly!
                return false;
            }
            // Live hot-switch (clear_stats=false) keeps pre_active_ep valid so in-flight packets survive!
            min_valid_epoch_ = clear_stats ? fsm_.active_table().epoch : pre_active_ep;
            for (auto& n : a53_nodes_) n->set_routing_table(&fsm_.active_table());
            prof_.set_topo_hw_state(static_cast<std::uint8_t>(fsm_.current_state()),
                                    static_cast<std::uint16_t>(fsm_.current_epoch() & 0xFFFFU),
                                    static_cast<std::uint8_t>(fsm_.active_table().active_node_count));
            return true;
        }
        if (res == NEXUS_BARRIER_REJECTED || res == NEXUS_BARRIER_TIMEOUT || tnow >= dl) {
            // 2PC ABORT: tell every alive peer in req_mask to discard staged_tbl_ and keep old active_tbl_!
            if (req_mask != 0U) {
                gateway_->abort_prepared_table(cur_bank, target_ep, cmd_flags & ~NEXUS_CMD_FLAG_CLEAR_STATS, req_mask);
                if (!is_silicon_) {
                    if (!sil_halted_[0] && (req_mask & 1U) != 0U) sil_r5_[0].poll_control();
                    if (!sil_halted_[1] && (req_mask & 2U) != 0U) sil_r5_[1].poll_control();
                } else {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                }
                gateway_->read_r5f_telemetry(0U, r5_telem_[0]);
                gateway_->read_r5f_telemetry(1U, r5_telem_[1]);
            }
            return false;
        }
        if (is_silicon_ && tnow >= spin_until) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }
}

bool NexusRuntime::check_peer_liveness(std::uint64_t timeout_ns, bool auto_failover) noexcept {
    const std::uint64_t now_pl = prof_.read_time_5ns();
    const std::uint64_t timeout_ticks = timeout_ns / 5ULL;
    const std::uint64_t ping_ticks = timeout_ticks / 2ULL;
    bool triggered_failover = false;

    for (std::uint32_t c = 0U; c < 2U; ++c) {
        NexusR5TelemetryPod tel{};
        const bool read_ok = gateway_->read_r5f_telemetry(c, tel);
        if (read_ok) {
            r5_telem_[c] = tel;
            if (peer_last_hb_pl_[c] == 0ULL) {
                peer_last_hb_[c] = tel.heartbeat;
                peer_last_hb_pl_[c] = now_pl;
                continue;
            }
            if (tel.heartbeat != peer_last_hb_[c]) {
                peer_last_hb_[c] = tel.heartbeat;
                peer_last_hb_pl_[c] = now_pl;
                peer_ping_sent_[c] = false;
                peer_alive_[c] = true;
                continue;
            }
        } else if (peer_last_hb_pl_[c] == 0ULL) {
            // Initialize timer even when telemetry read fails (e.g., stuck odd seqlock on crash!)
            peer_last_hb_pl_[c] = now_pl;
        }
        // Fall through on BOTH stale heartbeat AND torn/failed telemetry read!
        const std::uint64_t idle_ticks = (now_pl >= peer_last_hb_pl_[c]) ? (now_pl - peer_last_hb_pl_[c]) : 0ULL;
        if (peer_alive_[c] && idle_ticks >= ping_ticks && !peer_ping_sent_[c]) {
            gateway_->wake_peer_doorbells(static_cast<std::uint8_t>(1U << c));
            peer_ping_sent_[c] = true;
        }
        if (peer_alive_[c] && idle_ticks >= timeout_ticks) {
            peer_alive_[c] = false;
            last_detect_ns_ = idle_ticks * 5ULL;
            if (auto_failover) {
                const std::uint8_t surviving = static_cast<std::uint8_t>(
                    (peer_alive_[0] ? 1U : 0U) | (peer_alive_[1] ? 2U : 0U));
                std::uint64_t fmask = fsm_.active_table().fault_node_mask;
                fmask |= (c == 0U) ? NEXUS_MASK_R5F0 : NEXUS_MASK_R5F1;
                const std::uint64_t sw0 = prof_.read_time_5ns();
                (void)switch_topology(NEXUS_TOPO_FAILOVER_BYPASS, 16U, 3U, 0ULL, fmask, false, surviving);
                const std::uint64_t sw1 = prof_.read_time_5ns();
                last_failover_switch_ns_ = (sw1 >= sw0) ? ((sw1 - sw0) * 5ULL) : 0ULL;
                triggered_failover = true;
            }
        }
    }
    return triggered_failover;
}

void NexusRuntime::drain_quiescent(std::uint32_t quiet_us) noexcept {
    const std::uint64_t quiet_ticks = static_cast<std::uint64_t>(quiet_us) * 200ULL;
    const std::uint64_t max_dl = prof_.read_time_5ns() + quiet_ticks * 5ULL;
    std::uint64_t last_rx = prof_.read_time_5ns();
    for (;;) {
        if (!is_silicon_) {
            pump_sil_r5f(32U);
            prof_.advance_sil_ticks(200ULL);
        }
        const std::uint32_t d = drain_a53_and_completions(nullptr, false, 8U, nullptr);
        const std::uint64_t now = prof_.read_time_5ns();
        if (d > 0U) {
            last_rx = now;
        }
        if ((now - last_rx) >= quiet_ticks || now >= max_dl) break;
    }
}

void NexusRuntime::pump_sil_r5f(std::uint32_t budget) noexcept {
    if (is_silicon_) return;
    const std::uint32_t h0 = sil_halted_[0] ? 0U : sil_r5_[0].step_router(budget);
    const std::uint32_t h1 = sil_halted_[1] ? 0U : sil_r5_[1].step_router(budget);
    if (sil_ctx_sw_mode_ != 0U) {
        if (h0 > 0U) {
            sil_r5_[0].record_ctx_switch_pl(127U); // ~635 ns FreeRTOS taskYIELD equivalent
            prof_.record_ctx_switch_cycles(NEXUS_CPU_PROF_R5F0, 127U);
        }
        if (h1 > 0U) {
            sil_r5_[1].record_ctx_switch_pl(127U);
            prof_.record_ctx_switch_cycles(NEXUS_CPU_PROF_R5F1, 127U);
        }
    }
    r5_telem_[0] = sil_r5_[0].telemetry();
    r5_telem_[1] = sil_r5_[1].telemetry();
}

std::uint32_t NexusRuntime::drain_a53_and_completions(NexusRoutedPacketPod* last_done,
                                                      bool filter_epoch,
                                                      std::uint32_t max_per_core,
                                                      std::vector<double>* rtt_out) noexcept {
    std::uint32_t completed = 0U;
    // Compare against the ACTIVE COMMITTED table epoch (NOT fsm_.current_epoch(), which advances on ABORT!)
    const std::uint32_t max_ep = fsm_.active_table().epoch;
    const std::uint32_t min_ep = (min_valid_epoch_ > 0U && min_valid_epoch_ <= max_ep) ? min_valid_epoch_ : max_ep;
    const std::uint32_t start = drain_rr_start_ & 1U;
    drain_rr_start_ ^= 1U; // Alternate starting core each call for strict fair-share!

    for (std::uint32_t i = 0U; i < 2U; ++i) {
        const std::uint32_t c = (start + i) & 1U;
        std::uint32_t pulled = 0U;
        NexusRoutedPacketPod rx{};
        while (pulled < max_per_core && gateway_->poll_from_r5f(c, rx)) {
            ++pulled;
            if ((rx.flags & NEXUS_PKT_FLAG_CRC32C) != 0U) {
                const std::uint32_t exp_crc = nexus_crc32c(&rx, offsetof(NexusRoutedPacketPod, checksum));
                if (exp_crc != rx.checksum) {
                    ++a53_crc_errors_;
                    continue;
                }
            }
            if (filter_epoch && (rx.topo_epoch < min_ep || rx.topo_epoch > max_ep)) {
                ++stale_epoch_drops_;
                continue;
            }
            const std::uint64_t t_now = prof_.read_time_5ns();
            const std::uint32_t rtt_cyc = (t_now >= rx.t_inject_pl)
                                              ? static_cast<std::uint32_t>(t_now - rx.t_inject_pl)
                                              : 0U;
            if ((rx.flags & NEXUS_PKT_FLAG_ECHO_ACK) != 0U) {
                prof_.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, rtt_cyc);
                prof_.push_probe_cycles(c == 0U ? NEXUS_PROBE_RTT_A53_R5F0 : NEXUS_PROBE_RTT_A53_R5F1, rtt_cyc);
                if (rtt_out != nullptr) rtt_out->push_back(static_cast<double>(rtt_cyc) * NEXUS_PL_TICK_NS);
                last_visited_mask_ = rx.visited_bitmask;
                std::memcpy(last_hop_trace_.data(), rx.hop_trace, NEXUS_MAX_HOP_TRACE);
                ++total_completed_;
                ++completed;
                if (last_done != nullptr) *last_done = rx;
            } else {
                const std::uint8_t dom = nexus_domain_of(rx.cur_node);
                if (dom == NEXUS_DOM_A53) {
                    if (rx.hop_count < NEXUS_MAX_HOP_TRACE) rx.hop_trace[rx.hop_count] = rx.cur_node;
                    rx.visited_bitmask |= (1ULL << rx.cur_node);
                    ++rx.hop_count;
                    if ((rx.flags & NEXUS_PKT_FLAG_BITMASK_MCAST) != 0U) {
                        const std::uint64_t local_bits = rx.dst_bitmask & NEXUS_MASK_A53 & ~fsm_.active_table().fault_node_mask;
                        rx.visited_bitmask |= local_bits;
                        rx.dst_bitmask &= ~NEXUS_MASK_A53;
                        if (rx.dst_bitmask == 0ULL) {
                            prof_.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, rtt_cyc);
                            if (rtt_out != nullptr) rtt_out->push_back(static_cast<double>(rtt_cyc) * NEXUS_PL_TICK_NS);
                            last_visited_mask_ = rx.visited_bitmask;
                            std::memcpy(last_hop_trace_.data(), rx.hop_trace, NEXUS_MAX_HOP_TRACE);
                            ++total_completed_;
                            ++completed;
                            if (last_done != nullptr) *last_done = rx;
                        } else {
                            const std::uint8_t ndom = (rx.dst_bitmask & NEXUS_MASK_R5F0) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1;
                            gateway_->send_to_domain(ndom, rx);
                        }
                    } else {
                        prof_.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, rtt_cyc);
                        if (rtt_out != nullptr) rtt_out->push_back(static_cast<double>(rtt_cyc) * NEXUS_PL_TICK_NS);
                        last_visited_mask_ = rx.visited_bitmask;
                        std::memcpy(last_hop_trace_.data(), rx.hop_trace, NEXUS_MAX_HOP_TRACE);
                        ++total_completed_;
                        ++completed;
                        if (last_done != nullptr) *last_done = rx;
                    }
                } else {
                    gateway_->send_to_domain(dom, rx);
                }
            }
        }
    }
    return completed;
}

bool NexusRuntime::run_single_packet(std::uint32_t seq, std::uint64_t custom_bitmask,
                                     std::uint32_t compute_iters, NexusRoutedPacketPod& out_done,
                                     std::uint32_t timeout_us) noexcept {
    const auto& tbl = fsm_.active_table();
    NexusRoutedPacketPod pkt{};
    pkt.t_inject_pl = prof_.read_time_5ns();
    pkt.pkt_seq = seq;
    pkt.topo_epoch = tbl.epoch;
    pkt.payload_word = 0xCAFE0000U ^ seq;
    pkt.src_node = 0U;
    pkt.ttl = static_cast<std::uint8_t>(tbl.hop_limit);
    pkt.hop_count = 1U;
    pkt.hop_trace[0] = 0U;
    pkt.visited_bitmask = 1ULL;
    pkt.compute_iters = compute_iters;

    std::uint8_t dst_dom = NEXUS_DOM_R5F0;
    if (fsm_.current_state() == NEXUS_TOPO_MESH_BITMASK || custom_bitmask != 0ULL) {
        pkt.flags = NEXUS_PKT_FLAG_BITMASK_MCAST;
        pkt.dst_bitmask = (custom_bitmask != 0ULL ? custom_bitmask : tbl.active_node_mask) &
                          ~tbl.fault_node_mask & ~1ULL;
        if (pkt.dst_bitmask == 0ULL) {
            out_done = pkt;
            return true;
        }
        if ((pkt.dst_bitmask & NEXUS_MASK_R5F0) != 0ULL) {
            dst_dom = NEXUS_DOM_R5F0;
            pkt.cur_node = nexus_ctz64(pkt.dst_bitmask & NEXUS_MASK_R5F0);
        } else if ((pkt.dst_bitmask & NEXUS_MASK_R5F1) != 0ULL) {
            dst_dom = NEXUS_DOM_R5F1;
            pkt.cur_node = nexus_ctz64(pkt.dst_bitmask & NEXUS_MASK_R5F1);
        } else {
            pkt.visited_bitmask |= pkt.dst_bitmask;
            last_visited_mask_ = pkt.visited_bitmask;
            std::memcpy(last_hop_trace_.data(), pkt.hop_trace, NEXUS_MAX_HOP_TRACE);
            out_done = pkt;
            ++total_completed_;
            return true;
        }
    } else {
        pkt.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN;
        const auto& e0 = tbl.entries[0];
        std::uint8_t next = e0.primary_next;
        if (next < NEXUS_MAX_NODES && ((tbl.fault_node_mask & (1ULL << next)) != 0ULL)) {
            next = e0.backup_next;
        }
        pkt.cur_node = next;
        dst_dom = nexus_domain_of(next);
    }

    if (!gateway_->send_to_domain(dst_dom, pkt)) {
        ++total_dropped_;
        return false;
    }

    const std::uint64_t deadline = prof_.read_time_5ns() + static_cast<std::uint64_t>(timeout_us) * 200ULL;
    while (prof_.read_time_5ns() < deadline) {
        if (!is_silicon_) {
            pump_sil_r5f(32U);
            prof_.advance_sil_ticks(650ULL); // ~3.25 us baseline SIL RTT hop spacing
        }
        NexusRoutedPacketPod done{};
        if (drain_a53_and_completions(&done) > 0U) {
            out_done = done;
            return true;
        }
    }
    ++total_dropped_;
    return false;
}

void NexusRuntime::daemon_tick(std::uint32_t inject_count, std::uint64_t custom_bitmask,
                               std::uint32_t compute_iters) noexcept {
    prof_.set_cpu_active(NEXUS_CPU_PROF_A53_RT, true);
    for (std::uint32_t i = 0U; i < inject_count; ++i) {
        NexusRoutedPacketPod done{};
        run_single_packet(static_cast<std::uint32_t>(++pkt_seq_), custom_bitmask, compute_iters, done);
    }
    if (is_silicon_) {
        gateway_->read_r5f_telemetry(0U, r5_telem_[0]);
        gateway_->read_r5f_telemetry(1U, r5_telem_[1]);
    }
    gateway_->update_hw_queue_depths();
    prof_.set_cpu_active(NEXUS_CPU_PROF_A53_RT, false);
    sys_telem_ = sys_probes_.sample();
}

SweepPointResult NexusRuntime::run_sweep_point(const SweepConfig& cfg) {
    sil_ctx_sw_mode_ = cfg.r5_freertos_model ? 1U : 0U;
    active_irq_mode_ = cfg.irq_mode;
    gateway_->set_irq_kick_enabled(active_irq_mode_);
    const bool sw_ok = switch_topology(cfg.topo, cfg.node_count, cfg.hop_count, cfg.custom_bitmask, cfg.fault_mask, true);

    const std::uint32_t target_pkts = std::max<std::uint32_t>(
        20U,
        std::min<std::uint32_t>(4000U, static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(cfg.rate_hz) * cfg.duration_ms) / 1000ULL)));

    const std::uint64_t period_5ns = (cfg.rate_hz > 0U) ? (NEXUS_PL_CLK_HZ / cfg.rate_hz) : 1000ULL;
    const auto t_wall0 = std::chrono::steady_clock::now();
    const auto sys0 = sys_probes_.sample();
    std::uint64_t sent = 0U;
    std::uint64_t completed = 0U;
    std::uint64_t dropped = 0U;

    const auto& tbl = fsm_.active_table();
    prof_.set_cpu_active(NEXUS_CPU_PROF_A53_RT, true);
    std::vector<double> exact_rtts;
    exact_rtts.reserve(target_pkts);
    const std::uint64_t stale_before = stale_epoch_drops_;

    if (is_silicon_) {
        // Real KV260 hardware rate-paced sweep (supports periodic & Poisson arrivals + epoch filtering!)
        std::uint64_t rng_state = (cfg.rng_seed != 0U) ? static_cast<std::uint64_t>(cfg.rng_seed) : 0x9E3779B97F4A7C15ULL;
        auto next_gap = [&]() -> std::uint64_t {
            if (!cfg.poisson_arrivals) return period_5ns;
            // xorshift64* -> U in (0,1), exponential inter-arrival -ln(U) * period_5ns
            rng_state ^= rng_state >> 12;
            rng_state ^= rng_state << 25;
            rng_state ^= rng_state >> 27;
            const double u = std::max(1e-9, static_cast<double>((rng_state * 0x2545F4914F6CDD1DULL) >> 11) * (1.0 / 9007199254740992.0));
            return std::max<std::uint64_t>(1ULL, static_cast<std::uint64_t>(-std::log(u) * static_cast<double>(period_5ns)));
        };
        std::uint64_t due_pl = prof_.read_time_5ns();
        for (std::uint32_t i = 0U; i < target_pkts; ++i) {
            if (i > 0U) due_pl += next_gap();
            while (prof_.read_time_5ns() < due_pl) {
                completed += drain_a53_and_completions(nullptr, true, 4U, &exact_rtts);
            }
            NexusRoutedPacketPod pkt{};
            pkt.t_inject_pl = prof_.read_time_5ns();
            pkt.pkt_seq = static_cast<std::uint32_t>(++pkt_seq_);
            pkt.topo_epoch = tbl.epoch;
            pkt.src_node = 0U;
            pkt.ttl = static_cast<std::uint8_t>(tbl.hop_limit);
            pkt.hop_count = 1U;
            pkt.hop_trace[0] = 0U;
            pkt.visited_bitmask = 1ULL;
            pkt.compute_iters = cfg.compute_iters;
            std::uint8_t dst_dom = NEXUS_DOM_R5F0;
            if (cfg.topo == NEXUS_TOPO_MESH_BITMASK || cfg.custom_bitmask != 0ULL) {
                pkt.flags = NEXUS_PKT_FLAG_BITMASK_MCAST | NEXUS_PKT_FLAG_SWEEP_PROBE;
                pkt.dst_bitmask = (cfg.custom_bitmask != 0ULL ? cfg.custom_bitmask : tbl.active_node_mask) &
                                  ~tbl.fault_node_mask & ~1ULL;
                dst_dom = (pkt.dst_bitmask & NEXUS_MASK_R5F0) ? NEXUS_DOM_R5F0 : NEXUS_DOM_R5F1;
                pkt.cur_node = nexus_ctz64(pkt.dst_bitmask & nexus_domain_mask(dst_dom));
            } else {
                pkt.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN | NEXUS_PKT_FLAG_SWEEP_PROBE;
                std::uint8_t next = tbl.entries[0].primary_next;
                if (next < NEXUS_MAX_NODES && ((tbl.fault_node_mask & (1ULL << next)) != 0ULL)) {
                    next = tbl.entries[0].backup_next;
                }
                pkt.cur_node = next;
                dst_dom = nexus_domain_of(next);
            }
            ++sent;
            if (!gateway_->send_to_domain(dst_dom, pkt)) {
                ++dropped;
            }
            completed += drain_a53_and_completions(nullptr, true, 4U, &exact_rtts);
            gateway_->update_hw_queue_depths();
        }
        const std::uint64_t drain_dl = prof_.read_time_5ns() + 10000000ULL;
        while (completed + dropped < sent && prof_.read_time_5ns() < drain_dl) {
            completed += drain_a53_and_completions(nullptr, true, 4U, &exact_rtts);
        }
        if (completed + dropped < sent) dropped += (sent - completed - dropped);
        gateway_->read_r5f_telemetry(0U, r5_telem_[0]);
        gateway_->read_r5f_telemetry(1U, r5_telem_[1]);
    } else {
        // Host SIL model: models deterministic service time per hop + queueing buildup past saturation knee
        const double base_hop_cyc = cfg.r5_freertos_model ? 420.0 : 210.0;
        const double xcore_cyc = cfg.irq_mode ? 1500.0 : 850.0;
        const double svc_cyc = xcore_cyc + static_cast<double>(cfg.hop_count) * base_hop_cyc +
                               static_cast<double>(cfg.compute_iters) * 3.0;
        const double rho = svc_cyc / static_cast<double>(period_5ns);
        const std::uint32_t sil_n = std::min<std::uint32_t>(target_pkts, 128U);
        for (std::uint32_t i = 0U; i < sil_n; ++i) {
            NexusRoutedPacketPod done{};
            ++sent;
            if (run_single_packet(static_cast<std::uint32_t>(++pkt_seq_), cfg.custom_bitmask, cfg.compute_iters, done)) {
                const double q_mult = (rho < 0.92) ? (1.0 + (rho * rho) / (2.0 * (1.0 - rho))) : (6.5 + (rho - 0.92) * 18.0);
                const std::uint32_t model_cyc = static_cast<std::uint32_t>(svc_cyc * q_mult + static_cast<double>((i * 37U) % 90U));
                prof_.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, model_cyc);
                ++completed;
                const std::uint32_t sim_q = std::min<std::uint32_t>(
                    NEXUS_VRING_NUM_DESC,
                    static_cast<std::uint32_t>(std::max(1.0, rho * 14.0 + (rho > 0.9 ? (rho - 0.9) * 55.0 : 0.0))));
                prof_.update_queue_depth(NEXUS_Q_A53_TO_R5F0, sim_q, NEXUS_VRING_NUM_DESC);
                if (rho > 1.05 && (i % 7U) == 0U) {
                    prof_.add_queue_drops(NEXUS_Q_A53_TO_R5F0, 1U);
                    ++dropped;
                }
            } else {
                ++dropped;
            }
        }
        prof_.set_cpu_active(NEXUS_CPU_PROF_R5F0, true);
        prof_.advance_sil_ticks(static_cast<std::uint64_t>(std::min(1.0, rho) * 10000.0));
        prof_.set_cpu_active(NEXUS_CPU_PROF_R5F0, false);
        prof_.advance_sil_ticks(static_cast<std::uint64_t>(std::max(0.0, 1.0 - rho) * 10000.0));
    }
    prof_.set_cpu_active(NEXUS_CPU_PROF_A53_RT, false);

    const auto t_wall1 = std::chrono::steady_clock::now();
    const auto sys1 = sys_probes_.sample();
    const auto psnap = prof_.snapshot();
    const auto& p2 = psnap.probes[NEXUS_PROBE_RTT_E2E_TOPO];
    const double wall_s = std::max(1e-6, std::chrono::duration<double>(t_wall1 - t_wall0).count());

    SweepPointResult res{};
    res.topo_name = nexus_topo_state_name(static_cast<std::uint32_t>(cfg.topo));
    res.os_mode = cfg.r5_freertos_model ? "FreeRTOS_V10.6.1" : "BareMetal";
    res.transport_mode = cfg.irq_mode ? "OpenAMP_IRQ" : "OpenAMP_HybridPoll";
    res.node_count = tbl.active_node_count;
    res.hop_count = cfg.hop_count;
    res.target_rate_hz = cfg.rate_hz;
    res.sent_packets = sent;
    res.completed_packets = completed;
    res.dropped_packets = dropped;
    res.drop_pct = (sent > 0U) ? (100.0 * static_cast<double>(dropped) / static_cast<double>(sent)) : 0.0;
    res.delivered_msg_s = is_silicon_
                              ? (static_cast<double>(completed) / wall_s)
                              : std::min(static_cast<double>(cfg.rate_hz),
                                         NEXUS_PL_CLK_HZ / std::max(1.0, (cfg.irq_mode ? 1500.0 : 850.0) +
                                                                          cfg.hop_count * (cfg.r5_freertos_model ? 420.0 : 210.0) +
                                                                          cfg.compute_iters * 3.0));
    res.rtt_min_ns = static_cast<double>(p2.min_cyc) * NEXUS_PL_TICK_NS;
    res.rtt_avg_ns = p2.avg_ns();
    res.rtt_p50_ns = p2.percentile_ns(0.50);
    res.rtt_p99_ns = p2.percentile_ns(0.99);
    if (!exact_rtts.empty()) {
        std::sort(exact_rtts.begin(), exact_rtts.end());
        res.rtt_exact_p50_ns = exact_rtts[std::min(exact_rtts.size() - 1U, static_cast<std::size_t>(0.50 * exact_rtts.size()))];
        res.rtt_exact_p99_ns = exact_rtts[std::min(exact_rtts.size() - 1U, static_cast<std::size_t>(0.99 * exact_rtts.size()))];
    } else {
        res.rtt_exact_p50_ns = res.rtt_p50_ns;
        res.rtt_exact_p99_ns = res.rtt_p99_ns;
    }
    res.rtt_max_ns = static_cast<double>(p2.max_cyc) * NEXUS_PL_TICK_NS;
    res.deadline_misses = p2.miss_count;
    res.r5f0_queue_drops = r5_telem_[0].queue_drops;
    res.r5f1_queue_drops = r5_telem_[1].queue_drops;
    res.stale_epoch_drops = stale_epoch_drops_ - stale_before;
    res.crc_errors = r5_telem_[0].reserved[2] + r5_telem_[1].reserved[2] + a53_crc_errors_;
    res.switch_ok = sw_ok;
    res.jitter_last_ns = static_cast<double>(p2.jitter_last_cyc) * NEXUS_PL_TICK_NS;
    res.jitter_ewma_ns = (static_cast<double>(p2.jitter_ewma_q4) / 16.0) * NEXUS_PL_TICK_NS;
    res.jitter_max_ns = static_cast<double>(p2.jitter_max_cyc) * NEXUS_PL_TICK_NS;
    res.cpu_a53_pct = sys1.cpu_pct[2] > 0.0f ? sys1.cpu_pct[2] : psnap.cpus[NEXUS_CPU_PROF_A53_RT].busy_pct();
    const double hw_r5f0 = psnap.cpus[NEXUS_CPU_PROF_R5F0].busy_pct();
    const double hw_r5f1 = psnap.cpus[NEXUS_CPU_PROF_R5F1].busy_pct();
    res.cpu_r5f0_pct = (hw_r5f0 > 0.0) ? hw_r5f0 : (is_silicon_ ? (r5_telem_[0].r5_cpu_busy_pm * 0.1) : 0.0);
    res.cpu_r5f1_pct = (hw_r5f1 > 0.0) ? hw_r5f1 : (is_silicon_ ? (r5_telem_[1].r5_cpu_busy_pm * 0.1) : 0.0);
    res.ctx_sw_r5f0 = psnap.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_count;
    res.ctx_sw_r5f1 = psnap.cpus[NEXUS_CPU_PROF_R5F1].ctx_sw_count;
    res.ctx_sw_a53 = (sys1.nvcsw + sys1.nivcsw) - (sys0.nvcsw + sys0.nivcsw);
    res.ctx_sw_max_ns = static_cast<double>(psnap.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_max_cyc) * NEXUS_PL_TICK_NS;
    for (std::size_t q = 0U; q < NEXUS_Q_TRACKER_COUNT; ++q) {
        const auto& qs = psnap.queues[q];
        res.q_hwm_pct[q] = (qs.capacity > 0U)
                               ? (100.0 * static_cast<double>(qs.max_hwm) / static_cast<double>(qs.capacity))
                               : 0.0;
    }
    res.openamp_rebuilds = openamp_rebuilds();
    res.last_visited_mask = last_visited_mask_;
    res.last_hop_trace = last_hop_trace_;
    return res;
}

} // namespace nexus::rt
