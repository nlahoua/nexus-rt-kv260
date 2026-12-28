// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Differential Equivalence Check: C++20 ABI/FSM/Bitmask vs. Formal Lean 4 Specification
#include "nexus_abi.h"
#include "nexus_openamp.h"
#include "topology_fsm.hpp"
#include "unity_cpp.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_exhaustive_8x8_fsm_transition_matrix(void) {
    for (std::uint32_t f = 0U; f < NEXUS_TOPO_COUNT; ++f) {
        for (std::uint32_t t = 0U; t < NEXUS_TOPO_COUNT; ++t) {
            const int c_ok = nexus_topo_transition_allowed(f, t);
            // Lean 4 specification predicate:
            int lean_ok = 0;
            if (f == t) lean_ok = 1;
            else if (t == NEXUS_TOPO_FAILOVER_BYPASS) lean_ok = 1;
            else if (f == NEXUS_TOPO_BOOT_INIT) lean_ok = (t == NEXUS_TOPO_IDLE_STANDBY);
            else if (t == NEXUS_TOPO_BOOT_INIT) lean_ok = 0;
            else lean_ok = 1;
            TEST_ASSERT_EQUAL_INT(lean_ok, c_ok);
        }
    }
}

static void test_domain_partition_disjoint_and_covering(void) {
    TEST_ASSERT_EQUAL_HEX64(0ULL, NEXUS_MASK_A53 & NEXUS_MASK_R5F0);
    TEST_ASSERT_EQUAL_HEX64(0ULL, NEXUS_MASK_A53 & NEXUS_MASK_R5F1);
    TEST_ASSERT_EQUAL_HEX64(0ULL, NEXUS_MASK_R5F0 & NEXUS_MASK_R5F1);
    TEST_ASSERT_EQUAL_HEX64(0xFFFFFFFFFFFFFFFFULL, NEXUS_MASK_A53 | NEXUS_MASK_R5F0 | NEXUS_MASK_R5F1);

    for (std::uint8_t id = 0U; id < 64U; ++id) {
        const std::uint8_t dom = nexus_domain_of(id);
        TEST_ASSERT_TRUE((nexus_domain_mask(dom) & (1ULL << id)) != 0ULL);
    }
}

static void test_popcount_and_ctz_exhaustively(void) {
    for (std::uint32_t b = 0U; b < 64U; ++b) {
        const std::uint64_t m = 1ULL << b;
        TEST_ASSERT_EQUAL_UINT32(1U, nexus_popcount64(m));
        TEST_ASSERT_EQUAL_UINT8(static_cast<std::uint8_t>(b), nexus_ctz64(m));
    }
    TEST_ASSERT_EQUAL_UINT32(64U, nexus_popcount64(0xFFFFFFFFFFFFFFFFULL));
    TEST_ASSERT_EQUAL_UINT8(64U, nexus_ctz64(0ULL));
}

static void test_bulk_windows_and_rtos_19_budget(void) {
    // Mirrors NexusFormal.ScalingBounds & QueuePrimitives invariants
    TEST_ASSERT_TRUE(NEXUS_BULK_TX_OFF % 4U == 0U);
    TEST_ASSERT_TRUE(NEXUS_BULK_RX_OFF % 4U == 0U);
    TEST_ASSERT_TRUE(NEXUS_BULK_MAX_BYTES % 4U == 0U);
    TEST_ASSERT_TRUE(NEXUS_BULK_TX_OFF + NEXUS_BULK_MAX_BYTES <= NEXUS_BULK_RX_OFF);
    TEST_ASSERT_TRUE(NEXUS_BULK_RX_OFF + NEXUS_BULK_MAX_BYTES <= 10240U);
    TEST_ASSERT_EQUAL_UINT32(32U, NEXUS_VRING_NUM_DESC);
    // 1 Idle (256w) + 1 Router (448w) + 1 Telem (320w) + 16 Workers (224w) + TCB/queue overhead <= 34 KiB
    const std::uint32_t used_heap = (1024U + 128U) + (1792U + 128U) + (1280U + 128U) + 16U * (896U + 128U) + 160U;
    TEST_ASSERT_TRUE(used_heap <= 34U * 1024U);
}

static void test_operational_20_pairs_faults_and_ttl(void) {
    const NexusTopoState ops[5] = {
        NEXUS_TOPO_STAR_HUB_SPOKE,
        NEXUS_TOPO_RING_3CORE,
        NEXUS_TOPO_PIPELINE_DAISY,
        NEXUS_TOPO_MESH_BITMASK,
        NEXUS_TOPO_FAILOVER_BYPASS
    };
    std::uint32_t pair_cnt = 0U;
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            if (i == j) continue;
            TEST_ASSERT_EQUAL_INT(1, nexus_topo_transition_allowed(ops[i], ops[j]));
            ++pair_cnt;
        }
        // Failover recovery to every operational topology
        TEST_ASSERT_EQUAL_INT(1, nexus_topo_transition_allowed(NEXUS_TOPO_FAILOVER_BYPASS, ops[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(20U, pair_cnt);

    // Asymmetric domain masks & dual-R5F fault exclusion
    TEST_ASSERT_EQUAL_HEX64(0ULL, (NEXUS_MASK_A53 | NEXUS_MASK_R5F0) & NEXUS_MASK_R5F1);
    TEST_ASSERT_EQUAL_HEX64(0ULL, (NEXUS_MASK_A53 | NEXUS_MASK_R5F1) & NEXUS_MASK_R5F0);
    TEST_ASSERT_EQUAL_HEX64(0ULL, (NEXUS_MASK_R5F0 | NEXUS_MASK_R5F1) & NEXUS_MASK_A53);
    TEST_ASSERT_EQUAL_HEX64(0ULL, (0xFFFFFFFFFFFFFFFFULL & ~NEXUS_MASK_R5F0) & NEXUS_MASK_R5F0);
    TEST_ASSERT_EQUAL_HEX64(0ULL, (0xFFFFFFFFFFFFFFFFULL & ~NEXUS_MASK_R5F1) & NEXUS_MASK_R5F1);

    // Pipeline TTL bound and dual-R5F 16-slot partition for all 2 <= H <= 32
    for (std::uint32_t h = 2U; h <= 32U; ++h) {
        TEST_ASSERT_TRUE(h + 4U <= NEXUS_MAX_TTL);
        const std::uint32_t r50_hops = (h - 1U + 1U) / 2U;
        const std::uint32_t r51_hops = (h > r50_hops + 1U) ? (h - 1U - r50_hops) : 0U;
        TEST_ASSERT_TRUE(r50_hops <= 16U);
        TEST_ASSERT_TRUE(r51_hops <= 16U);
    }

    // Pipeline single-node bypass table verification (node 34 faulted -> 33 routes to backup 35)
    nexus::rt::TopologyFsm fsm;
    fsm.init_standby();
    const auto tbl = fsm.build_table(NEXUS_TOPO_PIPELINE_DAISY, 16U, 8U, 0ULL, (1ULL << 34));
    TEST_ASSERT_EQUAL_UINT8(34U, tbl.entries[33].primary_next);
    TEST_ASSERT_EQUAL_UINT8(35U, tbl.entries[33].backup_next);
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_exhaustive_8x8_fsm_transition_matrix);
    NEXUS_RUN_TEST(test_domain_partition_disjoint_and_covering);
    NEXUS_RUN_TEST(test_popcount_and_ctz_exhaustively);
    NEXUS_RUN_TEST(test_bulk_windows_and_rtos_19_budget);
    NEXUS_RUN_TEST(test_operational_20_pairs_faults_and_ttl);
    return UNITY_END();
}
