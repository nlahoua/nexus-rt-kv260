// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 1: Persistent OpenAMP / VirtIO 1.0 Split Vring Shared-Memory Bus
// Manages 3 physically isolated 32 KiB links initialized ONCE (openamp_rebuilds == 0).
#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include "nexus_openamp.h"

namespace nexus::hw {

class OpenAmpLinkPort {
public:
    OpenAmpLinkPort() noexcept = default;
    ~OpenAmpLinkPort() noexcept;

    OpenAmpLinkPort(const OpenAmpLinkPort&) = delete;
    OpenAmpLinkPort& operator=(const OpenAmpLinkPort&) = delete;

    // Attach to a real physical BRAM/OCM address (Linux /dev/mem O_SYNC) or host-owned 32 KiB buffer.
    bool attach_silicon(std::uint32_t link_id, std::uint64_t phys_addr, bool init_side0) noexcept;
    bool attach_memory(std::uint32_t link_id, NexusOpenAmpShm32K* shm_ptr, bool init_side0) noexcept;
    void detach() noexcept;

    bool is_attached() const noexcept { return shm_ != nullptr; }
    bool is_silicon() const noexcept { return mem_fd_ >= 0; }
    NexusOpenAmpShm32K* raw_shm() noexcept { return shm_; }
    const NexusOpenAmpShm32K* raw_shm() const noexcept { return shm_; }

    // Wire-compliant RPMsg Name-Service announcement (addr 53)
    void announce_ns(bool is_side0, const char* service_name, std::uint32_t ept_addr) noexcept;

    // Non-blocking VirtIO RPMsg TX (dir: side0 -> tx, side1 -> rx)
    bool send_rpmsg(bool from_side0, std::uint32_t src_ept, std::uint32_t dst_ept,
                    const void* payload, std::uint16_t len) noexcept;

    // Non-blocking VirtIO RPMsg RX (dir: side0 <- rx, side1 <- tx)
    bool recv_rpmsg(bool for_side0, std::uint32_t& out_src_ept, std::uint32_t& out_dst_ept,
                    void* out_payload, std::uint16_t max_len, std::uint16_t& out_len) noexcept;

    std::uint32_t tx_queue_depth(bool from_side0) const noexcept;
    std::uint32_t rx_queue_depth(bool for_side0) const noexcept;

    // Double-buffered SeqLock routing table staging & atomic bank flip
    void stage_routing_table(const NexusRoutingTablePod& tbl, std::int32_t force_bank = -1) noexcept;
    void commit_routing_table(std::uint32_t next_bank, std::uint32_t epoch, std::uint32_t cmd_flags) noexcept;
    void send_control_cmd(std::uint32_t epoch, std::uint32_t cmd_flags) noexcept;
    bool read_telemetry(NexusR5TelemetryPod& out) const noexcept;

    // A/B toggle for RX read size: false = 16 B hdr + exact payload (112 B for 96 B pkt), true = legacy 256 B
    void set_full_frame_rx(bool en) noexcept { full_frame_rx_ = en; }
    bool full_frame_rx() const noexcept { return full_frame_rx_; }

    // Linux UIO blocking interrupt support (SPI 89 = nexus_bram0, SPI 90 = nexus_bram1)
    bool open_uio_irq(const char* dev_name_substr) noexcept;
    bool arm_uio_irq() noexcept;
    int  wait_uio_irq(int timeout_ms) noexcept;
    bool has_uio_irq() const noexcept { return uio_fd_ >= 0; }

    std::uint64_t tx_count() const noexcept { return tx_count_; }
    std::uint64_t rx_count() const noexcept { return rx_count_; }
    std::uint64_t full_drops() const noexcept { return full_drops_; }
    std::uint64_t phys_addr() const noexcept { return phys_addr_; }

private:
    NexusOpenAmpShm32K* shm_ = nullptr;
    int mem_fd_ = -1;
    int uio_fd_ = -1;
    std::uint64_t phys_addr_ = 0U;
    bool full_frame_rx_ = false;
    std::uint32_t link_id_ = 0U;
    std::uint16_t tx_avail_shadow_ = 0U;
    std::uint16_t rx_avail_shadow_ = 0U;
    std::uint16_t side0_last_rx_avail_ = 0U;
    std::uint16_t side1_last_tx_avail_ = 0U;
    std::uint64_t tx_count_ = 0U;
    std::uint64_t rx_count_ = 0U;
    std::uint64_t full_drops_ = 0U;
    std::uint32_t cmd_seq_ = 0U;
};

class OpenAmpFabric {
public:
    OpenAmpFabric() = default;

    // Initializes all 3 persistent OpenAMP links (BRAM0, BRAM1, OCM Link 2).
    // Returns true if silicon MMIO succeeded; false indicates Host SIL memory buffers were allocated.
    bool init(bool try_silicon_mmio) noexcept;
    void shutdown() noexcept;

    bool is_silicon() const noexcept { return silicon_mode_; }
    std::uint32_t channel_build_count() const noexcept { return channel_build_count_; }
    std::uint32_t channel_rebuild_count() const noexcept { return channel_rebuild_count_; }

    // Explicit teardown + re-initialization of one or all OpenAMP vring channels (increments rebuild count!)
    bool rebuild_channel(std::uint32_t link_id) noexcept;
    bool rebuild_all_channels() noexcept;
    void set_full_frame_rx_all(bool en) noexcept {
        for (auto& l : links_) l.set_full_frame_rx(en);
    }

    OpenAmpLinkPort& link(std::uint32_t id) noexcept { return links_[id % 3U]; }
    const OpenAmpLinkPort& link(std::uint32_t id) const noexcept { return links_[id % 3U]; }

private:
    bool silicon_mode_ = false;
    std::uint32_t channel_build_count_ = 0U;
    std::uint32_t channel_rebuild_count_ = 0U;
    std::array<OpenAmpLinkPort, 3> links_{};
    std::array<std::unique_ptr<NexusOpenAmpShm32K>, 3> sil_bufs_{};
};

} // namespace nexus::hw
