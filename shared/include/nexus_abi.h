/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — Dynamic Topology State Machine, 64-Bit Bitmask Routing Table & Packet ABI
 * Target: AMD/Xilinx Kria KV260 (4x Cortex-A53 + 2x Cortex-R5F Split + 200 MHz PL)
 *
 * Logical-to-Physical Domain Partition (64 nodes in a single uint64_t bitmask):
 *   Nodes  0..31 (0x00000000FFFFFFFFULL) -> Cortex-A53 Isolated RT (cpu2-3)
 *   Nodes 32..47 (0x0000FFFF00000000ULL) -> Cortex-R5F_0 Zero-Wait TCM (380.93 MHz)
 *   Nodes 48..63 (0xFFFF000000000000ULL) -> Cortex-R5F_1 Zero-Wait TCM (380.93 MHz)
 */
#ifndef NEXUS_ABI_H
#define NEXUS_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEXUS_ABI_VERSION               0x00010000U
#define NEXUS_MAX_NODES                 64U
#define NEXUS_MAX_A53_NODES             32U
#define NEXUS_MAX_R5F_NODES_PER_CORE    16U
#define NEXUS_MAX_HOP_TRACE             8U
#define NEXUS_MAX_TTL                   64U

#define NEXUS_DOM_A53                   0U
#define NEXUS_DOM_R5F0                  1U
#define NEXUS_DOM_R5F1                  2U
#define NEXUS_DOM_COUNT                 3U

#define NEXUS_MASK_A53                  0x00000000FFFFFFFFULL
#define NEXUS_MASK_R5F0                 0x0000FFFF00000000ULL
#define NEXUS_MASK_R5F1                 0xFFFF000000000000ULL

#define NEXUS_NODE_SINK                 0U
#define NEXUS_NODE_INVALID              0xFFU

/* 8-State Dynamic Topology FSM */
enum NexusTopoState {
    NEXUS_TOPO_BOOT_INIT            = 0,
    NEXUS_TOPO_IDLE_STANDBY         = 1,
    NEXUS_TOPO_STAR_HUB_SPOKE       = 2,
    NEXUS_TOPO_RING_3CORE           = 3,
    NEXUS_TOPO_PIPELINE_DAISY       = 4,
    NEXUS_TOPO_MESH_BITMASK         = 5,
    NEXUS_TOPO_FAILOVER_BYPASS      = 6,
    NEXUS_TOPO_SATURATION_SWEEP     = 7,
    NEXUS_TOPO_COUNT                = 8
};

/* Packet forwarding mode flags */
#define NEXUS_PKT_FLAG_UNICAST_CHAIN    (1U << 0) /* Follow routing table primary/backup next */
#define NEXUS_PKT_FLAG_BITMASK_MCAST    (1U << 1) /* Fan out over 64-bit dst_bitmask */
#define NEXUS_PKT_FLAG_ECHO_ACK         (1U << 2) /* Completion reply returning to src_node */
#define NEXUS_PKT_FLAG_SWEEP_PROBE      (1U << 3) /* Marked saturation sweep measurement packet */
#define NEXUS_PKT_FLAG_UNI_SIMPLEX      (1U << 4) /* One-way PL timestamp push (no echo reply) */
#define NEXUS_PKT_FLAG_OCM_STRESS       (1U << 5) /* Decoupled R5F_0 <-> R5F_1 OCM Link 2 burst */
#define NEXUS_PKT_FLAG_FULL_DUPLEX      (1U << 6) /* Simultaneous bidirectional traffic marker */
#define NEXUS_PKT_FLAG_BULK_4K          (1U << 7) /* Bulk payload copy/checksum in ns_dir */
#define NEXUS_PKT_FLAG_CRC32C           (1U << 8) /* End-to-end CRC-32C check/recompute in datapath */
#define NEXUS_PKT_FLAG_CTRL_LOOP        (1U << 9) /* Fixed-point PID control step on R5F */

