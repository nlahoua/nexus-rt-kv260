/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — 200 MHz AXI-Lite FPGA Hardware Profiler & Shared SRAM Address Map
 * Target: AMD/Xilinx Zynq UltraScale+ MPSoC (Kria KV260 / xck26-sfvc784-2LV-c)
 *
 * Single synchronous PL clock domain: clk_pl_0 @ 200.000 MHz (5.000 ns / tick).
 *
 * Address Map:
 *   FPD (Cortex-A53 M_AXI_HPM0_FPD):
 *     0xA001_0000 (64 KiB) — nexus_axilite_profiler (s_axi_fpd)
 *     0xA004_0000 (32 KiB) — BRAM_CH0: OpenAMP Link 0 (A53 <-> R5F_0)
 *     0xA005_0000 (32 KiB) — BRAM_CH1: OpenAMP Link 1 (A53 <-> R5F_1)
 *
 *   LPD (Cortex-R5F_0 & R5F_1 M_AXI_HPM0_LPD):
 *     0x8000_0000 (64 KiB) — nexus_axilite_profiler (s_axi_lpd)
 *     0x8001_0000 (32 KiB) — BRAM_CH0: OpenAMP Link 0 (A53 <-> R5F_0)
 *     0x8002_0000 (32 KiB) — BRAM_CH1: OpenAMP Link 1 (A53 <-> R5F_1)
 *
 *   Safe Non-Secure OCM Bank 2 slice (NEVER touch >= 0xFFFEA000 ATF BL31!):
 *     0xFFFE_0000 (32 KiB) — OpenAMP Link 2 (R5F_0 <-> R5F_1) + resource table mirror
 */
#ifndef NEXUS_HW_REGS_H
#define NEXUS_HW_REGS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEXUS_PL_CLK_HZ                 200000000ULL
#define NEXUS_PL_TICK_NS                5.0
#define NEXUS_A53_CLK_HZ                1333333333ULL
#define NEXUS_R5F_CLK_HZ                380930000ULL

#define NEXUS_PROF_MAGIC_VALUE          0x4E585052U /* "NXPR" */
#define NEXUS_PROF_VERSION_VALUE        0x00010000U

/* Physical Base Addresses — A53 FPD */
#define NEXUS_FPD_PROF_BASE             0xA0010000ULL
#define NEXUS_FPD_PROF_SIZE             0x00010000ULL
#define NEXUS_FPD_BRAM0_BASE            0xA0040000ULL
#define NEXUS_FPD_BRAM0_SIZE            0x00008000ULL
#define NEXUS_FPD_BRAM1_BASE            0xA0050000ULL
#define NEXUS_FPD_BRAM1_SIZE            0x00008000ULL

/* Physical Base Addresses — R5F LPD */
#define NEXUS_LPD_PROF_BASE             0x80000000U
#define NEXUS_LPD_PROF_SIZE             0x00010000U
#define NEXUS_LPD_BRAM0_BASE            0x80010000U
#define NEXUS_LPD_BRAM0_SIZE            0x00008000U
#define NEXUS_LPD_BRAM1_BASE            0x80020000U
#define NEXUS_LPD_BRAM1_SIZE            0x00008000U

/* Safe Non-Secure OCM slice (32 KiB) for direct Inter-R5 OpenAMP Link 2 */
#define NEXUS_OCM_LINK2_BASE            0xFFFE0000U
#define NEXUS_OCM_LINK2_SIZE            0x00008000U

/* RPU PL390 Generic Interrupt Controller (Non-Secure Group-0 only!) */
#define NEXUS_RPU_GICD_BASE             0xF9000000U
#define NEXUS_RPU_GICC_BASE             0xF9001000U

