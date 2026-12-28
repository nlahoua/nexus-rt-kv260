// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — 0 -> !=0 Coalesced Wakeup Notifier
// Guarantees at most one OS wakeup per drain epoch (no lost wakeups, ignores bit == 0).
#pragma once

#include <atomic>
#include <cstdint>

namespace nexus::rt {

class WakeupNotifier {
public:
    bool notify(std::uint32_t wake_bit) noexcept {
        if (wake_bit == 0U) {
            return false;
        }
        const std::uint32_t prev = mask_.fetch_or(wake_bit, std::memory_order_release);
        if (prev == 0U) {
            os_wakes_.fetch_add(1U, std::memory_order_relaxed);
            return true;
        }
        coalesced_.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }

    std::uint32_t consume() noexcept {
        return mask_.exchange(0U, std::memory_order_acq_rel);
    }

    std::uint32_t peek() const noexcept {
        return mask_.load(std::memory_order_acquire);
    }

    std::uint64_t os_wake_count() const noexcept { return os_wakes_.load(std::memory_order_relaxed); }
    std::uint64_t coalesced_count() const noexcept { return coalesced_.load(std::memory_order_relaxed); }

    void reset_stats() noexcept {
        os_wakes_.store(0U, std::memory_order_relaxed);
        coalesced_.store(0U, std::memory_order_relaxed);
    }

private:
    std::atomic<std::uint32_t> mask_{0U};
    std::atomic<std::uint64_t> os_wakes_{0U};
    std::atomic<std::uint64_t> coalesced_{0U};
};

} // namespace nexus::rt