/* Host control flags (NexusLinkShmHeader::host_cmd_flags) */
#define NEXUS_CMD_FLAG_IRQ_MODE         (1U << 0)
#define NEXUS_CMD_FLAG_CLEAR_STATS      (1U << 1)
#define NEXUS_CMD_FLAG_INTER_R5_EN      (1U << 2)
#define NEXUS_CMD_FLAG_COMMIT_REQ       (1U << 3)
#define NEXUS_CMD_FLAG_OCM_STRESS       (1U << 4) /* Trigger autonomous R5F_0 <-> R5F_1 OCM burst */
#define NEXUS_CMD_FLAG_R5_TX_GEN        (1U << 5) /* Enable reverse R5F -> A53 BI-FULL generator */
#define NEXUS_CMD_FLAG_PREPARE_REQ      (1U << 6) /* 2PC Phase 1: stage & validate without flipping active_tbl_ */
#define NEXUS_CMD_FLAG_ABORT_REQ        (1U << 7) /* 2PC Abort: discard staged_tbl_, preserve active_tbl_ */
#define NEXUS_CMD_FLAG_HALT_CRASH       (1U << 8) /* Controlled silent-halt crash injection for failover tests */
#define NEXUS_CMD_FLAG_PREPARE_BANK1    (1U << 9) /* Explicit bank selector (0=bank0, 1=bank1) for 2PC PREPARE */

/* Telemetry error flag bits (NexusR5TelemetryPod::err_flags) */
#define NEXUS_ERR_CRC_MISMATCH          (1U << 0)
#define NEXUS_ERR_VRING_DROP            (1U << 1)
#define NEXUS_ERR_LOCAL_Q_DROP          (1U << 2)
#define NEXUS_ERR_STAGED_REJECT         (1U << 3)

#define NEXUS_OCM_STRESS_DONE_MAGIC     0x4F434D44U /* "OCMD" */

/* Routing table mode */
#define NEXUS_RMODE_TABLE               0U
#define NEXUS_RMODE_BITMASK             1U
#define NEXUS_RMODE_HYBRID              2U

/* Barrier commit status */
#define NEXUS_BARRIER_IDLE              0U
#define NEXUS_BARRIER_ACCEPTED          1U
#define NEXUS_BARRIER_REJECTED          2U
#define NEXUS_BARRIER_TIMEOUT           3U

/* 4-byte compact routing entry per logical node (64 * 4 = 256 B) */
typedef struct {
    uint8_t primary_next;   /* Next hop in nominal mode (0 = sink/done) */
    uint8_t backup_next;    /* Failover next hop if primary_next bit is set in fault_node_mask */
    uint8_t flags;          /* bit0=local_compute, bit1=terminal_sink, bit2=bypass_ok */
    uint8_t cost_weight;    /* Analytical hop weight (for path cost telemetry) */
} NexusRouteEntry;

/* 320-byte Double-Buffered Routing Table POD (fits comfortably in BRAM header & BTCM) */
typedef struct {
    uint32_t epoch;                 /* Monotonic strictly increasing topology epoch */
    uint32_t topo_state;            /* NexusTopoState */
    uint32_t route_mode;            /* NEXUS_RMODE_* */
    uint32_t active_node_count;     /* Popcount of active_node_mask (1..64) */
    uint64_t active_node_mask;      /* Enabled logical nodes */
    uint64_t fault_node_mask;       /* Failed/bypassed nodes (excluded from forwarding) */
    uint64_t port_reach_mask[3];    /* Reachability bitmask per domain [A53, R5F0, R5F1] */
    uint32_t hop_limit;             /* Default TTL bound (<= NEXUS_MAX_TTL) */
    uint32_t reserved;
    NexusRouteEntry entries[NEXUS_MAX_NODES]; /* 256 B */
} NexusRoutingTablePod;

/* 64-byte Routed Packet POD (80 B on wire with 16 B RPMsg hdr inside 256 B buffer) */
typedef struct {
    uint64_t t_inject_pl;                       /* 200 MHz PL 64b timestamp at source injection */
    uint64_t dst_bitmask;                       /* Remaining destination bitmask (multicast) */
    uint64_t visited_bitmask;                   /* Bitmask of every logical node traversed */
    uint32_t pkt_seq;                           /* Monotonic packet sequence number */
    uint32_t topo_epoch;                        /* Epoch stamped at injection */
    uint32_t payload_word;                      /* Integrity / synthetic compute payload */
    uint32_t flags;                             /* NEXUS_PKT_FLAG_* */
    uint8_t  src_node;                          /* Logical source node (0..63) */
    uint8_t  cur_node;                          /* Current target node for this hop */
    uint8_t  ttl;                               /* Strictly decreasing hop budget (loop freedom) */
    uint8_t  hop_count;                         /* Hops completed so far */
    uint8_t  hop_trace[NEXUS_MAX_HOP_TRACE];    /* First 8 visited node IDs for 3D path tracing */
    uint32_t compute_iters;                     /* Optional per-hop deterministic MAC load */
    uint32_t checksum;                          /* CRC-32C or fast integrity tag */
} NexusRoutedPacketPod;

