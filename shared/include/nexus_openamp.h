/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — Persistent OpenAMP / VirtIO 1.0 Split Vring + RPMsg Wire Layout
 *
 * 3 Physically Isolated Persistent OpenAMP Links (0 teardowns on topology switch):
 *   Link 0: A53   <-> R5F_0 in BRAM_CH0 (32 KiB: FPD 0xA004_0000 / LPD 0x8001_0000)
 *   Link 1: A53   <-> R5F_1 in BRAM_CH1 (32 KiB: FPD 0xA005_0000 / LPD 0x8002_0000)
 *   Link 2: R5F_0 <-> R5F_1 in Non-Secure OCM (32 KiB: 0xFFFE_0000..0xFFFE_7FFF)
 *
 * Wire format strictly follows Linux drivers/rpmsg/virtio_rpmsg_bus.c (16B rpmsg_hdr)
 * and RPMsg Name-Service announcement on endpoint 53.
 */
#ifndef NEXUS_OPENAMP_H
#define NEXUS_OPENAMP_H

#include <stdint.h>
#include "nexus_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEXUS_OPENAMP_MAGIC             0x4E584F41U /* "NXOA" */
#define NEXUS_TELEM_MAGIC               0x4E585254U /* "NXRT" */
#define NEXUS_VRING_NUM_DESC            32U
#define NEXUS_RPMSG_BUF_SIZE            256U

/* Standard RPMsg Name Service & Persistent Application Endpoints */
#define NEXUS_RPMSG_NS_EPT_ADDR         53U
#define NEXUS_RPMSG_NS_CREATE           0U
#define NEXUS_RPMSG_EPT_CTRL_A53        100U
#define NEXUS_RPMSG_EPT_CTRL_R5F0       101U
#define NEXUS_RPMSG_EPT_CTRL_R5F1       102U
#define NEXUS_RPMSG_EPT_ROUTER_A53      200U
#define NEXUS_RPMSG_EPT_ROUTER_R5F0     201U
#define NEXUS_RPMSG_EPT_ROUTER_R5F1     202U

#define NEXUS_VRING_DESC_F_NEXT         1U
#define NEXUS_VRING_DESC_F_WRITE        2U

/* Shared 32 KiB region offsets (identical for BRAM_CH0, BRAM_CH1, and OCM Link 2) */
#define NEXUS_SHM_HDR_OFF               0x0000U /* 2,048 B header + double-buffered route tables */
#define NEXUS_SHM_TX_VRING_OFF          0x0800U /* 10,240 B (dir 0 -> 1) */
#define NEXUS_SHM_RX_VRING_OFF          0x3000U /* 10,240 B (dir 1 -> 0) */
#define NEXUS_SHM_DIR_RSVD_OFF          0x5800U /* 10,240 B NS directory / .resource_table mirror */
#define NEXUS_SHM_TOTAL_BYTES           0x8000U /* 32,768 B */

/* Bulk payload staging windows inside ns_dir[10240] (for 64 B..4 KiB payload sweeps) */
#define NEXUS_BULK_TX_OFF               0x0200U /* 4 KiB: A53 -> R5F staging */
#define NEXUS_BULK_RX_OFF               0x1200U /* 4 KiB: R5F -> A53 copy/checksum mirror */
#define NEXUS_BULK_MAX_BYTES            4096U

/* Linux-compatible 16-byte RPMsg wire header */
typedef struct {
    uint32_t src;
    uint32_t dst;
    uint32_t reserved;
    uint16_t len;
    uint16_t flags;
} __attribute__((packed)) NexusRpmsgHdr;

/* Standard RPMsg Name-Service announcement payload (addr = 53) */
typedef struct {
    char     name[32];
    uint32_t addr;
    uint32_t flags;
} __attribute__((packed)) NexusRpmsgNsMsg;

/* Standard VirtIO 1.0 split vring structures (32 descriptors) */
typedef struct {
    volatile uint64_t addr;
    volatile uint32_t len;
    volatile uint16_t flags;
    volatile uint16_t next;
} NexusVringDesc;

typedef struct {
    volatile uint16_t flags;
    volatile uint16_t idx;
    volatile uint16_t ring[NEXUS_VRING_NUM_DESC];
    volatile uint16_t used_event;
    volatile uint16_t pad;
} NexusVringAvail;

typedef struct {
    volatile uint32_t id;
    volatile uint32_t len;
} NexusVringUsedElem;

typedef struct {
    volatile uint16_t flags;
    volatile uint16_t idx;
    NexusVringUsedElem ring[NEXUS_VRING_NUM_DESC];
    volatile uint16_t avail_event;
    volatile uint16_t pad;
} NexusVringUsed;

