// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Fixed-Capacity Lock-Free Bounded Ring Queue (Edge / Event Discipline)
// Zero heap allocation, zero overwrite/clear() event loss.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace nexus::rt {

template <typename T, std::size_t Capacity>
class BoundedRingQueue {
    static_assert(Capacity >= 2U, "Capacity must be >= 2");
    static_assert((Capacity & (Capacity - 1U)) == 0U, "Capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable POD");

public:
    static constexpr std::size_t kCapacity = Capacity;
    static constexpr std::size_t kMask = Capacity - 1U;

    bool try_push(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        if ((head - tail) >= Capacity) {
            drops_.fetch_add(1U, std::memory_order_relaxed);
            return false;
        }
        buf_[head & kMask] = item;
        head_.store(head + 1U, std::memory_order_release);
        const std::size_t d = (head + 1U) - tail;
        std::size_t cur_hwm = hwm_.load(std::memory_order_relaxed);
        while (d > cur_hwm && !hwm_.compare_exchange_weak(cur_hwm, d, std::memory_order_relaxed)) {}
        return true;
    }

    bool try_pop(T& out) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        if (tail == head) {
            return false;
        }
        out = buf_[tail & kMask];
        tail_.store(tail + 1U, std::memory_order_release);
        return true;
    }

    std::size_t size() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return (h >= t) ? (h - t) : 0U;
    }

    bool empty() const noexcept { return size() == 0U; }
    bool full() const noexcept { return size() >= Capacity; }
    std::size_t high_watermark() const noexcept { return hwm_.load(std::memory_order_relaxed); }
    std::uint64_t drop_count() const noexcept { return drops_.load(std::memory_order_relaxed); }

    void reset() noexcept {
        head_.store(0U, std::memory_order_relaxed);
        tail_.store(0U, std::memory_order_relaxed);
        hwm_.store(0U, std::memory_order_relaxed);
        drops_.store(0U, std::memory_order_relaxed);
    }

private:
    alignas(64) std::atomic<std::size_t> head_{0U};
    alignas(64) std::atomic<std::size_t> tail_{0U};
    std::atomic<std::size_t> hwm_{0U};
    std::atomic<std::uint64_t> drops_{0U};
    std::array<T, Capacity> buf_{};
};

// Multi-producer single-consumer lock-free ring (for multi-node fan-in -> gateway)
template <typename T, std::size_t Capacity>
class MpscRingQueue {
    static_assert(Capacity >= 2U && (Capacity & (Capacity - 1U)) == 0U, "Power-of-two capacity >= 2");
    static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable POD");

public:
    static constexpr std::size_t kCapacity = Capacity;
    static constexpr std::size_t kMask = Capacity - 1U;

    MpscRingQueue() noexcept {
        for (std::size_t i = 0U; i < Capacity; ++i) {
            seq_[i].store(i, std::memory_order_relaxed);
        }
    }

    bool try_push(const T& item) noexcept {
        std::size_t pos = head_.load(std::memory_order_relaxed);
        for (;;) {
            const std::size_t idx = pos & kMask;
            const std::size_t seq = seq_[idx].load(std::memory_order_acquire);
            const std::ptrdiff_t diff = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos);
            if (diff == 0) {
                if (head_.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed)) {
                    data_[idx] = item;
                    seq_[idx].store(pos + 1U, std::memory_order_release);
                    const std::size_t d = (pos + 1U) - tail_.load(std::memory_order_relaxed);
                    std::size_t cur_hwm = hwm_.load(std::memory_order_relaxed);
                    while (d > cur_hwm && !hwm_.compare_exchange_weak(cur_hwm, d, std::memory_order_relaxed)) {}
                    return true;
                }
            } else if (diff < 0) {
                drops_.fetch_add(1U, std::memory_order_relaxed);
                return false;
            } else {
                pos = head_.load(std::memory_order_relaxed);
            }
        }
    }

    bool try_pop(T& out) noexcept {
        const std::size_t pos = tail_.load(std::memory_order_relaxed);
        const std::size_t idx = pos & kMask;
        const std::size_t seq = seq_[idx].load(std::memory_order_acquire);
        const std::ptrdiff_t diff = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos + 1U);
        if (diff < 0) {
            return false;
        }
        out = data_[idx];
        seq_[idx].store(pos + Capacity, std::memory_order_release);
        tail_.store(pos + 1U, std::memory_order_release);
        return true;
    }

    std::size_t size() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return (h >= t) ? (h - t) : 0U;
    }

    std::size_t high_watermark() const noexcept { return hwm_.load(std::memory_order_relaxed); }
    std::uint64_t drop_count() const noexcept { return drops_.load(std::memory_order_relaxed); }

private:
    alignas(64) std::atomic<std::size_t> head_{0U};
    alignas(64) std::atomic<std::size_t> tail_{0U};
    std::atomic<std::size_t> hwm_{0U};
    std::atomic<std::uint64_t> drops_{0U};
    std::array<std::atomic<std::size_t>, Capacity> seq_{};
    std::array<T, Capacity> data_{};
};

} // namespace nexus::rt