/*
 * Interrupt Assignment (pl_ps_irq0[5:0]):
 *   [0] Linux DT SPI 89 (GIC 121): R5F_0 -> A53 OpenAMP kick
 *   [1] Linux DT SPI 90 (GIC 122): R5F_1 -> A53 OpenAMP kick
 *   [2] RPU GIC ID 123  (SPI 91) : R5F_0 Periodic Timer Tick (FreeRTOS/paced)
 *   [3] RPU GIC ID 124  (SPI 92) : A53 / R5F_1 -> R5F_0 OpenAMP Doorbell
 *   [4] RPU GIC ID 125  (SPI 93) : R5F_1 Periodic Timer Tick
 *   [5] RPU GIC ID 126  (SPI 94) : A53 / R5F_0 -> R5F_1 OpenAMP Doorbell
 */
#define NEXUS_IRQ_CH_R5F0_TO_A53        0U
#define NEXUS_IRQ_CH_R5F1_TO_A53        1U
#define NEXUS_IRQ_CH_R5F0_TICK          2U
#define NEXUS_IRQ_CH_TO_R5F0_DB         3U
#define NEXUS_IRQ_CH_R5F1_TICK          4U
#define NEXUS_IRQ_CH_TO_R5F1_DB         5U
#define NEXUS_IRQ_CH_COUNT              6U

#define NEXUS_SPI_R5F0_TO_A53           89U
#define NEXUS_SPI_R5F1_TO_A53           90U
#define NEXUS_RPU_GIC_R5F0_TICK         123U
#define NEXUS_RPU_GIC_TO_R5F0_DB        124U
#define NEXUS_RPU_GIC_R5F1_TICK         125U
#define NEXUS_RPU_GIC_TO_R5F1_DB        126U

/* Global Registers (0x000..0x03F) */
#define NEXUS_REG_MAGIC                 0x000U
#define NEXUS_REG_VERSION               0x004U
#define NEXUS_REG_CLK_HZ                0x008U
#define NEXUS_REG_TIME_LO               0x00CU /* FPD shadow on FPD; R5F_0 shadow on LPD */
#define NEXUS_REG_TIME_HI               0x010U
#define NEXUS_REG_R5F1_TIME_LO          0x014U /* Dedicated atomic shadow for R5F_1 on LPD */
#define NEXUS_REG_R5F1_TIME_HI          0x018U
#define NEXUS_REG_GLOBAL_CLEAR          0x01CU /* bit0=lat/hist, bit1=queues, bit2=cpu, bit3=ctx */
#define NEXUS_REG_DOORBELL_SRC_R5F0     0x020U /* W1S bit0=A53, bit1=R5F1; W1C on clear write */
#define NEXUS_REG_DOORBELL_SRC_R5F1     0x024U /* W1S bit0=A53, bit1=R5F0; W1C on clear write */
#define NEXUS_REG_TOPO_HW_STATE         0x028U /* [7:0] state, [23:8] epoch, [31:24] active_nodes */
#define NEXUS_REG_DOORBELL_CLR_R5F0     0x02CU /* W1C companion for R5F_0 source mask */
#define NEXUS_REG_DOORBELL_CLR_R5F1     0x030U /* W1C companion for R5F_1 source mask */
#define NEXUS_REG_SCRATCH               0x034U

#define NEXUS_GCLR_LAT_HIST             (1U << 0)
#define NEXUS_GCLR_QUEUES               (1U << 1)
#define NEXUS_GCLR_CPU_DUTY             (1U << 2)
#define NEXUS_GCLR_CTX_SW               (1U << 3)
#define NEXUS_GCLR_ALL                  0x0FU

#define NEXUS_DB_SRC_A53                (1U << 0)
#define NEXUS_DB_SRC_PEER_R5            (1U << 1)

