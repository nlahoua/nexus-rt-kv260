/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — ZynqMP RPU PL390 Group-0 Init with Stuck Active-IRQ Drain
 * Guards against the 1-in-50 remoteproc-stop-mid-ISR race where GICD_ISACTIVER stays latched!
 */
#include "r5_gic_pl390.h"
#include "nexus_hw_regs.h"

static inline void w32(uint32_t addr, uint32_t val) { *(volatile uint32_t*)addr = val; }
static inline uint32_t r32(uint32_t addr) { return *(volatile const uint32_t*)addr; }
static inline void dsb(void) { __asm__ volatile("dsb" ::: "memory"); }

void nexus_r5_gic_init_spi(uint32_t int_id, uint8_t cpu_target, uint8_t prio) {
    const uint32_t bank_off = (int_id >> 5) * 4U;
    const uint32_t bit = 1U << (int_id & 31U);

    w32(NEXUS_RPU_GICC_BASE + 0x000U, 0U);
    w32(NEXUS_RPU_GICD_BASE + 0x000U, 0U);

    /* Drain stuck active/pending state left by prior remoteproc stop */
    w32(NEXUS_RPU_GICD_BASE + 0x380U + bank_off, bit); /* GICD_ICACTIVER */
    w32(NEXUS_RPU_GICD_BASE + 0x280U + bank_off, bit); /* GICD_ICPENDR */
    w32(NEXUS_RPU_GICC_BASE + 0x000U, 0x01U);
    w32(NEXUS_RPU_GICC_BASE + 0x010U, int_id);
    for (int i = 0; i < 8; ++i) {
        const uint32_t iar = r32(NEXUS_RPU_GICC_BASE + 0x00CU);
        if ((iar & 0x3FFU) >= 1020U) break;
        w32(NEXUS_RPU_GICC_BASE + 0x010U, iar);
    }
    w32(NEXUS_RPU_GICC_BASE + 0x000U, 0U);
    dsb();

    /* Keep ALL interrupts in Group 0 (ICDISR = 0) on ZynqMP RPU PL390 */
    w32(NEXUS_RPU_GICD_BASE + 0x080U + bank_off, r32(NEXUS_RPU_GICD_BASE + 0x080U + bank_off) & ~bit);

    /* Level-sensitive active-high */
    const uint32_t icfgr_a = NEXUS_RPU_GICD_BASE + 0xC00U + ((int_id >> 4) * 4U);
    const uint32_t icfgr_s = (int_id & 15U) * 2U;
    w32(icfgr_a, r32(icfgr_a) & ~(3U << icfgr_s));

    /* Priority */
    const uint32_t ipr_a = NEXUS_RPU_GICD_BASE + 0x400U + (int_id & ~3U);
    const uint32_t ipr_s = (int_id & 3U) * 8U;
    w32(ipr_a, (r32(ipr_a) & ~(0xFFU << ipr_s)) | ((uint32_t)prio << ipr_s));

    /* Target CPU mask (0x01 = R5F_0, 0x02 = R5F_1) */
    const uint32_t itr_a = NEXUS_RPU_GICD_BASE + 0x800U + (int_id & ~3U);
    const uint32_t itr_s = (int_id & 3U) * 8U;
    w32(itr_a, (r32(itr_a) & ~(0xFFU << itr_s)) | ((uint32_t)cpu_target << itr_s));

    /* Enable SPI */
    w32(NEXUS_RPU_GICD_BASE + 0x100U + bank_off, bit);
    w32(NEXUS_RPU_GICC_BASE + 0x004U, 0xFFU); /* GICC_PMR */
    w32(NEXUS_RPU_GICD_BASE + 0x000U, 0x01U); /* EnableGrp0 */
    w32(NEXUS_RPU_GICC_BASE + 0x000U, 0x01U); /* EnableGrp0 */
    dsb();
}

uint32_t nexus_r5_gic_ack(void) {
    return r32(NEXUS_RPU_GICC_BASE + 0x00CU);
}

void nexus_r5_gic_eoi(uint32_t iar) {
    w32(NEXUS_RPU_GICC_BASE + 0x010U, iar);
}
