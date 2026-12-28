// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "openamp_bus.hpp"

#include <cstdio>
#include <cstring>

#include "nexus_dev_mmio.h"
#include "nexus_hw_regs.h"

#if defined(__linux__)
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace nexus::hw {

OpenAmpLinkPort::~OpenAmpLinkPort() noexcept {
    detach();
}

static void init_vring_channel(NexusVringChannel32* vc, bool zero_buffers) noexcept {
    if (zero_buffers) {
        nexus_dev_zero32(vc, sizeof(NexusVringChannel32));
    }
    for (std::uint32_t i = 0U; i < NEXUS_VRING_NUM_DESC; ++i) {
        vc->desc[i].addr = static_cast<std::uint64_t>(i * NEXUS_RPMSG_BUF_SIZE);
        vc->desc[i].len = NEXUS_RPMSG_BUF_SIZE;
        vc->desc[i].flags = NEXUS_VRING_DESC_F_WRITE;
        vc->desc[i].next = static_cast<std::uint16_t>((i + 1U) % NEXUS_VRING_NUM_DESC);
    }
    vc->avail.flags = 0U;
    vc->avail.idx = 0U;
    vc->used.flags = 0U;
    vc->used.idx = 0U;
    nexus_dmb();
}

bool OpenAmpLinkPort::attach_silicon(std::uint32_t link_id, std::uint64_t phys_addr, bool init_side0) noexcept {
    detach();
#if defined(__linux__)
    const int fd = ::open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) return false;
    void* p = ::mmap(nullptr, NEXUS_SHM_TOTAL_BYTES, PROT_READ | PROT_WRITE,
                     MAP_SHARED, fd, static_cast<off_t>(phys_addr));
    if (p == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    mem_fd_ = fd;
    phys_addr_ = phys_addr;
    shm_ = static_cast<NexusOpenAmpShm32K*>(p);
    link_id_ = link_id;
    if (init_side0 && shm_->hdr.magic != NEXUS_OPENAMP_MAGIC) {
        nexus_dev_zero32(&shm_->hdr, sizeof(NexusLinkShmHeader));
        shm_->hdr.magic = NEXUS_OPENAMP_MAGIC;
        shm_->hdr.version = NEXUS_ABI_VERSION;
        shm_->hdr.link_id = link_id;
        init_vring_channel(&shm_->tx, true);
        init_vring_channel(&shm_->rx, true);
        tx_avail_shadow_ = 0U;
        rx_avail_shadow_ = 0U;
        side0_last_rx_avail_ = 0U;
        side1_last_tx_avail_ = 0U;
        cmd_seq_ = 0U;
        announce_ns(true, "rpmsg-nexus-router", NEXUS_RPMSG_EPT_ROUTER_A53);
    } else {
        // Non-destructive attach to an already-initialized / live OpenAMP link
        tx_avail_shadow_ = shm_->tx.avail.idx;
        rx_avail_shadow_ = shm_->rx.avail.idx;
        side0_last_rx_avail_ = shm_->rx.avail.idx;
        side1_last_tx_avail_ = shm_->tx.avail.idx;
        shm_->rx.used.idx = side0_last_rx_avail_;
        cmd_seq_ = shm_->hdr.host_cmd_seq;
        nexus_dmb();
        if (init_side0 && (shm_->hdr.ns_announced & 1U) == 0U) {
            announce_ns(true, "rpmsg-nexus-router", NEXUS_RPMSG_EPT_ROUTER_A53);
        }
    }
    return true;
#else
    (void)link_id; (void)phys_addr; (void)init_side0;
    return false;
#endif
}

bool OpenAmpLinkPort::attach_memory(std::uint32_t link_id, NexusOpenAmpShm32K* shm_ptr, bool init_side0) noexcept {
    detach();
    if (shm_ptr == nullptr) return false;
    shm_ = shm_ptr;
    link_id_ = link_id;
    if (init_side0) {
        nexus_dev_zero32(shm_, sizeof(NexusOpenAmpShm32K));
        shm_->hdr.magic = NEXUS_OPENAMP_MAGIC;
        shm_->hdr.version = NEXUS_ABI_VERSION;
        shm_->hdr.link_id = link_id;
        init_vring_channel(&shm_->tx, false);
        init_vring_channel(&shm_->rx, false);
        announce_ns(true, "rpmsg-nexus-router", NEXUS_RPMSG_EPT_ROUTER_A53);
    }
    tx_avail_shadow_ = shm_->tx.avail.idx;
    rx_avail_shadow_ = shm_->rx.avail.idx;
    side0_last_rx_avail_ = shm_->rx.avail.idx;
    side1_last_tx_avail_ = shm_->tx.avail.idx;
    return true;
}

void OpenAmpLinkPort::detach() noexcept {
#if defined(__linux__)
    if (mem_fd_ >= 0 && shm_ != nullptr) {
        ::munmap(shm_, NEXUS_SHM_TOTAL_BYTES);
    }
    if (mem_fd_ >= 0) {
        ::close(mem_fd_);
        mem_fd_ = -1;
    }
    if (uio_fd_ >= 0) {
        ::close(uio_fd_);
        uio_fd_ = -1;
    }
#endif
    shm_ = nullptr;
    phys_addr_ = 0U;
}

bool OpenAmpLinkPort::open_uio_irq(const char* dev_name_substr) noexcept {
#if defined(__linux__)
    if (uio_fd_ >= 0) {
        ::close(uio_fd_);
        uio_fd_ = -1;
    }
    if (dev_name_substr == nullptr) return false;
    DIR* d = ::opendir("/sys/class/uio");
    if (!d) return false;
    int found_fd = -1;
    while (struct dirent* de = ::readdir(d)) {
        if (std::strncmp(de->d_name, "uio", 3) != 0) continue;
        char npath[256], nm[128]{};
        std::snprintf(npath, sizeof(npath), "/sys/class/uio/%.32s/name", de->d_name);
        const int nfd = ::open(npath, O_RDONLY);
        if (nfd < 0) continue;
        const ssize_t nr = ::read(nfd, nm, sizeof(nm) - 1U);
        ::close(nfd);
        if (nr > 0 && std::strstr(nm, dev_name_substr) != nullptr) {
            char dpath[128];
            std::snprintf(dpath, sizeof(dpath), "/dev/%.32s", de->d_name);
            found_fd = ::open(dpath, O_RDWR);
            if (found_fd >= 0) break;
        }
    }
    ::closedir(d);
    uio_fd_ = found_fd;
    return (uio_fd_ >= 0);
#else
    (void)dev_name_substr;
    return false;
#endif
}

bool OpenAmpLinkPort::arm_uio_irq() noexcept {
#if defined(__linux__)
    if (uio_fd_ < 0) return false;
    const std::uint32_t enable = 1U;
    return (::write(uio_fd_, &enable, sizeof(enable)) == static_cast<ssize_t>(sizeof(enable)));
#else
    return false;
#endif
}

int OpenAmpLinkPort::wait_uio_irq(int timeout_ms) noexcept {
#if defined(__linux__)
    if (uio_fd_ < 0) return -1;
    struct pollfd pfd{};
    pfd.fd = uio_fd_;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, timeout_ms);
    if (rc > 0 && (pfd.revents & POLLIN) != 0) {
        std::uint32_t cnt = 0U;
        const ssize_t nr = ::read(uio_fd_, &cnt, sizeof(cnt));
        return (nr == static_cast<ssize_t>(sizeof(cnt))) ? 1 : -1;
    }
    return rc; // 0 = timeout, <0 = error
#else
    (void)timeout_ms;
    return -1;
#endif
}