/* 6 Doorbell & Periodic Timer IRQ Channels: 0x040 + ch * 0x030 (0x040..0x15F) */
#define NEXUS_IRQ_CH_STRIDE             0x030U
#define NEXUS_IRQ_BASE(ch)              (0x040U + ((uint32_t)(ch) * NEXUS_IRQ_CH_STRIDE))
#define NEXUS_IRQ_CTRL(ch)              (NEXUS_IRQ_BASE(ch) + 0x00U) /* bit0=PERIODIC_EN, bit1=SW_FIRE */
#define NEXUS_IRQ_PERIOD(ch)            (NEXUS_IRQ_BASE(ch) + 0x04U)
#define NEXUS_IRQ_ACK(ch)               (NEXUS_IRQ_BASE(ch) + 0x08U) /* write 1 -> ACK & latch latency */
#define NEXUS_IRQ_LAST_LAT(ch)          (NEXUS_IRQ_BASE(ch) + 0x0CU)
#define NEXUS_IRQ_MAX_LAT(ch)           (NEXUS_IRQ_BASE(ch) + 0x10U)
#define NEXUS_IRQ_COUNT(ch)             (NEXUS_IRQ_BASE(ch) + 0x14U)
#define NEXUS_IRQ_MISS_COUNT(ch)        (NEXUS_IRQ_BASE(ch) + 0x18U)
#define NEXUS_IRQ_STATUS(ch)            (NEXUS_IRQ_BASE(ch) + 0x1CU) /* bit0=pending */

#define NEXUS_IRQ_CTRL_ENABLE           (1U << 0)
#define NEXUS_IRQ_CTRL_SW_FIRE          (1U << 1)

/* 4 Hardware RTT, IPDV/EWMA Jitter & Histogram Engines: 0x180 + p * 0x040 (0x180..0x27F) */
#define NEXUS_PROBE_RTT_A53_R5F0        0U
#define NEXUS_PROBE_RTT_A53_R5F1        1U
#define NEXUS_PROBE_RTT_E2E_TOPO        2U
#define NEXUS_PROBE_HOP_PROCESS         3U
#define NEXUS_PROBE_COUNT               4U
#define NEXUS_PROBE_STRIDE              0x040U
#define NEXUS_PROBE_BASE(p)             (0x180U + ((uint32_t)(p) * NEXUS_PROBE_STRIDE))
#define NEXUS_PROBE_PUSH_CYCLES(p)      (NEXUS_PROBE_BASE(p) + 0x00U)
#define NEXUS_PROBE_CFG(p)              (NEXUS_PROBE_BASE(p) + 0x04U) /* [3:0] shift, [31:8] deadline/16 */
#define NEXUS_PROBE_SAMPLES(p)          (NEXUS_PROBE_BASE(p) + 0x08U)
#define NEXUS_PROBE_LAST_CYC(p)         (NEXUS_PROBE_BASE(p) + 0x0CU)
#define NEXUS_PROBE_MIN_CYC(p)          (NEXUS_PROBE_BASE(p) + 0x10U)
#define NEXUS_PROBE_MAX_CYC(p)          (NEXUS_PROBE_BASE(p) + 0x14U)
#define NEXUS_PROBE_SUM_LO(p)           (NEXUS_PROBE_BASE(p) + 0x18U)
#define NEXUS_PROBE_SUM_HI(p)           (NEXUS_PROBE_BASE(p) + 0x1CU)
#define NEXUS_PROBE_JITTER_LAST(p)      (NEXUS_PROBE_BASE(p) + 0x20U) /* |dt_k - dt_{k-1}| */
#define NEXUS_PROBE_JITTER_MAX(p)       (NEXUS_PROBE_BASE(p) + 0x24U)
#define NEXUS_PROBE_JITTER_EWMA_Q4(p)   (NEXUS_PROBE_BASE(p) + 0x28U) /* RFC-3550 EWMA in Q4 cycles */
#define NEXUS_PROBE_MISS_COUNT(p)       (NEXUS_PROBE_BASE(p) + 0x2CU)

