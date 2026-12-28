/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — Cortex-R5F FreeRTOS Kernel V10.6.1 Configuration
 * Fits strictly inside 60 KiB BTCM with hardware AXI-Lite context-switch profiling!
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>
#include "nexus_hw_regs.h"

#define configUSE_PREEMPTION                    1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configUSE_TICKLESS_IDLE                 0
#define configCPU_CLOCK_HZ                      (NEXUS_R5F_CLK_HZ)
#define configTICK_RATE_HZ                      ((TickType_t)1000)
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                ((uint16_t)256)
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configUSE_MUTEXES                       0
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           0
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0
#define configUSE_TIME_SLICING                  1
#define configUSE_NEWLIB_REENTRANT              0
#define configENABLE_BACKWARD_COMPATIBILITY     0

/* Compact heap_4 strictly inside 60 KiB BTCM (sized for up to 19 tasks = Lean 4 limit) */
#define configSUPPORT_STATIC_ALLOCATION         0
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configTOTAL_HEAP_SIZE                   ((size_t)(34 * 1024))
#define configAPPLICATION_ALLOCATED_HEAP        0

#define configUSE_IDLE_HOOK                     1
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configUSE_CO_ROUTINES                   0
#define configUSE_TIMERS                        0

#define configINTERRUPT_CONTROLLER_BASE_ADDRESS         (NEXUS_RPU_GICD_BASE)
#define configINTERRUPT_CONTROLLER_CPU_INTERFACE_OFFSET (0x00001000UL)
#define configUNIQUE_INTERRUPT_PRIORITIES               32
#define configMAX_API_CALL_INTERRUPT_PRIORITY           18

#define configUSE_TASK_FPU_SUPPORT              2

#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               0
#define INCLUDE_vTaskDelete                     0
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xResumeFromISR                  0
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          0
#define INCLUDE_xTaskGetCurrentTaskHandle       0
#define INCLUDE_uxTaskGetStackHighWaterMark     1

extern void vSetupTickInterrupt(void);
extern void vClearTickInterrupt(void);
extern void vApplicationIRQHandler(uint32_t ulICCIAR);
extern void vApplicationAssertCalled(void);
extern void nexus_trace_ctx_out(void);
extern void nexus_trace_ctx_in(void);

#define configSETUP_TICK_INTERRUPT()    vSetupTickInterrupt()
#define configCLEAR_TICK_INTERRUPT()    vClearTickInterrupt()
#define configASSERT(x)                 if ((x) == 0) { vApplicationAssertCalled(); }

/* Hardware-exact context-switch measurement via 200 MHz AXI-Lite FPGA Profiler */
#define traceTASK_SWITCHED_OUT()        nexus_trace_ctx_out()
#define traceTASK_SWITCHED_IN()         nexus_trace_ctx_in()

#endif /* FREERTOS_CONFIG_H */
