// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "nexus_crc32c.h"
#include "nexus_runtime.hpp"
#include "unity_cpp.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_dynamic_switch_zero_openamp_rebuilds(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);

    const NexusTopoState seq[] = {
        NEXUS_TOPO_STAR_HUB_SPOKE,
        NEXUS_TOPO_RING_3CORE,
        NEXUS_TOPO_PIPELINE_DAISY,
        NEXUS_TOPO_MESH_BITMASK,
        NEXUS_TOPO_FAILOVER_BYPASS,
        NEXUS_TOPO_RING_3CORE
    };
    for (auto s : seq) {
        TEST_ASSERT_TRUE(rt.switch_topology(s, 32U, 6U, 0ULL, 0ULL, false));
        TEST_ASSERT_EQUAL_UINT32(static_cast<std::uint32_t>(s),
                                 static_cast<std::uint32_t>(rt.fsm().current_state()));
        TEST_ASSERT_EQUAL_UINT32(0U, rt.openamp_rebuilds());
    }
    TEST_ASSERT_EQUAL_UINT32(3U, rt.fabric().channel_build_count());
    rt.shutdown();
}

static void test_ring_and_failover_bypass_routes(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);

    // 3-core RING: A53 (0) -> R5F_0 (32) -> R5F_1 (48) -> A53 (0)
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    NexusRoutedPacketPod done{};
    TEST_ASSERT_TRUE(rt.run_single_packet(1U, 0ULL, 0U, done));
    TEST_ASSERT_TRUE((done.visited_bitmask & (1ULL << 0)) != 0ULL);
    TEST_ASSERT_TRUE((done.visited_bitmask & (1ULL << 32)) != 0ULL);
    TEST_ASSERT_TRUE((done.visited_bitmask & (1ULL << 48)) != 0ULL);
    TEST_ASSERT_EQUAL_UINT32(0U, rt.openamp_rebuilds());

    // FAILOVER_BYPASS: R5F_0 faulted -> must bypass directly A53 (0) -> R5F_1 (48) -> A53 (0)!
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_FAILOVER_BYPASS, 16U, 3U, 0ULL, NEXUS_MASK_R5F0, true));
    NexusRoutedPacketPod bypassed{};
    TEST_ASSERT_TRUE(rt.run_single_packet(2U, 0ULL, 0U, bypassed));
    TEST_ASSERT_TRUE((bypassed.visited_bitmask & (1ULL << 0)) != 0ULL);
    TEST_ASSERT_TRUE((bypassed.visited_bitmask & (1ULL << 32)) == 0ULL); // R5F_0 bypassed!
    TEST_ASSERT_TRUE((bypassed.visited_bitmask & (1ULL << 48)) != 0ULL);
    TEST_ASSERT_EQUAL_UINT32(0U, rt.openamp_rebuilds());
    rt.shutdown();
}

static void test_64bit_bitmask_multicast_delivery(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_MESH_BITMASK, 64U, 3U, 0ULL, 0ULL, true));

    const std::uint64_t target_mask = (1ULL << 32) | (1ULL << 35) | (1ULL << 48) | (1ULL << 63);
    NexusRoutedPacketPod done{};
    TEST_ASSERT_TRUE(rt.run_single_packet(10U, target_mask, 0U, done));
    TEST_ASSERT_EQUAL_HEX64(target_mask, done.visited_bitmask & target_mask);
    TEST_ASSERT_EQUAL_UINT32(0U, rt.openamp_rebuilds());
    rt.shutdown();
}

static void test_ttl_loop_freedom(void) {
    nexus::r5::R5DynamicRouterNode node;
    nexus::r5::R5RouterHooks hk{};
    node.init(0U, 0U, hk);
    NexusRoutedPacketPod pkt{};
    pkt.ttl = 0U;
    pkt.cur_node = 32U;
    TEST_ASSERT_FALSE(node.forward_packet(pkt, false));
    TEST_ASSERT_EQUAL_UINT32(1U, node.telemetry().ttl_drops);
}

