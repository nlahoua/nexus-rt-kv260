/* SPDX-License-Identifier: MIT */
/*
 * NEXUS-RT — Clean-Room FreeRTOS V10.6.1 PL390 GIC Port & AXI-Lite Profiler Hooks
 */
#include "FreeRTOS.h"
#include "task.h"
#include "nexus_hw_regs.h"
#include "r5_gic_pl390.h"

#ifndef NEXUS_CORE_ID
#define NEXUS_CORE_ID 0
#endif

#if NEXUS_CORE_ID == 0
#define NEXUS_MY_TICK_CH      NEXUS_IRQ_CH_R5F0_TICK
#define NEXUS_MY_DB_CH        NEXUS_IRQ_CH_TO_R5F0_DB
#define NEXUS_MY_TICK_GIC_ID  NEXUS_RPU_GIC_R5F0_TICK
#define NEXUS_MY_DB_GIC_ID    NEXUS_RPU_GIC_TO_R5F0_DB
#define NEXUS_MY_CPU_TARGET   0x01U
#define NEXUS_MY_TIME_LO_OFF  NEXUS_REG_TIME_LO
#define NEXUS_MY_PROF_CPU     NEXUS_CPU_PROF_R5F0
#else
#define NEXUS_MY_TICK_CH      NEXUS_IRQ_CH_R5F1_TICK
#define NEXUS_MY_DB_CH        NEXUS_IRQ_CH_TO_R5F1_DB
#define NEXUS_MY_TICK_GIC_ID  NEXUS_RPU_GIC_R5F1_TICK
#define NEXUS_MY_DB_GIC_ID    NEXUS_RPU_GIC_TO_R5F1_DB
#define NEXUS_MY_CPU_TARGET   0x02U
#define NEXUS_MY_TIME_LO_OFF  NEXUS_REG_R5F1_TIME_LO
#define NEXUS_MY_PROF_CPU     NEXUS_CPU_PROF_R5F1
#endif

__attribute__((used)) const uint32_t ulICCIAR = portICCIAR_INTERRUPT_ACKNOWLEDGE_REGISTER_ADDRESS;
__attribute__((used)) const uint32_t ulICCEOIR = portICCEOIR_END_OF_INTERRUPT_REGISTER_ADDRESS;
__attribute__((used)) const uint32_t ulICCPMR = portICCPMR_PRIORITY_MASK_REGISTER_ADDRESS;
__attribute__((used)) const uint32_t ulMaxAPIPriorityMask = (configMAX_API_CALL_INTERRUPT_PRIORITY << portPRIORITY_SHIFT);

volatile uint32_t ulCriticalNesting = 9999UL;
uint32_t ulPortTaskHasFPUContext = pdFALSE;
uint32_t ulPortYieldRequired = pdFALSE;
uint32_t ulPortInterruptNesting = 0UL;

static volatile uint32_t g_ctx_out_pl_lo = 0U;
static volatile uint32_t g_ctx_sw_armed = 0U;
extern void vPortRestoreTaskContext(void);
extern void nexus_rtos_on_ctx_switch_pl(uint32_t dur_pl_cyc);
extern void nexus_rtos_tick_isr(void);
extern void nexus_rtos_doorbell_isr(void);

static inline void w32(uint32_t a, uint32_t v) { *(volatile uint32_t*)a = v; }
static inline uint32_t r32(uint32_t a) { return *(volatile const uint32_t*)a; }

void nexus_trace_ctx_out(void) {
    g_ctx_out_pl_lo = r32(NEXUS_LPD_PROF_BASE + NEXUS_MY_TIME_LO_OFF);
    g_ctx_sw_armed = 1U;
}

void nexus_trace_ctx_in(void) {
    if (g_ctx_sw_armed != 0U) {
        const uint32_t t_in = r32(NEXUS_LPD_PROF_BASE + NEXUS_MY_TIME_LO_OFF);
        const uint32_t dur = t_in - g_ctx_out_pl_lo;
        g_ctx_sw_armed = 0U;
        w32(NEXUS_LPD_PROF_BASE + NEXUS_CPU_ACTIVE(NEXUS_MY_PROF_CPU), 1U);
        nexus_rtos_on_ctx_switch_pl(dur);
    }
}

void vApplicationIdleHook(void) {
    w32(NEXUS_LPD_PROF_BASE + NEXUS_CPU_ACTIVE(NEXUS_MY_PROF_CPU), 0U);
    __asm__ volatile("wfi");
    w32(NEXUS_LPD_PROF_BASE + NEXUS_CPU_ACTIVE(NEXUS_MY_PROF_CPU), 1U);
}

void vApplicationAssertCalled(void) {
    __asm__ volatile("cpsid if" ::: "memory");
    for (;;) { __asm__ volatile("wfi"); }
}

void vPortEnterCritical(void) {
    __asm__ volatile("cpsid i" ::: "memory");
    ulCriticalNesting++;
    __asm__ volatile("dsb\nisb" ::: "memory");
}

void vPortExitCritical(void) {
    if (ulCriticalNesting > 0U) {
        ulCriticalNesting--;
        if (ulCriticalNesting == 0U) {
            w32(portICCPMR_PRIORITY_MASK_REGISTER_ADDRESS, 0xFFU);
            __asm__ volatile("dsb\nisb\ncpsie i" ::: "memory");
        }
    }
}