/* 8 Hardware Queue Fill-Level & Time-Weighted Occupancy Trackers: 0x280 + q * 0x020 (0x280..0x37F) */
#define NEXUS_Q_A53_TO_R5F0             0U
#define NEXUS_Q_R5F0_TO_A53             1U
#define NEXUS_Q_A53_TO_R5F1             2U
#define NEXUS_Q_R5F1_TO_A53             3U
#define NEXUS_Q_R5F0_TO_R5F1            4U
#define NEXUS_Q_R5F1_TO_R5F0            5U
#define NEXUS_Q_R5F0_LOCAL_POOL         6U
#define NEXUS_Q_R5F1_LOCAL_POOL         7U
#define NEXUS_Q_TRACKER_COUNT           8U
#define NEXUS_Q_STRIDE                  0x020U
#define NEXUS_Q_BASE(q)                 (0x280U + ((uint32_t)(q) * NEXUS_Q_STRIDE))
#define NEXUS_Q_DEPTH_WRITE(q)          (NEXUS_Q_BASE(q) + 0x00U) /* [15:0] cur_depth, [31:16] capacity */
#define NEXUS_Q_DROP_PULSE(q)           (NEXUS_Q_BASE(q) + 0x04U) /* write delta drops */
#define NEXUS_Q_CUR_DEPTH(q)            (NEXUS_Q_BASE(q) + 0x08U)
#define NEXUS_Q_MAX_HWM(q)              (NEXUS_Q_BASE(q) + 0x0CU)
#define NEXUS_Q_DROP_COUNT(q)           (NEXUS_Q_BASE(q) + 0x10U)
#define NEXUS_Q_CAPACITY(q)             (NEXUS_Q_BASE(q) + 0x14U)
#define NEXUS_Q_OCC_INT_LO(q)           (NEXUS_Q_BASE(q) + 0x18U)
#define NEXUS_Q_OCC_INT_HI(q)           (NEXUS_Q_BASE(q) + 0x1CU)

/* 3 Hardware CPU Duty-Cycle & Context-Switch Profilers: 0x380 + c * 0x028 (0x380..0x3F7) */
#define NEXUS_CPU_PROF_R5F0             0U
#define NEXUS_CPU_PROF_R5F1             1U
#define NEXUS_CPU_PROF_A53_RT           2U
#define NEXUS_CPU_PROF_COUNT            3U
#define NEXUS_CPU_STRIDE                0x028U
#define NEXUS_CPU_BASE(c)               (0x380U + ((uint32_t)(c) * NEXUS_CPU_STRIDE))
#define NEXUS_CPU_ACTIVE(c)             (NEXUS_CPU_BASE(c) + 0x00U) /* 1=busy, 0=idle/WFI */
#define NEXUS_CPU_CTX_SW_CYCLES(c)      (NEXUS_CPU_BASE(c) + 0x04U) /* write dur_cyc -> inc count & stats */
#define NEXUS_CPU_BUSY_LO(c)            (NEXUS_CPU_BASE(c) + 0x08U)
#define NEXUS_CPU_BUSY_HI(c)            (NEXUS_CPU_BASE(c) + 0x0CU)
#define NEXUS_CPU_WIN_LO(c)             (NEXUS_CPU_BASE(c) + 0x10U)
#define NEXUS_CPU_WIN_HI(c)             (NEXUS_CPU_BASE(c) + 0x14U)
#define NEXUS_CPU_CTX_SW_COUNT(c)       (NEXUS_CPU_BASE(c) + 0x18U)
#define NEXUS_CPU_CTX_SW_LAST(c)        (NEXUS_CPU_BASE(c) + 0x1CU)
#define NEXUS_CPU_CTX_SW_MAX(c)         (NEXUS_CPU_BASE(c) + 0x20U)
#define NEXUS_CPU_CTX_SW_SUM_LO(c)      (NEXUS_CPU_BASE(c) + 0x24U)

/* 4 x 64-Bin Hardware LUTRAM Histograms: 0x400 + p * 0x100 (0x400..0x7FF) */
#define NEXUS_HIST_BINS                 64U
#define NEXUS_HIST_BASE(p)              (0x400U + ((uint32_t)(p) * 0x100U))

#ifdef __cplusplus
}
#endif

#endif /* NEXUS_HW_REGS_H */