/* Compact per-R5F telemetry exported via SeqLock in BRAM header */
typedef struct {
    uint32_t magic;                 /* 0x4E585254 "NXRT" */
    uint32_t core_id;               /* 0=R5F_0, 1=R5F_1 */
    uint32_t os_mode;               /* 0=BareMetal, 1=FreeRTOS V10.6.1 */
    uint32_t heartbeat;
    uint32_t active_epoch;
    uint32_t active_state;
    uint32_t ack_epoch;             /* Last barrier epoch ACKed */
    uint32_t ack_status;            /* NEXUS_BARRIER_* */
    uint32_t openamp_rebuilds;      /* INVARIANT: MUST stay 0 across topology switches */
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t local_hops;
    uint32_t ttl_drops;
    uint32_t queue_drops;
    uint32_t r5_cpu_busy_pm;        /* 0..1000 permille */
    uint32_t ctx_sw_count;
    uint32_t ctx_sw_last_pl_cyc;
    uint32_t ctx_sw_max_pl_cyc;
    uint32_t queue_hwm_local;
    uint32_t queue_hwm_inter_r5;
    uint32_t stack_hwm_bytes;
    uint32_t btcm_used_bytes;
    uint32_t active_tasks;
    uint32_t last_hop_trace_lo;     /* Packed last 4 node IDs for live 3D UI */
    uint32_t last_hop_trace_hi;     /* Packed next 4 node IDs for live 3D UI */
    uint32_t last_visited_lo;
    uint32_t last_visited_hi;
    uint32_t err_flags;
    uint32_t cmd_flags;             /* bit0=irq_mode, bit1=clear_stats, bit2=enable_inter_r5 */
    uint32_t reserved[3];
} NexusR5TelemetryPod;

/* Inline domain helper shared identically by A53, R5F_0, R5F_1, and tests */
static inline uint8_t nexus_domain_of(uint8_t node_id) {
    if (node_id < 32U) return NEXUS_DOM_A53;
    if (node_id < 48U) return NEXUS_DOM_R5F0;
    return NEXUS_DOM_R5F1;
}

static inline uint64_t nexus_domain_mask(uint8_t dom) {
    if (dom == NEXUS_DOM_A53) return NEXUS_MASK_A53;
    if (dom == NEXUS_DOM_R5F0) return NEXUS_MASK_R5F0;
    return NEXUS_MASK_R5F1;
}

static inline const char* nexus_topo_state_name(uint32_t s) {
    switch (s) {
        case NEXUS_TOPO_BOOT_INIT:        return "BOOT_INIT";
        case NEXUS_TOPO_IDLE_STANDBY:     return "IDLE_STANDBY";
        case NEXUS_TOPO_STAR_HUB_SPOKE:   return "STAR_HUB_SPOKE";
        case NEXUS_TOPO_RING_3CORE:       return "RING_3CORE";
        case NEXUS_TOPO_PIPELINE_DAISY:   return "PIPELINE_DAISY";
        case NEXUS_TOPO_MESH_BITMASK:     return "MESH_BITMASK";
        case NEXUS_TOPO_FAILOVER_BYPASS:  return "FAILOVER_BYPASS";
        case NEXUS_TOPO_SATURATION_SWEEP: return "SATURATION_SWEEP";
        default:                          return "UNKNOWN";
    }
}

static inline int nexus_topo_transition_allowed(uint32_t from_s, uint32_t to_s) {
    if (from_s >= NEXUS_TOPO_COUNT || to_s >= NEXUS_TOPO_COUNT) return 0;
    if (from_s == to_s) return 1;
    if (to_s == NEXUS_TOPO_FAILOVER_BYPASS) return 1; /* Failover reachable from every state */
    if (from_s == NEXUS_TOPO_BOOT_INIT) return (to_s == NEXUS_TOPO_IDLE_STANDBY);
    if (to_s == NEXUS_TOPO_BOOT_INIT) return 0;       /* Cannot re-enter bootinit after init */
    return 1; /* All operational topologies hot-switch seamlessly without OpenAMP rebuild */
}

static inline uint32_t nexus_popcount64(uint64_t x) {
    uint32_t c = 0U;
    while (x != 0ULL) {
        x &= (x - 1ULL);
        ++c;
    }
    return c;
}

static inline uint8_t nexus_ctz64(uint64_t x) {
    uint8_t n = 0U;
    if (x == 0ULL) return 64U;
    while ((x & 1ULL) == 0ULL) {
        x >>= 1;
        ++n;
    }
    return n;
}

#ifdef __cplusplus
}
#endif

#endif /* NEXUS_ABI_H */