void OpenAmpLinkPort::announce_ns(bool is_side0, const char* service_name, std::uint32_t ept_addr) noexcept {
    if (shm_ == nullptr || service_name == nullptr) return;
    const std::size_t off = is_side0 ? 0U : 64U;
    NexusRpmsgNsMsg msg{};
    std::size_t n = 0U;
    while (service_name[n] != '\0' && n < 31U) {
        msg.name[n] = service_name[n];
        ++n;
    }
    msg.addr = ept_addr;
    msg.flags = NEXUS_RPMSG_NS_CREATE;
    nexus_dev_copy_to32(&shm_->ns_dir[off], &msg, sizeof(msg));
    shm_->hdr.ns_announced |= is_side0 ? 1U : 2U;
    nexus_dmb();
}

bool OpenAmpLinkPort::send_rpmsg(bool from_side0, std::uint32_t src_ept, std::uint32_t dst_ept,
                                 const void* payload, std::uint16_t len) noexcept {
    if (shm_ == nullptr || len > (NEXUS_RPMSG_BUF_SIZE - sizeof(NexusRpmsgHdr))) return false;
    NexusVringChannel32* vc = from_side0 ? &shm_->tx : &shm_->rx;
    std::uint16_t& avail_shadow = from_side0 ? tx_avail_shadow_ : rx_avail_shadow_;
    const std::uint16_t used_idx = vc->used.idx;
    const std::uint16_t in_flight = static_cast<std::uint16_t>(avail_shadow - used_idx);
    if (in_flight >= NEXUS_VRING_NUM_DESC) {
        ++full_drops_;
        return false;
    }
    const std::uint16_t slot = static_cast<std::uint16_t>(avail_shadow & (NEXUS_VRING_NUM_DESC - 1U));
    std::uint8_t frame[NEXUS_RPMSG_BUF_SIZE];
    std::memset(frame, 0, sizeof(frame));
    NexusRpmsgHdr hdr{};
    hdr.src = src_ept;
    hdr.dst = dst_ept;
    hdr.reserved = 0U;
    hdr.len = len;
    hdr.flags = 0U;
    std::memcpy(frame, &hdr, sizeof(hdr));
    if (payload != nullptr && len > 0U) {
        std::memcpy(frame + sizeof(hdr), payload, len);
    }
    const std::size_t copy_bytes = ((sizeof(hdr) + len + 3U) & ~3U);
    nexus_dev_copy_to32(vc->buf[slot], frame, copy_bytes);
    vc->desc[slot].len = static_cast<std::uint32_t>(sizeof(hdr) + len);
    vc->avail.ring[slot] = slot;
    nexus_dmb();
    ++avail_shadow;
    vc->avail.idx = avail_shadow;
    nexus_dmb();
    ++tx_count_;
    return true;
}

