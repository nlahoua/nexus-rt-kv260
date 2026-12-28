/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* NEXUS-RT — Cortex-R5F Bare-Metal Startup (MPU maps TCM + AXI-Lite Profiler + BRAM + 32K OCM Link 2) */
    .syntax unified
    .cpu cortex-r5
    .arm

#ifndef NEXUS_CORE_ID
#define NEXUS_CORE_ID 0
#endif

#if NEXUS_CORE_ID == 0
#define NEXUS_MY_BRAM_BASE 0x80010000
#else
#define NEXUS_MY_BRAM_BASE 0x80020000
#endif

    .section .vectors, "ax"
    .global _boot
_boot:
    ldr pc, =_reset_handler
    ldr pc, =_halt
    ldr pc, =_halt
    ldr pc, =_halt
    ldr pc, =_halt
    nop
    ldr pc, =_irq_handler
    ldr pc, =_halt

    .section .boot, "ax"
_reset_handler:
    cpsid if

    mrc p15, 0, r0, c1, c0, 0
    bic r0, r0, #(1 << 13)
    bic r0, r0, #(1 << 0)
    orr r0, r0, #(1 << 11)
    mcr p15, 0, r0, c1, c0, 0
    isb

    /* Enable VFPv3-D16 */
    mrc p15, 0, r0, c1, c0, 2
    orr r0, r0, #(0xF << 20)
    mcr p15, 0, r0, c1, c0, 2
    isb
    mov r0, #(1 << 30)
    vmsr fpexc, r0
    mov r0, #(0x03 << 24)
    vmsr fpscr, r0

    /* Region 0: 4 GB Background — No Access, XN */
    mov r0, #0; mcr p15, 0, r0, c6, c2, 0
    mov r0, #0x00000000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001000; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x3F; mcr p15, 0, r0, c6, c1, 2

    /* Region 1: ATCM 0x00000000, 64 KB */
    mov r0, #1; mcr p15, 0, r0, c6, c2, 0
    mov r0, #0x00000000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00000308; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1F; mcr p15, 0, r0, c6, c1, 2

    /* Region 2: BTCM 0x00020000, 64 KB */
    mov r0, #2; mcr p15, 0, r0, c6, c2, 0
    ldr r0, =0x00020000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001308; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1F; mcr p15, 0, r0, c6, c1, 2

    /* Region 3: AXI-Lite FPGA Profiler 0x80000000, 64 KB — Device, RW, XN */
    mov r0, #3; mcr p15, 0, r0, c6, c2, 0
    ldr r0, =0x80000000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001310; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1F; mcr p15, 0, r0, c6, c1, 2

    /* Region 4: Isolated 32 KB DP-BRAM (0x8001_0000 or 0x8002_0000) — Device, RW, XN */
    mov r0, #4; mcr p15, 0, r0, c6, c2, 0
    ldr r0, =NEXUS_MY_BRAM_BASE; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001310; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1D; mcr p15, 0, r0, c6, c1, 2 /* 32 KB */

    /* Region 5: RPU GIC PL390 0xF9000000, 64 KB — Strongly-Ordered, RW, XN */
    mov r0, #5; mcr p15, 0, r0, c6, c2, 0
    ldr r0, =0xF9000000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001300; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1F; mcr p15, 0, r0, c6, c1, 2

    /* Region 6: Safe Non-Secure OCM Link 2 (0xFFFE_0000, 32 KB) — Normal NC, RW, XN */
    mov r0, #6; mcr p15, 0, r0, c6, c2, 0
    ldr r0, =0xFFFE0000; mcr p15, 0, r0, c6, c1, 0
    ldr r0, =0x00001308; mcr p15, 0, r0, c6, c1, 4
    mov r0, #0x1D; mcr p15, 0, r0, c6, c1, 2 /* 32 KB */

    dsb
    mrc p15, 0, r0, c1, c0, 0
    orr r0, r0, #(1 << 0)
    mcr p15, 0, r0, c1, c0, 0
    isb

    cps #0x11; ldr sp, =_fiq_stack_top
    cps #0x12; ldr sp, =_irq_stack_top
    cps #0x13; ldr sp, =_svc_stack_top
    cps #0x1F; ldr sp, =_stack_top

    /* Zero .bss */
    ldr r0, =_sbss
    ldr r1, =_ebss
    mov r2, #0
1:
    cmp r0, r1
    bge 2f
    str r2, [r0], #4
    b 1b
2:
    /* Call C++20 .init_array */
    ldr r4, =__init_array_start
    ldr r5, =__init_array_end
3:
    cmp r4, r5
    bge 4f
    ldr r0, [r4], #4
    blx r0
    b 3b
4:
    /* Enable ARMv7-R PMU cycle counter */
    mrc p15, 0, r0, c9, c12, 0
    orr r0, r0, #0x05
    mcr p15, 0, r0, c9, c12, 0
    mov r0, #(1 << 31)
    mcr p15, 0, r0, c9, c12, 1
    isb

    bl main

_halt:
    wfi
    b _halt

_irq_handler:
    sub lr, lr, #4
    srsdb sp!, #0x12
    push {r0-r3, r12, lr}
    vpush {d0-d7}
    vmrs r0, fpscr
    push {r0}
    bl nexus_r5_irq_dispatch
    pop {r0}
    vmsr fpscr, r0
    vpop {d0-d7}
    pop {r0-r3, r12, lr}
    rfeia sp!

    .global nexus_r5_enable_irq
nexus_r5_enable_irq:
    cpsie i
    bx lr

    .global nexus_r5_wfi
nexus_r5_wfi:
    wfi
    bx lr