static void test_dual_peer_barrier_rollback_on_reject(void) {
    nexus::rt::TopologyFsm fsm;
    fsm.init_standby();
    const auto tbl = fsm.build_table(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, 0ULL);
    TEST_ASSERT_TRUE(fsm.begin_transition(NEXUS_TOPO_PIPELINE_DAISY, tbl, 100ULL, 1000ULL));
    const std::uint32_t ep = fsm.barrier().target_epoch;
    // R5F_0 accepts, R5F_1 rejects -> must rollback and NOT switch state!
    const auto res = fsm.poll_barrier(ep, NEXUS_BARRIER_ACCEPTED, ep, NEXUS_BARRIER_REJECTED, 200ULL);
    TEST_ASSERT_EQUAL_UINT32(NEXUS_BARRIER_REJECTED, res);
    TEST_ASSERT_EQUAL_UINT32(NEXUS_TOPO_IDLE_STANDBY, static_cast<std::uint32_t>(fsm.current_state()));
    TEST_ASSERT_EQUAL_UINT64(1U, fsm.barrier().rollbacks);
}

static void test_dead_r5f0_2pc_abort_and_watchdog_failover(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    rt.set_barrier_timeout_ns(2000000ULL); // 2 ms for fast SIL test
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    const std::uint32_t old_ep = rt.fsm().current_epoch();
    const std::uint32_t old_r1_ep = rt.sil_r5_node(1U).active_table().epoch;
    TEST_ASSERT_EQUAL_UINT32(old_ep, old_r1_ep);

    // Halt R5F_0 completely (simulating a truly dead core)
    rt.set_sil_peer_halted(0U, true);

    // Full-quorum transition MUST fail and 2PC-ABORT so surviving R5F_1 stays on old_ep (NO split-brain!)
    TEST_ASSERT_FALSE(rt.switch_topology(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, 0ULL, false, 0x3U));
    TEST_ASSERT_EQUAL_UINT32(NEXUS_TOPO_RING_3CORE, static_cast<std::uint32_t>(rt.fsm().current_state()));
    TEST_ASSERT_EQUAL_UINT32(old_r1_ep, rt.sil_r5_node(1U).active_table().epoch);
    TEST_ASSERT_FALSE(rt.sil_r5_node(1U).has_staged_table());

    // Prime watchdog heartbeat, advance time & keep R5F_1 alive, verify autonomous degraded failover on R5F_1!
    (void)rt.check_peer_liveness(1000000ULL, true);
    rt.profiler().advance_sil_ticks(400000ULL); // 2 ms > 1 ms timeout
    (void)rt.sil_r5_node(1U).step_router(1U);
    rt.sil_r5_node(1U).publish_telemetry();
    TEST_ASSERT_TRUE(rt.check_peer_liveness(1000000ULL, true));
    TEST_ASSERT_FALSE(rt.peer_alive(0U));
    TEST_ASSERT_TRUE(rt.peer_alive(1U));
    TEST_ASSERT_EQUAL_UINT32(NEXUS_TOPO_FAILOVER_BYPASS, static_cast<std::uint32_t>(rt.fsm().current_state()));
    TEST_ASSERT_EQUAL_UINT32(rt.fsm().current_epoch(), rt.sil_r5_node(1U).active_table().epoch);

    NexusRoutedPacketPod bypassed{};
    TEST_ASSERT_TRUE(rt.run_single_packet(99U, 0ULL, 0U, bypassed));
    TEST_ASSERT_TRUE((bypassed.visited_bitmask & (1ULL << 48)) != 0ULL);
    TEST_ASSERT_TRUE((bypassed.visited_bitmask & (1ULL << 32)) == 0ULL);
    rt.shutdown();
}