bool OpenAmpLinkPort::recv_rpmsg(bool for_side0, std::uint32_t& out_src_ept, std::uint32_t& out_dst_ept,
                                 void* out_payload, std::uint16_t max_len, std::uint16_t& out_len) noexcept {
    if (shm_ == nullptr) return false;
    NexusVringChannel32* vc = for_side0 ? &shm_->rx : &shm_->tx;
    std::uint16_t& last_avail = for_side0 ? side0_last_rx_avail_ : side1_last_tx_avail_;
    const std::uint16_t cur_avail = vc->avail.idx;
    if (cur_avail == last_avail) {
        return false;
    }
    nexus_dmb();
    const std::uint16_t slot = static_cast<std::uint16_t>(vc->avail.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)] &
                                                          (NEXUS_VRING_NUM_DESC - 1U));
    std::uint8_t frame[NEXUS_RPMSG_BUF_SIZE];
    NexusRpmsgHdr hdr{};
    std::uint16_t n = 0U;
    if (full_frame_rx_) {
        nexus_dev_copy_from32(frame, vc->buf[slot], NEXUS_RPMSG_BUF_SIZE);
        std::memcpy(&hdr, frame, sizeof(hdr));
        n = (hdr.len <= max_len && hdr.len <= (NEXUS_RPMSG_BUF_SIZE - sizeof(hdr)))
                ? hdr.len
                : 0U;
        if (out_payload != nullptr && n > 0U) {
            std::memcpy(out_payload, frame + sizeof(hdr), n);
        }
    } else {
        // Optimized MMIO RX: read only 16 B RPMsg header + exact payload words (112 B for 96 B pkt vs 256 B!)
        // Read into uint32_t-aligned stack buffer first to satisfy strict aliasing under GCC -O2/-O3.
        std::uint32_t hdr_w[sizeof(NexusRpmsgHdr) / 4U]{};
        nexus_dev_copy_from32(hdr_w, vc->buf[slot], sizeof(hdr_w));
        std::memcpy(&hdr, hdr_w, sizeof(hdr));
        n = (hdr.len <= max_len && hdr.len <= (NEXUS_RPMSG_BUF_SIZE - sizeof(hdr)))
                ? hdr.len
                : 0U;
        if (out_payload != nullptr && n > 0U) {
            const std::size_t copy_bytes = (static_cast<std::size_t>(n) + 3U) & ~3U;
            std::uint32_t pay_w[NEXUS_RPMSG_BUF_SIZE / 4U]{};
            nexus_dev_copy_from32(pay_w, vc->buf[slot] + sizeof(hdr), copy_bytes);
            std::memcpy(out_payload, pay_w, n);
        }
    }
    out_src_ept = hdr.src;
    out_dst_ept = hdr.dst;
    out_len = n;
    vc->used.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)].id = slot;
    vc->used.ring[last_avail & (NEXUS_VRING_NUM_DESC - 1U)].len = static_cast<std::uint32_t>(sizeof(hdr) + n);
    nexus_dmb();
    ++last_avail;
    vc->used.idx = last_avail;
    nexus_dmb();
    ++rx_count_;
    return true;
}