uint32_t ulPortSetInterruptMask(void) {
    uint32_t old = r32(portICCPMR_PRIORITY_MASK_REGISTER_ADDRESS);
    __asm__ volatile("cpsid i" ::: "memory");
    w32(portICCPMR_PRIORITY_MASK_REGISTER_ADDRESS, ulMaxAPIPriorityMask);
    __asm__ volatile("dsb\nisb\ncpsie i" ::: "memory");
    return old;
}

void vPortClearInterruptMask(uint32_t ulNewMaskValue) {
    __asm__ volatile("cpsid i" ::: "memory");
    w32(portICCPMR_PRIORITY_MASK_REGISTER_ADDRESS, ulNewMaskValue ? ulNewMaskValue : 0xFFU);
    __asm__ volatile("dsb\nisb\ncpsie i" ::: "memory");
}

StackType_t* pxPortInitialiseStack(StackType_t* pxTopOfStack, TaskFunction_t pxCode, void* pvParameters) {
    *pxTopOfStack-- = (StackType_t)0;
    *pxTopOfStack-- = (StackType_t)0;
    *pxTopOfStack-- = (StackType_t)0;
    *pxTopOfStack-- = (StackType_t)0x1FU;
    if (((uint32_t)pxCode & 1U) != 0U) pxTopOfStack[1] |= 0x20U;
    *pxTopOfStack-- = (StackType_t)pxCode;
    *pxTopOfStack-- = (StackType_t)0x14141414UL;
    *pxTopOfStack-- = (StackType_t)0x12121212UL;
    *pxTopOfStack-- = (StackType_t)0x11111111UL;
    *pxTopOfStack-- = (StackType_t)0x10101010UL;
    *pxTopOfStack-- = (StackType_t)0x09090909UL;
    *pxTopOfStack-- = (StackType_t)0x08080808UL;
    *pxTopOfStack-- = (StackType_t)0x07070707UL;
    *pxTopOfStack-- = (StackType_t)0x06060606UL;
    *pxTopOfStack-- = (StackType_t)0x05050505UL;
    *pxTopOfStack-- = (StackType_t)0x04040404UL;
    *pxTopOfStack-- = (StackType_t)0x03030303UL;
    *pxTopOfStack-- = (StackType_t)0x02020202UL;
    *pxTopOfStack-- = (StackType_t)0x01010101UL;
    *pxTopOfStack-- = (StackType_t)pvParameters;
    *pxTopOfStack-- = (StackType_t)0U;
    for (int i = 0; i < 33; ++i) *pxTopOfStack-- = (StackType_t)0U;
    *pxTopOfStack = (StackType_t)pdTRUE;
    ulPortTaskHasFPUContext = pdTRUE;
    return pxTopOfStack;
}

void vSetupTickInterrupt(void) {
    const uint8_t prio = (uint8_t)((configMAX_API_CALL_INTERRUPT_PRIORITY + 2U) << portPRIORITY_SHIFT);
    nexus_r5_gic_init_spi(NEXUS_MY_TICK_GIC_ID, NEXUS_MY_CPU_TARGET, prio);
    nexus_r5_gic_init_spi(NEXUS_MY_DB_GIC_ID, NEXUS_MY_CPU_TARGET, prio);

    uint32_t clk = r32(NEXUS_LPD_PROF_BASE + NEXUS_REG_CLK_HZ);
    if (clk < 50000000U || clk > 400000000U) clk = (uint32_t)NEXUS_PL_CLK_HZ;
    w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_CTRL(NEXUS_MY_TICK_CH), 0U);
    w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_PERIOD(NEXUS_MY_TICK_CH), clk / 1000U); /* 1 kHz tick */
    w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_ACK(NEXUS_MY_TICK_CH), 1U);
    w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_CTRL(NEXUS_MY_TICK_CH), NEXUS_IRQ_CTRL_ENABLE);
}

void vClearTickInterrupt(void) {
    w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_ACK(NEXUS_MY_TICK_CH), 1U);
}

void vApplicationIRQHandler(uint32_t ulICCIAR) {
    const uint32_t id = ulICCIAR & 0x3FFU;
    if (id == NEXUS_MY_TICK_GIC_ID) {
        vClearTickInterrupt();
        if (xTaskIncrementTick() != pdFALSE) {
            ulPortYieldRequired = pdTRUE;
        }
        nexus_rtos_tick_isr();
    } else if (id == NEXUS_MY_DB_GIC_ID) {
        w32(NEXUS_LPD_PROF_BASE + NEXUS_IRQ_ACK(NEXUS_MY_DB_CH), 1U);
        nexus_rtos_doorbell_isr();
    }
}

void vPortValidateInterruptPriority(void) {
    /* All NEXUS-RT R5F interrupts run in Group 0 <= configMAX_API_CALL_INTERRUPT_PRIORITY */
}

BaseType_t xPortStartScheduler(void) {
    ulCriticalNesting = 0UL;
    ulPortInterruptNesting = 0UL;
    ulPortYieldRequired = pdFALSE;
    configSETUP_TICK_INTERRUPT();
    vPortRestoreTaskContext();
    return 0;
}

void vPortEndScheduler(void) {
    vApplicationAssertCalled();
}
