/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef NEXUS_3D_TWIN_H
#define NEXUS_3D_TWIN_H

#include <stdint.h>

typedef struct {
    uint32_t topo_state;
    uint32_t topo_epoch;
    uint32_t active_nodes;
    uint32_t openamp_rebuilds;
    uint32_t rate_hz;
    uint32_t rtt_p50_ns;
    uint32_t rtt_p99_ns;
    uint32_t jitter_ewma_ns;
    uint32_t jitter_max_ns;
    uint32_t ctx_sw_r5f0;
    uint32_t ctx_sw_r5f1;
    uint32_t is_silicon;
    uint64_t active_mask;
    uint64_t fault_mask;
    uint64_t visited_mask;
    uint8_t  hop_trace[8];
    float    cpu_pct[6];
    float    q_hwm_pct[8];
    float    power_w;
    float    temp_pl_c;
    uint32_t hist32[32];
    uint32_t test_step;
    uint32_t test_total;
    char     test_banner[96];
    uint32_t sweep_len;
    uint32_t sweep_rate_khz[8];
    float    sweep_deliv_khz[8];
    float    sweep_p99_us[8];
    /* Extended evaluation telemetry */
    uint32_t exec_os_mode;
    uint32_t rtos_tasks;
    uint32_t thread_mode;
    uint32_t dir_mode;
    uint32_t payload_bytes;
    uint32_t bottleneck_id;
    float    roofline_pct;
    uint32_t rtt_p999_ns;
    float    edjp_uj_msg;
} NexusTwinState;

int  nexus_twin_init(void);
void nexus_twin_render(int width, int height, double t_sec, const NexusTwinState *st);
void nexus_twin_shutdown(void);

#endif /* NEXUS_3D_TWIN_H */
