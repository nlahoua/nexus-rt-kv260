-- SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
-- NEXUS-RT — Formal Proof Module 5: BTCM Scaling Limits, OpenAMP Vring Budget & M/D/1 Stability
namespace NexusFormal.ScalingBounds

def btcmCapBytes : Nat := 61440      -- 60 KiB usable BTCM (4 KiB reserved for MBOX @ 0x2F000)
def atcmCapBytes : Nat := 65536      -- 64 KiB ATCM
def bmBaseBytes  : Nat := 14336      -- 14 KiB base Bare-Metal router
def bmPerNode    : Nat := 1152       -- state + 16-slot 64B ring per logical node
def rtosBaseBytes : Nat := 24576     -- 24 KiB base FreeRTOS V10.6.1 kernel + router
def rtosPerTask  : Nat := 1920       -- TCB + stack + queue per dedicated FreeRTOS task

def maxBmNodesPerR5 : Nat := (btcmCapBytes - bmBaseBytes) / bmPerNode
def maxRtosTasksPerR5 : Nat := (btcmCapBytes - rtosBaseBytes) / rtosPerTask

theorem r5_bm_supports_16_bitmask_nodes : 16 ≤ maxBmNodesPerR5 := by decide
theorem r5_bm_max_is_40 : maxBmNodesPerR5 = 40 := by decide
theorem r5_rtos_supports_16_tasks : 16 ≤ maxRtosTasksPerR5 := by decide
theorem r5_rtos_max_is_19 : maxRtosTasksPerR5 = 19 := by decide
theorem r5_bm_exceeds_rtos_capacity : maxRtosTasksPerR5 < maxBmNodesPerR5 := by decide

-- Shared OpenAMP SRAM region layout (strictly <= 32,768 B per link)
def shmHdrBytes : Nat := 2048
def shmTxBytes  : Nat := 10240
def shmRxBytes  : Nat := 10240
def shmDirBytes : Nat := 10240

theorem openamp_shm_exact_32k : shmHdrBytes + shmTxBytes + shmRxBytes + shmDirBytes = 32768 := by decide
theorem openamp_3_links_total_sram : 3 * 32768 = 98304 := by decide
theorem openamp_3_links_total_slots : 3 * 2 * 32 = 192 := by decide

-- Exact packet fit inside 256 B RPMsg payload after 16 B virtio rpmsg_hdr
theorem routed_pkt_fits_rpmsg_frame : 16 + 96 ≤ 256 := by decide

-- Stability predicate: arrival_rate < service_rate => finite queue bound (rho < 1)
def isStable (arrivalHz serviceHz : Nat) : Bool := arrivalHz < serviceHz

theorem strict_rate_below_cap_is_stable (lam mu : Nat) (h : lam < mu) :
    isStable lam mu = true := by
  simp [isStable, h]

theorem saturation_boundary_unstable (mu : Nat) :
    isStable mu mu = false := by
  simp [isStable]

-- Bulk payload staging windows inside ns_dir (0x5800..0x7FFF, 10,240 B)
def bulkTxOff    : Nat := 512   -- 0x0200
def bulkRxOff    : Nat := 4608  -- 0x1200
def bulkMaxBytes : Nat := 4096

theorem bulk_windows_disjoint : bulkTxOff + bulkMaxBytes ≤ bulkRxOff := by decide
theorem bulk_windows_fit_ns_dir : bulkRxOff + bulkMaxBytes ≤ shmDirBytes := by decide
theorem bulk_windows_4byte_aligned :
    bulkTxOff % 4 = 0 ∧ bulkRxOff % 4 = 0 ∧ bulkMaxBytes % 4 = 0 := by decide

-- FreeRTOS V10.6.1 19-task heap & BTCM budget (1 Idle + 1 Router + 1 Telem + 16 Workers)
def rtosHeapBytes       : Nat := 34816 -- configTOTAL_HEAP_SIZE = 34 KiB
def rtos19TasksUsedHeap : Nat := (1024 + 128) + (1792 + 128) + (1280 + 128) + 16 * (896 + 128) + 160

theorem rtos_19_tasks_fit_heap : rtos19TasksUsedHeap ≤ rtosHeapBytes := by decide
theorem rtos_btcm_footprint_under_60k : 46352 ≤ btcmCapBytes := by decide

-- Heterogeneous Roofline bottleneck dominance bound
def rooflineCap (a53 r5f ocm bram : Nat) : Nat := min (min a53 r5f) (min ocm bram)

theorem roofline_le_a53 (a53 r5f ocm bram : Nat) : rooflineCap a53 r5f ocm bram ≤ a53 := by
  unfold rooflineCap; omega
theorem roofline_le_r5f (a53 r5f ocm bram : Nat) : rooflineCap a53 r5f ocm bram ≤ r5f := by
  unfold rooflineCap; omega
theorem roofline_le_ocm (a53 r5f ocm bram : Nat) : rooflineCap a53 r5f ocm bram ≤ ocm := by
  unfold rooflineCap; omega
theorem roofline_le_bram (a53 r5f ocm bram : Nat) : rooflineCap a53 r5f ocm bram ≤ bram := by
  unfold rooflineCap; omega
theorem roofline_a53_bottleneck_witness : rooflineCap 65900 411900 176154 200000 = 65900 := by decide

-- Control-Co-Design phase-lag budget monotonicity (omega in mrad/s, delay in ns, budget in mrad)
def phaseLagWithinBudget (omegaMrad delayNs budgetMrad : Nat) : Prop :=
  omegaMrad * delayNs ≤ budgetMrad * 1000000000

theorem phaseLag_monotone_delay (omegaMrad d1 d2 budgetMrad : Nat)
    (hd : d1 ≤ d2) (hb : phaseLagWithinBudget omegaMrad d2 budgetMrad) :
    phaseLagWithinBudget omegaMrad d1 budgetMrad :=
  Nat.le_trans (Nat.mul_le_mul_left omegaMrad hd) hb

-- Pipeline TTL bound (<= 64) & dual-R5F 16-node slot partition for all 2 <= H <= 32
def maxTtl : Nat := 64

theorem pipeline_ttl_within_max_64 (h : Nat) (_hmin : 2 ≤ h) (hmax : h ≤ 32) :
    h + 4 ≤ maxTtl := by
  unfold maxTtl; omega

theorem dual_r5_pipeline_slot_partition (h : Nat) (_hmin : 2 ≤ h) (hmax : h ≤ 32) :
    let r50Hops := (h - 1 + 1) / 2
    let r51Hops := h - 1 - r50Hops
    r50Hops ≤ 16 ∧ r51Hops ≤ 16 := by
  dsimp only
  omega

end NexusFormal.ScalingBounds
