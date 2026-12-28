/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — 1080p Arm Mali-400 MP2 DRM/KMS/GBM/GLES2 HDMI Cockpit
 * Reads /dev/shm/nexus_ui_shm (written by nexus_daemon on cpu2-3), runs pinned to cpu0-1.
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "dash_gfx.h"
#include "drm_kms.h"
#include "egl_ctx.h"
#include "nexus_3d_twin.h"

#define NEXUS_UI_SHM_PATH  "/dev/shm/nexus_ui_shm"
#define NEXUS_UI_SHM_MAGIC 0x4E585549U

typedef struct {
    uint32_t magic, topo_state, topo_epoch, active_nodes;
    uint32_t openamp_rebuilds, rate_hz, rtt_p50_ns, rtt_p99_ns;
    uint32_t jitter_ewma_ns, jitter_max_ns, ctx_sw_r5f0, ctx_sw_r5f1;
    uint32_t is_silicon, pad0;
    uint64_t active_mask, fault_mask, visited_mask;
    uint8_t  hop_trace[8];
    float    cpu_pct[6], q_hwm_pct[8], power_w, temp_pl_c;
    uint32_t hist32[32];
    int32_t  preview_state;
    uint32_t test_step;
    uint32_t test_total;
    char     test_banner[96];
    uint32_t sweep_len;
    uint32_t sweep_rate_khz[8];
    float    sweep_deliv_khz[8];
    float    sweep_p99_us[8];
    uint32_t exec_os_mode;
    uint32_t rtos_tasks;
    uint32_t thread_mode;
    uint32_t dir_mode;
    uint32_t payload_bytes;
    uint32_t bottleneck_id;
    float    roofline_pct;
    uint32_t rtt_p999_ns;
    float    edjp_uj_msg;
} NexusUiShm;

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static double mono_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    const char *snap_ppm = NULL;
    int offscreen = 0;
    int max_frames = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--snap") == 0 && i + 1 < argc) {
            snap_ppm = argv[++i];
            max_frames = 8;
        } else if (strcmp(argv[i], "--offscreen") == 0) {
            offscreen = 1;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    DrmKms drm;
    memset(&drm, 0, sizeof(drm));
    if (drm_kms_init(&drm, "/dev/dri/card0", 1920, 1080, offscreen) != 0) {
        if (drm_kms_init(&drm, "/dev/dri/card0", 1920, 1080, 1) != 0) {
            fprintf(stderr, "[nexus_hdmi_viz] drm_kms_init failed\n");
            return 1;
        }
        offscreen = 1;
    }
    EglCtx egl;
    memset(&egl, 0, sizeof(egl));
    if (egl_ctx_init(&egl, drm.gbm, drm.gbm_surf, (int)drm.width, (int)drm.height, offscreen, 0) != 0) {
        fprintf(stderr, "[nexus_hdmi_viz] egl_ctx_init failed\n");
        drm_kms_cleanup(&drm);
        return 1;
    }
    if (nexus_twin_init() != 0) {
        fprintf(stderr, "[nexus_hdmi_viz] nexus_twin_init failed\n");
        egl_ctx_cleanup(&egl);
        drm_kms_cleanup(&drm);
        return 1;
    }

    const NexusUiShm *shm = NULL;
    int sfd = open(NEXUS_UI_SHM_PATH, O_RDONLY);
    if (sfd >= 0) {
        void *p = mmap(NULL, sizeof(NexusUiShm), PROT_READ, MAP_SHARED, sfd, 0);
        if (p != MAP_FAILED) shm = (const NexusUiShm *)p;
        close(sfd);
    }

    int frames = 0;
    while (!g_stop && (max_frames == 0 || frames < max_frames)) {
        NexusTwinState st;
        memset(&st, 0, sizeof(st));
        st.topo_state = 3; st.active_nodes = 16; st.rate_hz = 20000;
        st.active_mask = 0x000F000F000000FFULL;
        st.hop_trace[0] = 0; st.hop_trace[1] = 32; st.hop_trace[2] = 48; st.hop_trace[3] = 0;
        if (shm && shm->magic == NEXUS_UI_SHM_MAGIC) {
            st.topo_state       = shm->topo_state;
            st.topo_epoch       = shm->topo_epoch;
            st.active_nodes     = shm->active_nodes;
            st.openamp_rebuilds = shm->openamp_rebuilds;
            st.rate_hz          = shm->rate_hz;
            st.rtt_p50_ns       = shm->rtt_p50_ns;
            st.rtt_p99_ns       = shm->rtt_p99_ns;
            st.jitter_ewma_ns   = shm->jitter_ewma_ns;
            st.jitter_max_ns    = shm->jitter_max_ns;
            st.ctx_sw_r5f0      = shm->ctx_sw_r5f0;
            st.ctx_sw_r5f1      = shm->ctx_sw_r5f1;
            st.is_silicon       = shm->is_silicon;
            st.active_mask      = shm->active_mask;
            st.fault_mask       = shm->fault_mask;
            st.visited_mask     = shm->visited_mask;
            memcpy(st.hop_trace, shm->hop_trace, sizeof(st.hop_trace));
            memcpy(st.cpu_pct, shm->cpu_pct, sizeof(st.cpu_pct));
            memcpy(st.q_hwm_pct, shm->q_hwm_pct, sizeof(st.q_hwm_pct));
            st.power_w          = shm->power_w;
            st.temp_pl_c        = shm->temp_pl_c;
            memcpy(st.hist32, shm->hist32, sizeof(st.hist32));
            st.test_step        = shm->test_step;
            st.test_total       = shm->test_total;
            memcpy(st.test_banner, shm->test_banner, sizeof(st.test_banner));
            st.test_banner[sizeof(st.test_banner) - 1] = '\0';
            st.sweep_len        = shm->sweep_len > 8 ? 8 : shm->sweep_len;
            memcpy(st.sweep_rate_khz, shm->sweep_rate_khz, sizeof(st.sweep_rate_khz));
            memcpy(st.sweep_deliv_khz, shm->sweep_deliv_khz, sizeof(st.sweep_deliv_khz));
            memcpy(st.sweep_p99_us, shm->sweep_p99_us, sizeof(st.sweep_p99_us));
            st.exec_os_mode     = shm->exec_os_mode;
            st.rtos_tasks       = shm->rtos_tasks;
            st.thread_mode      = shm->thread_mode;
            st.dir_mode         = shm->dir_mode;
            st.payload_bytes    = shm->payload_bytes;
            st.bottleneck_id    = shm->bottleneck_id;
            st.roofline_pct     = shm->roofline_pct;
            st.rtt_p999_ns      = shm->rtt_p999_ns;
            st.edjp_uj_msg      = shm->edjp_uj_msg;
        }

        if (!offscreen) (void)drm_kms_acquire(&drm);
        nexus_twin_render((int)drm.width, (int)drm.height, mono_sec(), &st);
        if (snap_ppm && frames + 1 == max_frames) {
            egl_save_screenshot_ppm(snap_ppm, (int)drm.width, (int)drm.height);
        }
        (void)egl_ctx_swap(&egl);
        if (!offscreen) (void)drm_kms_present(&drm);
        ++frames;
        usleep(16000);
    }

    nexus_twin_shutdown();
    egl_ctx_cleanup(&egl);
    drm_kms_cleanup(&drm);
    return 0;
}
