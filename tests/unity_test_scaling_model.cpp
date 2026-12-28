// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "nexus_runtime.hpp"
#include "unity_cpp.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_saturation_curve_monotonic_knee(void) {
    nexus::rt::NexusRuntime rt;
    rt.init(false);

    nexus::rt::SweepConfig lo{};
    lo.topo = NEXUS_TOPO_RING_3CORE;
    lo.node_count = 16U;
    lo.hop_count = 3U;
    lo.rate_hz = 10000U;
    lo.duration_ms = 50U;
    const auto r_lo = rt.run_sweep_point(lo);

    nexus::rt::SweepConfig hi = lo;
    hi.rate_hz = 200000U;
    const auto r_hi = rt.run_sweep_point(hi);

    TEST_ASSERT_GREATER_THAN_DOUBLE(r_lo.rtt_avg_ns, r_hi.rtt_avg_ns);
    TEST_ASSERT_EQUAL_UINT32(0U, r_lo.openamp_rebuilds);
    TEST_ASSERT_EQUAL_UINT32(0U, r_hi.openamp_rebuilds);
    TEST_ASSERT_GREATER_THAN_UINT64(0U, r_lo.completed_packets);
    rt.shutdown();
}

static void test_freertos_btcm_node_scaling_math(void) {
    constexpr std::uint32_t kBtcmBytes = 61440U;
    constexpr std::uint32_t kBmBase = 14336U;
    constexpr std::uint32_t kBmPerNode = 1152U;
    constexpr std::uint32_t kRtosBase = 24576U;
    constexpr std::uint32_t kRtosPerTask = 1920U;

    const std::uint32_t max_bm = (kBtcmBytes - kBmBase) / kBmPerNode;
    const std::uint32_t max_rtos = (kBtcmBytes - kRtosBase) / kRtosPerTask;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(32U, max_bm);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(16U, max_rtos);
    TEST_ASSERT_LESS_THAN_UINT32(max_bm, max_rtos);
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_saturation_curve_monotonic_knee);
    NEXUS_RUN_TEST(test_freertos_btcm_node_scaling_math);
    return UNITY_END();
}
