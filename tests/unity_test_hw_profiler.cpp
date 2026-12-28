// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "hw_profiler_mmio.hpp"
#include "unity_cpp.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_hw_profiler_rtt_jitter_ewma_and_hist(void) {
    nexus::hw::HwProfiler p;
    p.open(false);
    p.global_clear(NEXUS_GCLR_ALL);
    p.configure_probe(NEXUS_PROBE_RTT_E2E_TOPO, 2U, 200U); // 4 cyc/bin, deadline 200 cyc

    p.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, 100U);
    p.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, 140U); // jitter = 40
    p.push_probe_cycles(NEXUS_PROBE_RTT_E2E_TOPO, 260U); // jitter = 120, deadline miss!

    const auto s = p.snapshot();
    const auto& pr = s.probes[NEXUS_PROBE_RTT_E2E_TOPO];
    TEST_ASSERT_EQUAL_UINT32(3U, pr.samples);
    TEST_ASSERT_EQUAL_UINT32(100U, pr.min_cyc);
    TEST_ASSERT_EQUAL_UINT32(260U, pr.max_cyc);
    TEST_ASSERT_EQUAL_UINT64(500U, pr.sum_cyc);
    TEST_ASSERT_EQUAL_UINT32(120U, pr.jitter_last_cyc);
    TEST_ASSERT_EQUAL_UINT32(120U, pr.jitter_max_cyc);
    TEST_ASSERT_GREATER_THAN_UINT32(0U, pr.jitter_ewma_q4);
    TEST_ASSERT_EQUAL_UINT32(1U, pr.miss_count);
    TEST_ASSERT_EQUAL_UINT32(1U, pr.bins[100U >> 2]);
    TEST_ASSERT_EQUAL_UINT32(1U, pr.bins[140U >> 2]);
    TEST_ASSERT_EQUAL_UINT32(1U, pr.bins[63U]); // 260 >> 2 == 65 -> clamped to bin 63
}

static void test_hw_profiler_queues_cpu_duty_and_ctx_switch(void) {
    nexus::hw::HwProfiler p;
    p.open(false);
    p.global_clear(NEXUS_GCLR_ALL);

    p.update_queue_depth(NEXUS_Q_A53_TO_R5F0, 12U, 32U);
    p.advance_sil_ticks(100U);
    p.update_queue_depth(NEXUS_Q_A53_TO_R5F0, 4U, 32U);
    p.advance_sil_ticks(100U);
    p.add_queue_drops(NEXUS_Q_A53_TO_R5F0, 3U);

    p.set_cpu_active(NEXUS_CPU_PROF_R5F0, true);
    p.advance_sil_ticks(750U);
    p.set_cpu_active(NEXUS_CPU_PROF_R5F0, false);
    p.advance_sil_ticks(250U);
    p.record_ctx_switch_cycles(NEXUS_CPU_PROF_R5F0, 126U);
    p.record_ctx_switch_cycles(NEXUS_CPU_PROF_R5F0, 150U);

    const auto s = p.snapshot();
    TEST_ASSERT_EQUAL_UINT32(12U, s.queues[NEXUS_Q_A53_TO_R5F0].max_hwm);
    TEST_ASSERT_EQUAL_UINT32(4U, s.queues[NEXUS_Q_A53_TO_R5F0].cur_depth);
    TEST_ASSERT_EQUAL_UINT32(3U, s.queues[NEXUS_Q_A53_TO_R5F0].drop_count);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(1600U, s.queues[NEXUS_Q_A53_TO_R5F0].occ_integral);

    TEST_ASSERT_EQUAL_UINT32(2U, s.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_count);
    TEST_ASSERT_EQUAL_UINT32(150U, s.cpus[NEXUS_CPU_PROF_R5F0].ctx_sw_max_cyc);
    TEST_ASSERT_GREATER_THAN_DOUBLE(50.0, s.cpus[NEXUS_CPU_PROF_R5F0].busy_pct());
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_hw_profiler_rtt_jitter_ewma_and_hist);
    NEXUS_RUN_TEST(test_hw_profiler_queues_cpu_duty_and_ctx_switch);
    return UNITY_END();
}
