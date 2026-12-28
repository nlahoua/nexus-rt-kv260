// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Zero-Overhead C++20 Dual-R5F OpenAMP & Dynamic Bitmask/Table Router Core
// Compiles identically for:
//   1) Cortex-R5F Zero-Wait TCM (-fno-exceptions -fno-rtti -nostdlib, 0 heap)
//   2) Host/A53 SIL Multi-Core Simulation & Lean 4 Equivalence Verification
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nexus_abi.h"
#include "nexus_openamp.h"

namespace nexus::r5 {

struct R5RouterHooks {
    volatile uint32_t* prof_mmio = nullptr; // LPD 0x8000_0000 (optional on host)
    NexusOpenAmpShm32K* link_a53 = nullptr; // BRAM_CH0 (core0) or BRAM_CH1 (core1)
    NexusOpenAmpShm32K* link_peer = nullptr; // OCM Link 2 (0xFFFE_0000)
    uint64_t (*read_pl_ticks_fn)() = nullptr;
    void (*kick_a53_fn)() = nullptr;
    void (*kick_peer_r5_fn)() = nullptr;
};

struct LocalPktRing {
    static constexpr uint32_t kCap = 16U;
    static constexpr uint32_t kMask = kCap - 1U;
    NexusRoutedPacketPod buf[kCap]{};
    uint32_t head = 0U;
    uint32_t tail = 0U;
    uint32_t hwm = 0U;
    uint32_t drops = 0U;

    bool push(const NexusRoutedPacketPod& p) noexcept {
        if ((head - tail) >= kCap) {
            ++drops;
            return false;
        }
        buf[head & kMask] = p;
        ++head;
        const uint32_t d = head - tail;
        if (d > hwm) hwm = d;
        return true;
    }

    bool pop(NexusRoutedPacketPod& out) noexcept {
        if (tail == head) return false;
        out = buf[tail & kMask];
        ++tail;
        return true;
    }

    uint32_t size() const noexcept { return head - tail; }
    void reset() noexcept { head = 0U; tail = 0U; hwm = 0U; drops = 0U; }
};

class R5DynamicRouterNode {
public:
    void init(uint32_t core_id, uint32_t os_mode, const R5RouterHooks& hooks) noexcept;
    void set_footprint(uint32_t btcm_used_b, uint32_t stack_hwm_b, uint32_t active_tasks) noexcept;

    // Polls control plane (double-buffered routing table staging & atomic epoch commit)
    void poll_control() noexcept;

    // Services persistent OpenAMP vrings (A53 link & direct inter-R5 OCM link) + local node rings
    // Returns number of packets forwarded/completed in this step.
    uint32_t step_router(uint32_t budget = 16U) noexcept;

    // Processes one packet through the dynamic bitmask/table forwarding state machine.
    // Returns true if handled locally or forwarded over persistent OpenAMP link without teardown.
    bool forward_packet(NexusRoutedPacketPod& pkt, bool came_from_peer_r5) noexcept;

    void publish_telemetry() noexcept;
    void record_ctx_switch_pl(uint32_t dur_pl_cyc) noexcept;
    void set_cpu_busy_pm(uint32_t pm) noexcept { telem_.r5_cpu_busy_pm = pm; }
    void set_worker_stats(uint32_t exec_cnt, uint32_t seen_mask) noexcept {
        worker_exec_count_ = exec_cnt;
        worker_seen_mask_ = seen_mask;
    }
    bool take_stats_cleared() noexcept {
        const bool v = stats_just_cleared_;
        stats_just_cleared_ = false;
        return v;
    }
    bool has_pending_work() const noexcept;
    bool halt_requested() const noexcept { return halt_requested_; }

    const NexusRoutingTablePod& active_table() const noexcept { return active_tbl_; }
    const NexusRoutingTablePod& staged_table() const noexcept { return staged_tbl_; }
    bool has_staged_table() const noexcept { return has_staged_; }
    const NexusR5TelemetryPod& telemetry() const noexcept { return telem_; }
    uint32_t openamp_rebuilds() const noexcept { return telem_.openamp_rebuilds; }
    uint32_t local_queue_depth() const noexcept { return local_q_.size(); }
    uint32_t vring_tx_drops() const noexcept { return vring_tx_drops_; }
    uint32_t crc_errors() const noexcept { return crc_errors_; }

private:
    bool send_vring(NexusOpenAmpShm32K* shm, bool use_tx_ring, uint16_t& avail_shadow,
                    uint32_t src_ept, uint32_t dst_ept, const NexusRoutedPacketPod& pkt) noexcept;
    bool recv_vring(NexusOpenAmpShm32K* shm, bool use_tx_ring, uint16_t& last_avail,
                    NexusRoutedPacketPod& out_pkt) noexcept;
    void stamp_hop(NexusRoutedPacketPod& pkt) noexcept;
    uint64_t now_pl() const noexcept;
    void prof_update_queues() noexcept;

    uint32_t core_id_ = 0U;      // 0 = R5F_0, 1 = R5F_1
    uint32_t os_mode_ = 0U;      // 0 = BM, 1 = FreeRTOS V10.6.1
    uint8_t  my_domain_ = NEXUS_DOM_R5F0;
    uint64_t my_dom_mask_ = NEXUS_MASK_R5F0;
    R5RouterHooks hooks_{};

    NexusRoutingTablePod active_tbl_{};
    NexusRoutingTablePod staged_tbl_{};
    bool has_staged_ = false;
    bool stats_just_cleared_ = false;
    bool halt_requested_ = false;
    NexusR5TelemetryPod telem_{};
    LocalPktRing local_q_{};

    uint32_t last_cmd_seq_ = 0U;
    uint32_t telem_seq_ = 0U;
    uint16_t a53_tx_avail_ = 0U;
    uint16_t a53_rx_last_ = 0U;
    uint16_t peer_tx_avail_ = 0U;
    uint16_t peer_rx_last_ = 0U;
    uint32_t step_calls_ = 0U;
    uint32_t vring_tx_drops_ = 0U;
    uint32_t crc_errors_ = 0U;
    uint32_t worker_exec_count_ = 0U;
    uint32_t worker_seen_mask_ = 0U;
    int32_t  pid_integ_ = 0;
    int32_t  pid_prev_err_ = 0;

    // Extended evaluation runtime modes (no ABI break, zero heap)
    bool     ocm_stress_active_ = false;
    uint32_t ocm_stress_target_ = 0U;
    uint32_t ocm_stress_sent_ = 0U;
    uint32_t ocm_stress_done_ = 0U;
    uint64_t ocm_stress_t0_ = 0ULL;

    bool     r5_tx_gen_active_ = false;
    uint32_t r5_tx_gen_limit_ = 0U;
    uint32_t r5_tx_gen_sent_ = 0U;
    uint32_t r5_tx_gen_seq_ = 0U;

    uint32_t owd_rx_count_ = 0U;
    uint32_t owd_max_cyc_ = 0U;
};

} // namespace nexus::r5