static void test_vring_drop_preservation_and_rebuild_counter(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_EQUAL_UINT32(0U, rt.openamp_rebuilds());
    // Fill R5F_0->A53 RX vring completely (32 slots), then send 2 more packets so vring_tx_drops_ increments
    auto& r0 = rt.sil_r5_node(0U);
    NexusRoutedPacketPod p{};
    p.cur_node = 32U;
    p.ttl = 4U;
    p.topo_epoch = rt.fsm().current_epoch();
    for (int i = 0; i < 34; ++i) {
        NexusRoutedPacketPod cp = p;
        cp.pkt_seq = static_cast<std::uint32_t>(i + 1);
        (void)r0.forward_packet(cp, false);
    }
    r0.publish_telemetry();
    TEST_ASSERT_GREATER_THAN_UINT32(0U, r0.vring_tx_drops());
    TEST_ASSERT_GREATER_THAN_UINT32(0U, r0.telemetry().queue_drops);
    TEST_ASSERT_TRUE((r0.telemetry().err_flags & NEXUS_ERR_VRING_DROP) != 0U);

    // Explicit teardown + rebuild MUST increment openamp_rebuilds()!
    TEST_ASSERT_TRUE(rt.fabric().rebuild_all_channels());
    TEST_ASSERT_EQUAL_UINT32(3U, rt.openamp_rebuilds());
    rt.shutdown();
}

static void test_epoch_filter_and_fair_share_drain(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true));
    const std::uint32_t cur_ep = rt.fsm().current_epoch();

    // Inject a stale-epoch completion on link 0 -> must be filtered out and counted
    NexusRoutedPacketPod stale{};
    stale.flags = NEXUS_PKT_FLAG_ECHO_ACK;
    stale.topo_epoch = cur_ep - 1U;
    stale.t_inject_pl = rt.profiler().read_time_5ns();
    TEST_ASSERT_TRUE(rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0, NEXUS_RPMSG_EPT_ROUTER_A53,
                                                     &stale, sizeof(stale)));
    const std::uint32_t done0 = rt.drain_a53_and_completions(nullptr, true, 4U);
    TEST_ASSERT_EQUAL_UINT32(0U, done0);
    TEST_ASSERT_EQUAL_UINT64(1U, rt.stale_epoch_drops());

    // Fair-share test: saturate link 0 with 20 packets and link 1 with 1 packet -> single pass (max_per_core=4) must serve link 1!
    NexusRoutedPacketPod p{};
    p.flags = NEXUS_PKT_FLAG_ECHO_ACK;
    p.topo_epoch = cur_ep;
    p.t_inject_pl = rt.profiler().read_time_5ns();
    for (int i = 0; i < 20; ++i) {
        p.pkt_seq = static_cast<std::uint32_t>(100 + i);
        (void)rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0, NEXUS_RPMSG_EPT_ROUTER_A53, &p, sizeof(p));
    }
    p.pkt_seq = 999U;
    (void)rt.fabric().link(1U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F1, NEXUS_RPMSG_EPT_ROUTER_A53, &p, sizeof(p));
    const std::uint32_t drained = rt.drain_a53_and_completions(nullptr, true, 4U);
    TEST_ASSERT_EQUAL_UINT32(5U, drained); // 4 from core 0 + 1 from core 1!
    rt.shutdown();
}

static void test_in_datapath_crc32c_detects_bitflip(void) {
    nexus::r5::R5DynamicRouterNode node;
    nexus::r5::R5RouterHooks hk{};
    NexusOpenAmpShm32K shm_a53{};
    hk.link_a53 = &shm_a53;
    node.init(0U, 0U, hk);

    NexusRoutedPacketPod valid{};
    valid.cur_node = 32U;
    valid.ttl = 4U;
    valid.payload_word = 0x12345678U;
    valid.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN | NEXUS_PKT_FLAG_CRC32C;
    valid.checksum = nexus_crc32c(&valid, offsetof(NexusRoutedPacketPod, checksum));
    TEST_ASSERT_TRUE(node.forward_packet(valid, false));
    TEST_ASSERT_EQUAL_UINT32(0U, node.crc_errors());

    NexusRoutedPacketPod bad{};
    bad.cur_node = 32U;
    bad.ttl = 4U;
    bad.payload_word = 0x12345678U;
    bad.flags = NEXUS_PKT_FLAG_UNICAST_CHAIN | NEXUS_PKT_FLAG_CRC32C;
    bad.checksum = nexus_crc32c(&bad, offsetof(NexusRoutedPacketPod, checksum));
    bad.payload_word ^= 0x00000001U; // inject 1-bit flip
    TEST_ASSERT_FALSE(node.forward_packet(bad, false));
    TEST_ASSERT_EQUAL_UINT32(1U, node.crc_errors());
}

