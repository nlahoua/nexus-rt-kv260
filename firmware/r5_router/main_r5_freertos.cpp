// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Cortex-R5F FreeRTOS V10.6.1 Multi-Task Router Firmware (R5F_0 & R5F_1 TCM)
// Tasks: RouterCoord (prio 3), IngressDrain (prio 4), WorkerA (prio 2), WorkerB (prio 2)
// Hooks FreeRTOS traceTASK_SWITCHED_OUT/IN + IdleHook directly into AXI-Lite FPGA Profiler!
#include <stdint.h>

extern "C" {
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
}

#include "nexus_dev_mmio.h"
#include "nexus_hw_regs.h"
#include "nexus_r5_router.hpp"

#ifndef NEXUS_CORE_ID
#define NEXUS_CORE_ID 0
#endif

#if NEXUS_CORE_ID == 0
static constexpr uint32_t kMyBramBase = NEXUS_LPD_BRAM0_BASE;
static constexpr uint32_t kMyKickA53Ch = NEXUS_IRQ_CH_R5F0_TO_A53;
static constexpr uint32_t kMyKickPeerCh = NEXUS_IRQ_CH_TO_R5F1_DB;
static constexpr uint32_t kMyProfCpu = NEXUS_CPU_PROF_R5F0;
#else
static constexpr uint32_t kMyBramBase = NEXUS_LPD_BRAM1_BASE;
static constexpr uint32_t kMyKickA53Ch = NEXUS_IRQ_CH_R5F1_TO_A53;
static constexpr uint32_t kMyKickPeerCh = NEXUS_IRQ_CH_TO_R5F0_DB;
static constexpr uint32_t kMyProfCpu = NEXUS_CPU_PROF_R5F1;
#endif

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
static QueueHandle_t g_evt_q = NULL;
static volatile uint32_t g_tick_cnt = 0U;

static constexpr uint32_t kMaxWorkerTasks = 16U; /* 1 Idle + 1 Router + 1 Telem + 16 Workers = 19 (Lean 4 limit) */
static TaskHandle_t g_telem_handle = NULL;
static TaskHandle_t g_worker_handles[kMaxWorkerTasks]{};
static uint8_t      g_worker_suspended[kMaxWorkerTasks]{};
static bool         g_telem_suspended = false;
static uint32_t     g_active_target_tasks = 4U;
static volatile uint32_t g_worker_exec_cnt = 0U;
static volatile uint32_t g_worker_seen_mask = 0U;
static volatile uint32_t g_worker_acc = 0U;

static void sync_rtos_task_pool() {
    auto* shm = reinterpret_cast<NexusOpenAmpShm32K*>(kMyBramBase);
    uint32_t target = shm->hdr.host_reserved[2];
    if (target == 0U) target = 4U;
    if (target < 2U) target = 2U;
    if (target > 19U) target = 19U;
    if (target == g_active_target_tasks) return;
    g_active_target_tasks = target;

    const bool want_telem = (target >= 3U);
    if (g_telem_handle != NULL) {
        if (want_telem && g_telem_suspended) {
            vTaskResume(g_telem_handle);
            g_telem_suspended = false;
        } else if (!want_telem && !g_telem_suspended) {
            vTaskSuspend(g_telem_handle);
            g_telem_suspended = true;
        }
    }

    const uint32_t want_workers = (target > 3U) ? (target - 3U) : 0U;
    for (uint32_t i = 0U; i < kMaxWorkerTasks; ++i) {
        if (g_worker_handles[i] == NULL) continue;
        const bool active = (i < want_workers);
        if (active && g_worker_suspended[i] != 0U) {
            vTaskResume(g_worker_handles[i]);
            g_worker_suspended[i] = 0U;
        } else if (!active && g_worker_suspended[i] == 0U) {
            vTaskSuspend(g_worker_handles[i]);
            g_worker_suspended[i] = 1U;
        }
    }
    g_router.set_footprint(52224U, 1792U, target);
}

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

extern "C" void nexus_rtos_on_ctx_switch_pl(uint32_t dur_pl_cyc) {
    g_router.record_ctx_switch_pl(dur_pl_cyc);
}

extern "C" void nexus_rtos_tick_isr(void) {
    g_tick_cnt = g_tick_cnt + 1U;
}