std::uint32_t OpenAmpLinkPort::tx_queue_depth(bool from_side0) const noexcept {
    if (shm_ == nullptr) return 0U;
    const NexusVringChannel32* vc = from_side0 ? &shm_->tx : &shm_->rx;
    for (int tries = 0; tries < 3; ++tries) {
        const std::uint16_t a = vc->avail.idx;
        const std::uint16_t u = vc->used.idx;
        const std::uint16_t d = static_cast<std::uint16_t>(a - u);
        if (d <= NEXUS_VRING_NUM_DESC) return static_cast<std::uint32_t>(d);
    }
    return 0U;
}

std::uint32_t OpenAmpLinkPort::rx_queue_depth(bool for_side0) const noexcept {
    if (shm_ == nullptr) return 0U;
    const NexusVringChannel32* vc = for_side0 ? &shm_->rx : &shm_->tx;
    for (int tries = 0; tries < 3; ++tries) {
        const std::uint16_t a = vc->avail.idx;
        const std::uint16_t u = vc->used.idx;
        const std::uint16_t d = static_cast<std::uint16_t>(a - u);
        if (d <= NEXUS_VRING_NUM_DESC) return static_cast<std::uint32_t>(d);
    }
    return 0U;
}

void OpenAmpLinkPort::stage_routing_table(const NexusRoutingTablePod& tbl, std::int32_t force_bank) noexcept {
    if (shm_ == nullptr) return;
    const std::uint32_t write_bank = (force_bank >= 0)
                                         ? (static_cast<std::uint32_t>(force_bank) & 1U)
                                         : ((shm_->hdr.active_bank ^ 1U) & 1U);
    const std::uint32_t s = shm_->hdr.table_seqlock;
    shm_->hdr.table_seqlock = s + 1U; // odd = write in progress
    nexus_dmb();
    nexus_dev_copy_to32(&shm_->hdr.table_bank[write_bank], &tbl, sizeof(tbl));
    shm_->hdr.staged_epoch = tbl.epoch;
    nexus_dmb();
    shm_->hdr.table_seqlock = s + 2U; // even = committed
    nexus_dmb();
}

void OpenAmpLinkPort::commit_routing_table(std::uint32_t next_bank, std::uint32_t epoch, std::uint32_t cmd_flags) noexcept {
    if (shm_ == nullptr) return;
    shm_->hdr.staged_epoch = epoch;
    shm_->hdr.active_bank = next_bank & 1U;
    shm_->hdr.host_cmd_flags = cmd_flags;
    nexus_dmb();
    shm_->hdr.host_cmd_seq = shm_->hdr.host_cmd_seq + 1U;
    nexus_dmb();
}