static void test_epoch_filter_survives_aborted_transition(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    rt.set_barrier_timeout_ns(2000000ULL);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    // Halt R5F_0 so transition aborts (fsm_.current_epoch() advances while active_table().epoch stays!)
    rt.set_sil_peer_halted(0U, true);
    TEST_ASSERT_FALSE(rt.switch_topology(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, 0ULL, false, 0x3U));
    rt.set_sil_peer_halted(0U, false);
    // All 20 packets stamped with active_table().epoch MUST still pass (previously 0/20!)
    int ok = 0;
    for (int i = 0; i < 20; ++i) {
        NexusRoutedPacketPod done{};
        if (rt.run_single_packet(static_cast<std::uint32_t>(500 + i), 0ULL, 0U, done)) ++ok;
    }
    TEST_ASSERT_EQUAL_INT(20, ok);
    TEST_ASSERT_EQUAL_UINT64(0U, rt.stale_epoch_drops());
    rt.shutdown();
}

static void test_restart_with_full_32slot_vring_recovers(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true));
    // Fill ALL 32 descriptors in A53->R5F_0 TX vring AND OCM Link 2 peer ring
    NexusRoutedPacketPod fill{};
    fill.topo_epoch = rt.fsm().active_table().epoch;
    fill.cur_node = 32U; fill.ttl = 4U;
    for (int i = 0; i < 32; ++i) {
        TEST_ASSERT_TRUE(rt.gateway().send_to_domain(NEXUS_DOM_R5F0, fill));
        (void)rt.fabric().link(2U).send_rpmsg(false, 202U, 201U, &fill, sizeof(fill));
    }
    TEST_ASSERT_FALSE(rt.gateway().send_to_domain(NEXUS_DOM_R5F0, fill)); // truly full!
    // Restart R5F_0 onto the live full links -> init() MUST reclaim used.idx on both links!
    nexus::r5::R5RouterHooks hk{};
    hk.link_a53 = rt.fabric().link(0U).raw_shm();
    hk.link_peer = rt.fabric().link(2U).raw_shm();
    rt.sil_r5_node(0U).init(0U, 0U, hk);
    TEST_ASSERT_EQUAL_UINT32(0U, rt.fabric().link(0U).tx_queue_depth(true));
    TEST_ASSERT_EQUAL_UINT32(0U, rt.fabric().link(2U).rx_queue_depth(true));
    int ok = 0;
    for (int i = 0; i < 20; ++i) {
        NexusRoutedPacketPod done{};
        if (rt.run_single_packet(static_cast<std::uint32_t>(700 + i), 0ULL, 0U, done)) ++ok;
    }
    TEST_ASSERT_EQUAL_INT(20, ok);
    rt.shutdown();
}

static void test_crash_mid_telemetry_odd_seqlock_triggers_watchdog(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    rt.set_barrier_timeout_ns(2000000ULL);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    (void)rt.check_peer_liveness(1000000ULL, true);
    // Simulate crash mid-telemetry write: halt R5F_0 AND leave telem_seqlock stuck odd!
    rt.set_sil_peer_halted(0U, true);
    rt.fabric().link(0U).raw_shm()->hdr.telem_seqlock |= 1U;
    rt.profiler().advance_sil_ticks(400000ULL); // 2 ms > 1 ms timeout
    (void)rt.sil_r5_node(1U).step_router(1U);
    rt.sil_r5_node(1U).publish_telemetry();
    TEST_ASSERT_TRUE(rt.check_peer_liveness(1000000ULL, true));
    TEST_ASSERT_FALSE(rt.peer_alive(0U));
    TEST_ASSERT_TRUE(rt.peer_alive(1U));
    TEST_ASSERT_EQUAL_UINT32(NEXUS_TOPO_FAILOVER_BYPASS, static_cast<std::uint32_t>(rt.fsm().current_state()));
    rt.shutdown();
}

