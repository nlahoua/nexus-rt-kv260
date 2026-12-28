// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Double-Buffered Epoch Staged Config Mailbox (Config Discipline)
// Atomic bank flip publishes routing table updates in O(1) without tearing.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>

namespace nexus::rt {

template <typename CfgPod>
class StagedConfigMailbox {
    static_assert(std::is_trivially_copyable_v<CfgPod>, "CfgPod must be trivially copyable POD");

public:
    void publish(const CfgPod& cfg, std::uint32_t next_epoch) noexcept {
        const std::uint32_t write_idx = (active_idx_.load(std::memory_order_relaxed) ^ 1U) & 1U;
        banks_[write_idx] = cfg;
        epoch_.store(next_epoch, std::memory_order_release);
        active_idx_.store(write_idx, std::memory_order_release);
    }

    bool poll_update(std::uint32_t& last_seen_epoch, CfgPod& out_cfg) const noexcept {
        const std::uint32_t ep = epoch_.load(std::memory_order_acquire);
        if (ep == last_seen_epoch) {
            return false;
        }
        const std::uint32_t idx = active_idx_.load(std::memory_order_acquire) & 1U;
        out_cfg = banks_[idx];
        last_seen_epoch = ep;
        return true;
    }

    const CfgPod& active() const noexcept {
        return banks_[active_idx_.load(std::memory_order_acquire) & 1U];
    }

    std::uint32_t current_epoch() const noexcept {
        return epoch_.load(std::memory_order_acquire);
    }

private:
    std::array<CfgPod, 2> banks_{};
    std::atomic<std::uint32_t> active_idx_{0U};
    std::atomic<std::uint32_t> epoch_{0U};
};

} // namespace nexus::rt