void OpenAmpLinkPort::send_control_cmd(std::uint32_t epoch, std::uint32_t cmd_flags) noexcept {
    if (shm_ == nullptr) return;
    shm_->hdr.staged_epoch = epoch;
    shm_->hdr.host_cmd_flags = cmd_flags;
    nexus_dmb();
    shm_->hdr.host_cmd_seq = shm_->hdr.host_cmd_seq + 1U;
    nexus_dmb();
}

bool OpenAmpLinkPort::read_telemetry(NexusR5TelemetryPod& out) const noexcept {
    if (shm_ == nullptr) return false;
    for (int tries = 0; tries < 8; ++tries) {
        const std::uint32_t s0 = shm_->hdr.telem_seqlock;
        if ((s0 & 1U) != 0U) continue;
        nexus_dev_copy_from32(&out, &shm_->hdr.telem, sizeof(out));
        nexus_dmb();
        const std::uint32_t s1 = shm_->hdr.telem_seqlock;
        if (s0 == s1) {
            return (out.magic == NEXUS_TELEM_MAGIC);
        }
    }
    return false;
}

bool OpenAmpFabric::init(bool try_silicon_mmio) noexcept {
    const bool is_reinit = (channel_build_count_ > 0U);
    shutdown();
    bool ok_sil = false;
    if (try_silicon_mmio) {
        if (links_[0].attach_silicon(0U, NEXUS_FPD_BRAM0_BASE, true) &&
            links_[1].attach_silicon(1U, NEXUS_FPD_BRAM1_BASE, true) &&
            links_[2].attach_silicon(2U, NEXUS_OCM_LINK2_BASE, true)) {
            ok_sil = true;
        } else {
            links_[0].detach();
            links_[1].detach();
            links_[2].detach();
        }
    }
    silicon_mode_ = ok_sil;
    if (!ok_sil) {
        for (std::uint32_t i = 0U; i < 3U; ++i) {
            sil_bufs_[i] = std::make_unique<NexusOpenAmpShm32K>();
            links_[i].attach_memory(i, sil_bufs_[i].get(), true);
        }
    }
    if (is_reinit) {
        channel_rebuild_count_ += 3U;
    }
    channel_build_count_ += 3U;
    return ok_sil;
}

bool OpenAmpFabric::rebuild_channel(std::uint32_t link_id) noexcept {
    const std::uint32_t id = link_id % 3U;
    const std::uint64_t addrs[3] = { NEXUS_FPD_BRAM0_BASE, NEXUS_FPD_BRAM1_BASE, NEXUS_OCM_LINK2_BASE };
    bool ok = false;
    if (silicon_mode_) {
        links_[id].detach();
        ok = links_[id].attach_silicon(id, addrs[id], true);
        if (ok && links_[id].raw_shm() != nullptr) {
            // Force full vring teardown + re-initialization + NS re-announcement
            auto* shm = links_[id].raw_shm();
            shm->hdr.magic = 0U;
            nexus_dmb();
            links_[id].detach();
            ok = links_[id].attach_silicon(id, addrs[id], true);
        }
    } else {
        links_[id].detach();
        sil_bufs_[id] = std::make_unique<NexusOpenAmpShm32K>();
        ok = links_[id].attach_memory(id, sil_bufs_[id].get(), true);
    }
    if (ok) {
        ++channel_rebuild_count_;
    }
    return ok;
}

bool OpenAmpFabric::rebuild_all_channels() noexcept {
    bool all_ok = true;
    for (std::uint32_t i = 0U; i < 3U; ++i) {
        all_ok = rebuild_channel(i) && all_ok;
    }
    return all_ok;
}

void OpenAmpFabric::shutdown() noexcept {
    for (auto& l : links_) l.detach();
    for (auto& b : sil_bufs_) b.reset();
    silicon_mode_ = false;
}

} // namespace nexus::hw
