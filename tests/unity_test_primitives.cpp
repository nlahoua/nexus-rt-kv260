// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <atomic>
#include <cstdint>
#include <thread>

#include "bounded_ring_queue.hpp"
#include "latest_value_slot.hpp"
#include "nexus_abi.h"
#include "nexus_crc32c.h"
#include "staged_config_mailbox.hpp"
#include "unity_cpp.hpp"
#include "wakeup_notifier.hpp"

void setUp(void) {}
void tearDown(void) {}

static void test_bounded_ring_fifo_and_no_overwrite(void) {
    nexus::rt::BoundedRingQueue<std::uint32_t, 8> q;
    TEST_ASSERT_TRUE(q.empty());
    for (std::uint32_t i = 1U; i <= 8U; ++i) {
        TEST_ASSERT_TRUE(q.try_push(i * 10U));
    }
    TEST_ASSERT_TRUE(q.full());
    TEST_ASSERT_FALSE(q.try_push(999U));
    TEST_ASSERT_EQUAL_UINT64(1U, q.drop_count());
    TEST_ASSERT_EQUAL_UINT64(8U, q.high_watermark());

    std::uint32_t v = 0U;
    for (std::uint32_t i = 1U; i <= 8U; ++i) {
        TEST_ASSERT_TRUE(q.try_pop(v));
        TEST_ASSERT_EQUAL_UINT32(i * 10U, v);
    }
    TEST_ASSERT_FALSE(q.try_pop(v));
}

static void test_mpsc_ring_multi_producer(void) {
    nexus::rt::MpscRingQueue<std::uint32_t, 1024> q;
    std::atomic<std::uint64_t> sum_prod{0U};
    std::thread prods[4];
    for (int t = 0; t < 4; ++t) {
        prods[t] = std::thread([&, t]() {
            std::uint64_t local = 0U;
            for (std::uint32_t i = 1U; i <= 200U; ++i) {
                const std::uint32_t val = static_cast<std::uint32_t>(t * 1000 + i);
                while (!q.try_push(val)) { std::this_thread::yield(); }
                local += val;
            }
            sum_prod.fetch_add(local);
        });
    }
    std::uint64_t sum_cons = 0U;
    std::uint32_t got = 0U;
    std::uint32_t v = 0U;
    while (got < 800U) {
        if (q.try_pop(v)) {
            sum_cons += v;
            ++got;
        }
    }
    for (auto& p : prods) p.join();
    TEST_ASSERT_EQUAL_UINT64(sum_prod.load(), sum_cons);
}

static void test_seqlock_tear_free(void) {
    struct Payload { std::uint32_t a, b, c, d; };
    nexus::rt::LatestValueSlot<Payload> slot;
    std::atomic<bool> stop{false};
    std::thread writer([&]() {
        for (std::uint32_t i = 1U; i <= 20000U; ++i) {
            slot.write(Payload{ i, i ^ 0xAAAAAAAAU, i * 3U, ~i });
        }
        stop.store(true);
    });
    std::uint32_t reads = 0U;
    while (!stop.load()) {
        Payload p{};
        if (slot.try_read(p)) {
            if (p.a > 0U) {
                TEST_ASSERT_EQUAL_UINT32(p.a ^ 0xAAAAAAAAU, p.b);
                TEST_ASSERT_EQUAL_UINT32(p.a * 3U, p.c);
                TEST_ASSERT_EQUAL_UINT32(~p.a, p.d);
                ++reads;
            }
        }
    }
    writer.join();
    TEST_ASSERT_GREATER_THAN_UINT32(0U, reads);
}

static void test_staged_config_mailbox_epoch(void) {
    nexus::rt::StagedConfigMailbox<std::uint64_t> mb;
    std::uint32_t seen = 0U;
    std::uint64_t out = 0U;
    TEST_ASSERT_FALSE(mb.poll_update(seen, out));
    mb.publish(0xDEADBEEFCAFEBABEULL, 1U);
    TEST_ASSERT_TRUE(mb.poll_update(seen, out));
    TEST_ASSERT_EQUAL_UINT32(1U, seen);
    TEST_ASSERT_EQUAL_HEX64(0xDEADBEEFCAFEBABEULL, out);
    TEST_ASSERT_FALSE(mb.poll_update(seen, out));
}

static void test_wakeup_coalescing_and_zero_guard(void) {
    nexus::rt::WakeupNotifier wn;
    TEST_ASSERT_FALSE(wn.notify(0U)); // zero bit must never cause spurious OS wake
    TEST_ASSERT_EQUAL_UINT64(0U, wn.os_wake_count());
    TEST_ASSERT_TRUE(wn.notify(1U << 0));  // 0 -> nonzero = OS wake
    TEST_ASSERT_FALSE(wn.notify(1U << 1)); // nonzero -> nonzero = coalesced
    TEST_ASSERT_FALSE(wn.notify(1U << 2));
    TEST_ASSERT_EQUAL_UINT64(1U, wn.os_wake_count());
    TEST_ASSERT_EQUAL_UINT64(2U, wn.coalesced_count());
    TEST_ASSERT_EQUAL_HEX32(0x07U, wn.consume());
    TEST_ASSERT_EQUAL_HEX32(0x00U, wn.peek());
}

static void test_crc32c_known_vector(void) {
    const char msg[] = "123456789";
    TEST_ASSERT_EQUAL_HEX32(0xE3069283U, nexus_crc32c(msg, 9U));
}

int main(void) {
    UNITY_BEGIN();
    NEXUS_RUN_TEST(test_bounded_ring_fifo_and_no_overwrite);
    NEXUS_RUN_TEST(test_mpsc_ring_multi_producer);
    NEXUS_RUN_TEST(test_seqlock_tear_free);
    NEXUS_RUN_TEST(test_staged_config_mailbox_epoch);
    NEXUS_RUN_TEST(test_wakeup_coalescing_and_zero_guard);
    NEXUS_RUN_TEST(test_crc32c_known_vector);
    return UNITY_END();
}
