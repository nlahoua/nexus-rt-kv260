// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <cstring>

#include "openamp_bus.hpp"
#include "unity_cpp.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_openamp_32k_struct_layout_and_ns(void) {
    nexus::hw::OpenAmpFabric fab;
    fab.init(false);
    TEST_ASSERT_EQUAL_UINT32(3U, fab.channel_build_count());
    TEST_ASSERT_EQUAL_UINT32(0U, fab.channel_rebuild_count());

    auto* shm = fab.link(0U).raw_shm();
    TEST_ASSERT_EQUAL_HEX32(NEXUS_OPENAMP_MAGIC, shm->hdr.magic);
    TEST_ASSERT_EQUAL_HEX32(1U, shm->hdr.ns_announced & 1U);

    NexusRpmsgNsMsg ns{};
    std::memcpy(&ns, const_cast<const uint8_t*>(shm->ns_dir), sizeof(ns));
    TEST_ASSERT_EQUAL_STRING("rpmsg-nexus-router", ns.name);
    TEST_ASSERT_EQUAL_UINT32(NEXUS_RPMSG_EPT_ROUTER_A53, ns.addr);
    fab.shutdown();
}

static void test_openamp_vring_full_and_roundtrip(void) {
    nexus::hw::OpenAmpFabric fab;
    fab.init(false);
    auto& l0 = fab.link(0U);

    NexusRoutedPacketPod pkt{};
    for (std::uint32_t i = 0U; i < NEXUS_VRING_NUM_DESC; ++i) {
        pkt.pkt_seq = i + 1U;
        TEST_ASSERT_TRUE(l0.send_rpmsg(true, 200U, 201U, &pkt, sizeof(pkt)));
    }
    TEST_ASSERT_EQUAL_UINT32(NEXUS_VRING_NUM_DESC, l0.tx_queue_depth(true));
    TEST_ASSERT_FALSE(l0.send_rpmsg(true, 200U, 201U, &pkt, sizeof(pkt))); // full ring rejects cleanly
    TEST_ASSERT_EQUAL_UINT64(1U, l0.full_drops());

    for (std::uint32_t i = 0U; i < NEXUS_VRING_NUM_DESC; ++i) {
        std::uint32_t src = 0U, dst = 0U;
        std::uint16_t len = 0U;
        NexusRoutedPacketPod rx{};
        TEST_ASSERT_TRUE(l0.recv_rpmsg(false, src, dst, &rx, sizeof(rx), len));
        TEST_ASSERT_EQUAL_UINT32(200U, src);
        TEST_ASSERT_EQUAL_UINT32(201U, dst);
        TEST_ASSERT_EQUAL_UINT16(sizeof(pkt), len);
        TEST_ASSERT_EQUAL_UINT32(i + 1U, rx.pkt_seq);
    }
    TEST_ASSERT_EQUAL_UINT32(0U, l0.tx_queue_depth(true));
    fab.shutdown();
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_openamp_32k_struct_layout_and_ns);
    NEXUS_RUN_TEST(test_openamp_vring_full_and_roundtrip);
    return UNITY_END();
}