/* One unidirectional 32-slot VirtIO/RPMsg vring (total <= 10,240 B) */
typedef struct {
    NexusVringDesc     desc[NEXUS_VRING_NUM_DESC];       /* 512 B */
    NexusVringAvail    avail;                            /* 72 B */
    uint32_t           pad0[14];                         /* align to 640 B */
    NexusVringUsed     used;                             /* 264 B */
    uint32_t           pad1[30];                         /* align to 1024 B */
    volatile uint8_t   buf[NEXUS_VRING_NUM_DESC][NEXUS_RPMSG_BUF_SIZE]; /* 8,192 B */
} NexusVringChannel32;

/* 2,048-byte Link Control, Staged Routing Table Bank A/B & Telemetry Header */
typedef struct {
    volatile uint32_t magic;                /* 0x000: NEXUS_OPENAMP_MAGIC */
    volatile uint32_t version;              /* 0x004: NEXUS_ABI_VERSION */
    volatile uint32_t link_id;              /* 0x008: 0=A53-R5F0, 1=A53-R5F1, 2=R5F0-R5F1 */
    volatile uint32_t ns_announced;         /* 0x00C: bit0=side0, bit1=side1 */
    volatile uint32_t active_bank;          /* 0x010: 0=Bank A, 1=Bank B (atomic commit flip) */
    volatile uint32_t staged_epoch;         /* 0x014: Epoch awaiting ACK */
    volatile uint32_t table_seqlock;        /* 0x018: odd=A53 writing, even=stable */
    volatile uint32_t telem_seqlock;        /* 0x01C: odd=R5F writing, even=stable */
    volatile uint32_t host_cmd_flags;       /* 0x020: NEXUS_CMD_FLAG_* */
    volatile uint32_t host_cmd_seq;         /* 0x024: Monotonic host control sequence */
    volatile uint32_t host_inject_rate_hz;  /* 0x028: Optional R5F self-check pace */
    volatile uint32_t host_reserved[5];     /* 0x02C..0x03F: [0]=ocm_stress_cnt, [1]=r5_tx_gen_budget, [2]=target_rtos_tasks */
    volatile uint32_t pad_a[48];            /* 0x040..0x0FF */
    NexusRoutingTablePod table_bank[2];     /* 0x100..0x37F: 2 x 320 B = 640 B */
    volatile uint32_t pad_b[32];            /* 0x380..0x3FF */
    NexusR5TelemetryPod  telem;             /* 0x400..0x47F: 128 B */
    volatile uint32_t pad_c[224];           /* 0x480..0x7FF: 896 B */
} NexusLinkShmHeader;

/* Complete 32 KiB Persistent OpenAMP Shared Region */
typedef struct {
    NexusLinkShmHeader  hdr;                /* 0x0000..0x07FF */
    NexusVringChannel32 tx;                 /* 0x0800..0x2FFF (dir 0 -> 1) */
    uint8_t             pad_tx[10240 - sizeof(NexusVringChannel32)];
    NexusVringChannel32 rx;                 /* 0x3000..0x57FF (dir 1 -> 0) */
    uint8_t             pad_rx[10240 - sizeof(NexusVringChannel32)];
    volatile uint8_t    ns_dir[10240];      /* 0x5800..0x7FFF */
} NexusOpenAmpShm32K;

#ifdef __cplusplus
static_assert(sizeof(NexusRoutingTablePod) == 320U, "NexusRoutingTablePod must be 320 B");
static_assert(sizeof(NexusRoutedPacketPod) == 64U, "NexusRoutedPacketPod must be 64 B");
static_assert(sizeof(NexusRoutedPacketPod) <= (NEXUS_RPMSG_BUF_SIZE - sizeof(NexusRpmsgHdr)),
              "NexusRoutedPacketPod must fit inside 256 B RPMsg buffer");
static_assert(sizeof(NexusR5TelemetryPod) == 128U, "NexusR5TelemetryPod must be 128 B");
static_assert(sizeof(NexusVringChannel32) <= 10240U, "NexusVringChannel32 must fit 10 KiB slot");
static_assert(sizeof(NexusLinkShmHeader) == 2048U, "NexusLinkShmHeader must be 2048 B");
static_assert(sizeof(NexusOpenAmpShm32K) == 32768U, "NexusOpenAmpShm32K must be 32 KiB");
#endif

#ifdef __cplusplus
}
#endif

#endif /* NEXUS_OPENAMP_H */