extern "C" void nexus_rtos_doorbell_isr(void) {
    BaseType_t woken = pdFALSE;
    const uint32_t token = 1U;
    if (g_evt_q != NULL) {
        xQueueSendFromISR(g_evt_q, &token, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

static void vTaskRouter(void* arg) {
    (void)arg;
    uint32_t tok = 0U;
    uint32_t idle_polls = 0U;
    for (;;) {
        if (g_router.halt_requested()) {
            taskDISABLE_INTERRUPTS();
            for (;;) { __asm__ volatile("wfi"); }
        }
        const uint32_t irq_mode = (g_router.telemetry().cmd_flags & 1U);
        if (irq_mode != 0U && !g_router.has_pending_work()) {
            (void)xQueueReceive(g_evt_q, &tok, pdMS_TO_TICKS(1));
        }
        sync_rtos_task_pool();
        if (g_router.take_stats_cleared()) {
            g_worker_exec_cnt = 0U;
            g_worker_seen_mask = 0U;
        }
        g_router.set_worker_stats(g_worker_exec_cnt, g_worker_seen_mask);
        const uint32_t handled = g_router.step_router(32U);
        g_mbox_status[3] = g_router.telemetry().heartbeat;
        g_mbox_status[4] = g_router.telemetry().active_state;
        g_mbox_status[5] = g_router.telemetry().active_epoch;
        g_mbox_status[6] = g_router.openamp_rebuilds();
        if (irq_mode == 0U) {
            if (handled == 0U && g_active_target_tasks > 3U) {
                ++idle_polls;
                if (idle_polls >= 256U) {
                    idle_polls = 0U;
                    vTaskDelay(pdMS_TO_TICKS(1));
                } else {
                    taskYIELD();
                }
            } else {
                idle_polls = 0U;
                taskYIELD();
            }
        } else {
            idle_polls = 0U;
        }
    }
}

static void vTaskTelemetry(void* arg) {
    (void)arg;
    for (;;) {
        g_router.poll_control();
        g_router.set_worker_stats(g_worker_exec_cnt, g_worker_seen_mask);
        g_router.publish_telemetry();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void vTaskPeerWorker(void* arg) {
    const uint32_t idx = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(arg));
    for (;;) {
        /* Deterministic lightweight work proving every active worker executes & context-switches */
        g_worker_acc = g_worker_acc * 1664525U + (idx + 1U);
        taskENTER_CRITICAL();
        g_worker_seen_mask = g_worker_seen_mask | (1U << (idx & 31U));
        g_worker_exec_cnt = g_worker_exec_cnt + 1U;
        taskEXIT_CRITICAL();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

extern "C" int main(void) {
    auto* prof = reinterpret_cast<volatile uint32_t*>(NEXUS_LPD_PROF_BASE);
    g_mbox_status[0] = NEXUS_TELEM_MAGIC;
    g_mbox_status[1] = NEXUS_CORE_ID;
    g_mbox_status[2] = 1U; /* FreeRTOS V10.6.1 */
    nexus_mmio_w32(prof, NEXUS_CPU_ACTIVE(kMyProfCpu), 1U);

    nexus::r5::R5RouterHooks hk{};
    hk.prof_mmio = prof;
    hk.link_a53 = reinterpret_cast<NexusOpenAmpShm32K*>(kMyBramBase);
    hk.link_peer = reinterpret_cast<NexusOpenAmpShm32K*>(NEXUS_OCM_LINK2_BASE);
    hk.kick_a53_fn = &kick_a53_cb;
    hk.kick_peer_r5_fn = &kick_peer_cb;

    g_router.init(NEXUS_CORE_ID, 1U, hk);
    g_router.set_footprint(52224U, 1792U, 4U);

    g_evt_q = xQueueCreate(16U, sizeof(uint32_t));
    xTaskCreate(vTaskRouter, "Router", 448U, NULL, 3U, NULL);
    xTaskCreate(vTaskTelemetry, "Telem", 320U, NULL, 2U, &g_telem_handle);
    for (uint32_t i = 0U; i < kMaxWorkerTasks; ++i) {
        char name[8] = { 'W', '0', '0', '\0', '\0', '\0', '\0', '\0' };
        name[1] = static_cast<char>('0' + (i / 10U));
        name[2] = static_cast<char>('0' + (i % 10U));
        xTaskCreate(vTaskPeerWorker, name, 224U, reinterpret_cast<void*>(static_cast<uintptr_t>(i)), 1U, &g_worker_handles[i]);
        if (i >= 1U) {
            vTaskSuspend(g_worker_handles[i]);
            g_worker_suspended[i] = 1U;
        } else {
            g_worker_suspended[i] = 0U;
        }
    }

    vTaskStartScheduler();
    for (;;) {}
}
