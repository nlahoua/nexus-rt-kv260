// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Cortex-R5F Bare-Metal Router Firmware (R5F_0 & R5F_1 Zero-Wait TCM)
#include <stdint.h>

#include "nexus_dev_mmio.h"
#include "nexus_hw_regs.h"
#include "nexus_r5_router.hpp"
#include "r5_gic_pl390.h"

#ifndef NEXUS_CORE_ID
#define NEXUS_CORE_ID 0
#endif

#if NEXUS_CORE_ID == 0
static constexpr uint32_t kMyBramBase = NEXUS_LPD_BRAM0_BASE;
static constexpr uint32_t kMyKickA53Ch = NEXUS_IRQ_CH_R5F0_TO_A53;
static constexpr uint32_t kMyKickPeerCh = NEXUS_IRQ_CH_TO_R5F1_DB;
static constexpr uint32_t kMyDbCh = NEXUS_IRQ_CH_TO_R5F0_DB;
static constexpr uint32_t kMyDbGicId = NEXUS_RPU_GIC_TO_R5F0_DB;
static constexpr uint8_t  kMyCpuMask = 0x01U;
static constexpr uint32_t kMyProfCpu = NEXUS_CPU_PROF_R5F0;
#else
static constexpr uint32_t kMyBramBase = NEXUS_LPD_BRAM1_BASE;
static constexpr uint32_t kMyKickA53Ch = NEXUS_IRQ_CH_R5F1_TO_A53;
static constexpr uint32_t kMyKickPeerCh = NEXUS_IRQ_CH_TO_R5F0_DB;
static constexpr uint32_t kMyDbCh = NEXUS_IRQ_CH_TO_R5F1_DB;
static constexpr uint32_t kMyDbGicId = NEXUS_RPU_GIC_TO_R5F1_DB;
static constexpr uint8_t  kMyCpuMask = 0x02U;
static constexpr uint32_t kMyProfCpu = NEXUS_CPU_PROF_R5F1;
#endif

/* Standard OpenAMP remoteproc resource table */
typedef struct {
    uint32_t ver, num, res0, res1, offset[1];
    uint32_t vdev_type, vdev_id, vdev_notifyid, vdev_dfeatures, vdev_gfeatures, vdev_cfg_len;
    uint8_t  vdev_status, vdev_num_vrings, vdev_res[2];
    uint32_t vr0_da, vr0_align, vr0_num, vr0_notifyid, vr0_res;
    uint32_t vr1_da, vr1_align, vr1_num, vr1_notifyid, vr1_res;
} __attribute__((packed, aligned(16))) NexusRscTable;

__attribute__((section(".rodata.rsc_table"), used))
static const NexusRscTable g_rsc_table = {
    1U, 1U, 0U, 0U, { 20U },
    7U, 7U, 31U, 1U, 0U, 0U,
    0U, 2U, { 0U, 0U },
    0xFFFFFFFFU, 4096U, NEXUS_VRING_NUM_DESC, 1U, 0U,
    0xFFFFFFFFU, 4096U, NEXUS_VRING_NUM_DESC, 2U, 0U
};

__attribute__((section(".nexus_mbox"), used))
static volatile uint32_t g_mbox_status[64];

static nexus::r5::R5DynamicRouterNode g_router{};
static volatile uint32_t g_db_fired = 0U;

static void kick_a53_cb() {
    auto* p = reinterpret_cast<volatile uint32_t*>(NEXUS_LPD_PROF_BASE);
    nexus_mmio_w32(p, NEXUS_IRQ_CTRL(kMyKickA53Ch), NEXUS_IRQ_CTRL_SW_FIRE);
}

static void kick_peer_cb() {
    auto* p = reinterpret_cast<volatile uint32_t*>(NEXUS_LPD_PROF_BASE);
#if NEXUS_CORE_ID == 0
    nexus_mmio_w32(p, NEXUS_REG_DOORBELL_SRC_R5F1, NEXUS_DB_SRC_PEER_R5);
#else
    nexus_mmio_w32(p, NEXUS_REG_DOORBELL_SRC_R5F0, NEXUS_DB_SRC_PEER_R5);
#endif
    nexus_mmio_w32(p, NEXUS_IRQ_CTRL(kMyKickPeerCh), NEXUS_IRQ_CTRL_SW_FIRE);
}

extern "C" void nexus_r5_irq_dispatch(void) {
    const uint32_t iar = nexus_r5_gic_ack();
    const uint32_t id = iar & 0x3FFU;
    if (id == kMyDbGicId) {
        auto* p = reinterpret_cast<volatile uint32_t*>(NEXUS_LPD_PROF_BASE);
        nexus_mmio_w32(p, NEXUS_IRQ_ACK(kMyDbCh), 1U);
        g_db_fired = 1U;
    }
    if (id < 1020U) nexus_r5_gic_eoi(iar);
}

extern "C" void nexus_r5_enable_irq(void);
extern "C" void nexus_r5_wfi(void);

extern "C" int main(void) {
    auto* prof = reinterpret_cast<volatile uint32_t*>(NEXUS_LPD_PROF_BASE);
    g_mbox_status[0] = NEXUS_TELEM_MAGIC;
    g_mbox_status[1] = NEXUS_CORE_ID;
    g_mbox_status[2] = 0U; /* BareMetal */

    nexus::r5::R5RouterHooks hk{};
    hk.prof_mmio = prof;
    hk.link_a53 = reinterpret_cast<NexusOpenAmpShm32K*>(kMyBramBase);
    hk.link_peer = reinterpret_cast<NexusOpenAmpShm32K*>(NEXUS_OCM_LINK2_BASE);
    hk.kick_a53_fn = &kick_a53_cb;
    hk.kick_peer_r5_fn = &kick_peer_cb;

    g_router.init(NEXUS_CORE_ID, 0U, hk);
    g_router.set_footprint(16384U, 1024U, 1U);

    nexus_r5_gic_init_spi(kMyDbGicId, kMyCpuMask, 0xA0U);
    nexus_r5_enable_irq();

    for (;;) {
        if (g_router.halt_requested()) {
            __asm__ volatile("cpsid i" ::: "memory");
            for (;;) { nexus_r5_wfi(); }
        }
        const uint32_t irq_mode = (g_router.telemetry().cmd_flags & 1U);
        if (irq_mode != 0U && g_db_fired == 0U && !g_router.has_pending_work()) {
            nexus_mmio_w32(prof, NEXUS_CPU_ACTIVE(kMyProfCpu), 0U);
            if (!g_router.has_pending_work()) {
                nexus_r5_wfi();
            }
        }
        const bool was_db = (g_db_fired != 0U);
        g_db_fired = 0U;
        nexus_mmio_w32(prof, NEXUS_CPU_ACTIVE(kMyProfCpu), 1U);
        const uint32_t n = g_router.step_router(32U);
        if (was_db) {
            g_router.publish_telemetry(); // Guarantee heartbeat update on every watchdog doorbell ping
        }
        g_mbox_status[3] = g_router.telemetry().heartbeat;
        g_mbox_status[4] = g_router.telemetry().active_state;
        g_mbox_status[5] = g_router.telemetry().active_epoch;
        g_mbox_status[6] = g_router.openamp_rebuilds();
        if (n == 0U) {
            nexus_mmio_w32(prof, NEXUS_CPU_ACTIVE(kMyProfCpu), 0U);
        }
    }
}
