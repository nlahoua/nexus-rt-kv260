// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Tear-Free Wait-Free SeqLock Latest-Value Slot (Level / Telemetry Discipline)
// Uses word-wise relaxed std::atomic words + acq_rel fences (TSan clean, 0 data races).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace nexus::rt {

template <typename T>
class LatestValueSlot {
    static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable POD");
    static constexpr std::size_t kWords = (sizeof(T) + sizeof(std::uint32_t) - 1U) / sizeof(std::uint32_t);

public:
    LatestValueSlot() noexcept {
        for (auto& w : words_) w.store(0U, std::memory_order_relaxed);
    }

    void write(const T& val) noexcept {
        std::array<std::uint32_t, kWords> tmp{};
        std::memcpy(tmp.data(), &val, sizeof(T));
        const std::uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1U, std::memory_order_relaxed); // odd = write in progress
        std::atomic_thread_fence(std::memory_order_acq_rel);
        for (std::size_t i = 0U; i < kWords; ++i) {
            words_[i].store(tmp[i], std::memory_order_relaxed);
        }
        std::atomic_thread_fence(std::memory_order_acq_rel);
        seq_.store(s + 2U, std::memory_order_release); // even = committed
    }

    bool try_read(T& out, std::uint32_t max_spins = 16U) const noexcept {
        std::array<std::uint32_t, kWords> tmp{};
        for (std::uint32_t attempt = 0U; attempt < max_spins; ++attempt) {
            const std::uint32_t s0 = seq_.load(std::memory_order_acquire);
            if ((s0 & 1U) != 0U) continue;
            for (std::size_t i = 0U; i < kWords; ++i) {
                tmp[i] = words_[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            const std::uint32_t s1 = seq_.load(std::memory_order_acquire);
            if (s0 == s1) {
                std::memcpy(&out, tmp.data(), sizeof(T));
                return true;
            }
        }
        return false;
    }

    std::uint32_t sequence() const noexcept { return seq_.load(std::memory_order_acquire); }

private:
    std::atomic<std::uint32_t> seq_{0U};
    std::array<std::atomic<std::uint32_t>, kWords> words_{};
};

} // namespace nexus::rt