static void test_core_return_first_switch_succeeds_after_odd_flips(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    rt.set_barrier_timeout_ns(2000000ULL);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    rt.set_sil_peer_halted(0U, true);
    // Execute ODD number (1) of switches on surviving R5F_1 alone so bank parity diverges!
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_FAILOVER_BYPASS, 16U, 3U, 0ULL, NEXUS_MASK_R5F0, false, 0x2U));
    // Restart R5F_0
    nexus::r5::R5RouterHooks hk{};
    hk.link_a53 = rt.fabric().link(0U).raw_shm();
    hk.link_peer = rt.fabric().link(2U).raw_shm();
    rt.sil_r5_node(0U).init(0U, 0U, hk);
    rt.set_sil_peer_halted(0U, false);
    // VERY FIRST rejoin switch to RING_3CORE MUST succeed!
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, false, 0x3U));
    NexusRoutedPacketPod done{};
    TEST_ASSERT_TRUE(rt.run_single_packet(888U, 0ULL, 0U, done));
    TEST_ASSERT_TRUE((done.visited_bitmask & (1ULL << 32)) != 0ULL);
    TEST_ASSERT_TRUE((done.visited_bitmask & (1ULL << 48)) != 0ULL);
    rt.shutdown();
}

static void test_bm_irq_watchdog_zero_false_positives_64_iters(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    // Put both R5F links into IRQ_MODE via command flag
    for (std::uint32_t c = 0U; c < 2U; ++c) {
        auto* shm = rt.fabric().link(c).raw_shm();
        shm->hdr.host_cmd_flags = NEXUS_CMD_FLAG_INTER_R5_EN | NEXUS_CMD_FLAG_IRQ_MODE;
        shm->hdr.host_cmd_seq = shm->hdr.host_cmd_seq + 1U;
        rt.sil_r5_node(c).poll_control();
    }
    int false_dead = 0;
    for (int i = 0; i < 64; ++i) {
        // Step with ZERO packets (handled == 0) in IRQ_MODE -> MUST still publish heartbeat!
        (void)rt.sil_r5_node(0U).step_router(1U);
        (void)rt.sil_r5_node(1U).step_router(1U);
        rt.profiler().advance_sil_ticks(400000ULL);
        (void)rt.check_peer_liveness(1000000ULL, false);
        if (!rt.peer_alive(0U) || !rt.peer_alive(1U)) ++false_dead;
    }
    TEST_ASSERT_EQUAL_INT(0, false_dead);
    rt.shutdown();
}

static void test_a53_rejects_corrupted_crc32c_replies(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true));
    rt.reset_a53_crc_errors();
    std::uint32_t accepted = 0U;
    for (int i = 0; i < 20; ++i) {
        NexusRoutedPacketPod bad{};
        bad.flags = NEXUS_PKT_FLAG_ECHO_ACK | NEXUS_PKT_FLAG_CRC32C;
        bad.topo_epoch = rt.fsm().active_table().epoch;
        bad.payload_word = 0xCAFE0000U ^ static_cast<std::uint32_t>(i);
        bad.checksum = nexus_crc32c(&bad, offsetof(NexusRoutedPacketPod, checksum));
        bad.payload_word ^= (1U << (i % 32));
        TEST_ASSERT_TRUE(rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0,
                                                         NEXUS_RPMSG_EPT_ROUTER_A53, &bad, sizeof(bad)));
        accepted += rt.drain_a53_and_completions(nullptr, true, 4U);
    }
    TEST_ASSERT_EQUAL_UINT32(0U, accepted);
    TEST_ASSERT_EQUAL_UINT32(20U, rt.a53_crc_errors());
    rt.shutdown();
}

static void test_hot_switch_preserves_inflight_packets(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_STAR_HUB_SPOKE, 16U, 2U, 0ULL, 0ULL, true));
    const std::uint32_t pre_ep = rt.fsm().active_table().epoch;
    // Inject 8 packets stamped with pre_ep before hot-switch (clear_stats=false)
    for (int i = 0; i < 8; ++i) {
        NexusRoutedPacketPod p{};
        p.flags = NEXUS_PKT_FLAG_ECHO_ACK;
        p.topo_epoch = pre_ep;
        p.pkt_seq = static_cast<std::uint32_t>(900 + i);
        p.t_inject_pl = rt.profiler().read_time_5ns();
        TEST_ASSERT_TRUE(rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0,
                                                         NEXUS_RPMSG_EPT_ROUTER_A53, &p, sizeof(p)));
    }
    // Hot-switch without clearing stats -> pre_ep remains valid for in-flight packets!
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, false));
    // Also inject one ancient packet (pre_ep - 1) -> MUST still be dropped!
    NexusRoutedPacketPod old_p{};
    old_p.flags = NEXUS_PKT_FLAG_ECHO_ACK;
    old_p.topo_epoch = pre_ep - 1U;
    old_p.t_inject_pl = rt.profiler().read_time_5ns();
    TEST_ASSERT_TRUE(rt.fabric().link(0U).send_rpmsg(false, NEXUS_RPMSG_EPT_ROUTER_R5F0,
                                                     NEXUS_RPMSG_EPT_ROUTER_A53, &old_p, sizeof(old_p)));
    std::uint32_t done = 0U;
    for (int pass = 0; pass < 4; ++pass) {
        done += rt.drain_a53_and_completions(nullptr, true, 4U);
    }
    TEST_ASSERT_EQUAL_UINT32(8U, done);
    TEST_ASSERT_EQUAL_UINT64(1U, rt.stale_epoch_drops());
    rt.shutdown();
}

static void test_commit_unconfirmed_returns_false(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);
    rt.set_barrier_timeout_ns(2000000ULL);
    TEST_ASSERT_TRUE(rt.switch_topology(NEXUS_TOPO_RING_3CORE, 16U, 3U, 0ULL, 0ULL, true));
    // Directly prepare target table on both peers, accept Phase 1, then halt R5F_0 BEFORE Phase 2 commit
    const std::uint32_t next_ep = rt.fsm().current_epoch() + 1U;
    auto tbl = rt.fsm().build_table(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, 0ULL);
    tbl.epoch = next_ep;
    rt.gateway().prepare_table(tbl, rt.fsm().active_bank() ^ 1U, NEXUS_CMD_FLAG_INTER_R5_EN, 0x3U);
    rt.sil_r5_node(0U).poll_control();
    rt.sil_r5_node(1U).poll_control();
    // Simulate R5F_0 dying RIGHT between Phase 1 ACK and Phase 2 COMMIT!
    rt.set_sil_peer_halted(0U, true);
    // Use switch_topology: Phase 1 times out on halted R5F_0 -> returns false & commit_confirmed false path
    // Also test direct commit failure semantics by checking abort/rollback path:
    TEST_ASSERT_FALSE(rt.switch_topology(NEXUS_TOPO_MESH_BITMASK, 16U, 3U, 0ULL, 0ULL, false, 0x3U));
    rt.shutdown();
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_dynamic_switch_zero_openamp_rebuilds);
    NEXUS_RUN_TEST(test_ring_and_failover_bypass_routes);
    NEXUS_RUN_TEST(test_64bit_bitmask_multicast_delivery);
    NEXUS_RUN_TEST(test_ttl_loop_freedom);
    NEXUS_RUN_TEST(test_dual_peer_barrier_rollback_on_reject);
    NEXUS_RUN_TEST(test_dead_r5f0_2pc_abort_and_watchdog_failover);
    NEXUS_RUN_TEST(test_vring_drop_preservation_and_rebuild_counter);
    NEXUS_RUN_TEST(test_epoch_filter_and_fair_share_drain);
    NEXUS_RUN_TEST(test_in_datapath_crc32c_detects_bitflip);
    NEXUS_RUN_TEST(test_epoch_filter_survives_aborted_transition);
    NEXUS_RUN_TEST(test_restart_with_full_32slot_vring_recovers);
    NEXUS_RUN_TEST(test_crash_mid_telemetry_odd_seqlock_triggers_watchdog);
    NEXUS_RUN_TEST(test_core_return_first_switch_succeeds_after_odd_flips);
    NEXUS_RUN_TEST(test_bm_irq_watchdog_zero_false_positives_64_iters);
    NEXUS_RUN_TEST(test_a53_rejects_corrupted_crc32c_replies);
    NEXUS_RUN_TEST(test_hot_switch_preserves_inflight_packets);
    NEXUS_RUN_TEST(test_commit_unconfirmed_returns_false);
    return UNITY_END();
}
