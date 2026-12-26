# NEXUS-RT — Architecture, Vivado `2026.2` Implementation & 200 MHz AXI-Lite Profiler

## 3-Layer Event-Driven Blueprint
- **Layer 1 (Transport & Hardware):** Persistent OpenAMP VirtIO 1.0 split vrings (`BRAM_CH0` @ `0xA004_0000`/`0x8001_0000`, `BRAM_CH1` @ `0xA005_0000`/`0x8002_0000`, Non-Secure `OCM Link 2` @ `0xFFFE_0000`), `nexus_axilite_profiler` (`0xA001_0000`/`0x8000_0000`).
- **Layer 2 (Single-Owner Nodes & Gateway):** `A53LogicalNode` (`0..31`) and `R5DynamicRouterNode` (`32..47` on `R5F_0`, `48..63` on `R5F_1`) using flat PODs, `BoundedRingQueue`, `LatestValueSlot` (atomic odd/even SeqLock), `StagedConfigMailbox`, and `0 -> !=0` `WakeupNotifier`.
- **Layer 3 (Dynamic Topology FSM & Barrier):** `TopologyFsm` + All-or-Nothing `DualPeerBarrier` switching double-buffered routing tables & 64-bit bitmasks with `openamp_rebuilds == 0`, including non-destructive attach synchronization (`sync_from_hw` + explicit target-bank staging).

## Dual-R5F TCM & Static Stack Footprint

| ELF Variant | ATCM (`64 KiB`) | BTCM (`60 KiB`) | `libc malloc` | `.rodata.rsc_table` | Max Stack Fn | Dynamic Frames |
|---|---:|---:|:---:|:---:|---:|---:|
| `nexus_r5f0_bm.elf` | `7,996 B` (`12.2%`) | `11,088 B` (`18.0%`) | `0` | Yes | `376 B / 4096 B` | `0` |
| `nexus_r5f1_bm.elf` | `8,000 B` (`12.2%`) | `11,088 B` (`18.0%`) | `0` | Yes | `376 B / 4096 B` | `0` |
| `nexus_r5f0_freertos.elf` | `19,980 B` (`30.5%`) | `46,352 B` (`75.4%`) | `0` | Yes | `376 B / 1792 B` | `0` |
| `nexus_r5f1_freertos.elf` | `19,980 B` (`30.5%`) | `46,352 B` (`75.4%`) | `0` | Yes | `376 B / 1792 B` | `0` |

- FreeRTOS `V10.6.1` ELFs include a `34 KiB` static `heap_4` pool supporting up to **`19` concurrent tasks/R5F** (`1` Idle + `1` Router + `1` Telemetry + `16` suspendable workers), matching the formal Lean 4 ceiling (`maxRtosTasksPerR5 = 19`).
- **4 KiB Bulk-Payload Staging Windows** inside `ns_dir` (`0x5800..0x7FFF`, `10,240 B`): `NEXUS_BULK_TX_OFF = 0x0200` (`512`, `4 KiB`) and `NEXUS_BULK_RX_OFF = 0x1200` (`4,608`, `4 KiB`) — formally proven disjoint, 4-byte aligned, and strictly fitting `ns_dir` with zero ABI break.
- **Formal Verification (`formal/nexus_lean/`, Lean 4 `v4.16.0`):** **`88` proven theorems, `0` `sorry`, `0` custom axioms** (`TopologyFsm`: 20, `RoutingBitmask`: 20, `EpochBarrier`: 14 incl. distributed 3-node 2PC & dead-peer failover, `QueuePrimitives`: 10, `ScalingBounds`: 24), differentially checked by `tests/unity_test_lean_equivalence.cpp`.

## Vivado `2026.2` PL Implementation on `xck26-sfvc784-2LV-c` (`[EDA]`)
- **Clock (`clk_pl_0`):** `200.000 MHz` (`5.000 ns` period)
- **Timing Summary** ([nexus_timing_summary.rpt](assets/reports/nexus_timing_summary.rpt)):
  - `WNS = +0.138 ns`, `TNS = 0.000 ns` (`0 / 22,642` failing endpoints)
  - `WPWS = +1.000 ns`, `TPWS = 0.000 ns` (`0 / 7,664` failing endpoints)
  - `0` issues across all 12 `check_timing` checks
- **Resource Utilization** ([nexus_utilization.rpt](assets/reports/nexus_utilization.rpt)):

| Resource | Used | Available | Utilization |
|---|---:|---:|---:|
| **CLB LUTs** (`10,965` Logic, `320` Dist. RAM = `40 × RAM64M8`, `139` SRL) | `11,424` | `117,120` | **`9.75%`** |
| **CLB Registers (FF)** (`0` Latches) | `7,155` | `234,240` | **`3.05%`** |
| **Block RAM Tile (`RAMB36E2`)** | `16` | `144` | **`11.11%`** |
| **CARRY8** | `422` | `14,640` | **`2.88%`** |
| **URAM** | `0` | `64` | `0.00%` |

- **Bitstream Package:** `hardware/package/nexus-rt-arch.bit.bin` (`3,263,492 B`, raw byte-swapped via `bootgen -process_bitstream bin`, `COMPRESS=TRUE`), loaded via `xmutil loadapp nexus-rt-arch` (`slot_handle 0`, `fpga0/state = operating`) `[MEAS]`.

## AXI-Lite FPGA Hardware Profiler Register Map (`200.000 MHz`, `5 ns/tick`)
- `0x000..0x034`: Global ID (`0x4E585052` `"NXPR"`), 3 independent atomic 64-bit timebase shadows (`FPD`, `R5F_0`, `R5F_1`), `GLOBAL_CLEAR`, W1S/W1C inter-R5 doorbell source masks, `TOPO_HW_STATE`.
- `0x040..0x15F`: 6 doorbell/periodic timer IRQ channels (`pl_ps_irq0[5:0]`) with rise→ACK latency latch.
  - **Measured KV260 IRQ rise→ACK latencies (`[MEAS]`):** `CH2` (`R5F_0` 1 kHz Tick) `340 ns` (`miss = 0`), `CH3` (`R5F_0` DB) `355 ns` (`miss = 0`), `CH4` (`R5F_1` 1 kHz Tick) `340 ns` (`miss = 0`), `CH5` (`R5F_1` DB) `335 ns` (`miss = 0`).
- `0x180..0x27F`: 4 pipelined RTT + IPDV + RFC-3550 EWMA Q4 jitter + deadline miss engines (`NEXUS_PROBE_RTT_E2E_TOPO` configured at `bin_shift = 9` → `2.56 µs/bin`, `0..163.84 µs`).
- `0x280..0x37F`: 8 queue fill-level, HWM, drop & cycle-accurate occupancy-integral trackers (concurrent Link-2 torn wrap guard `d <= 32`).
- `0x380..0x3F7`: 3 CPU duty-cycle & context-switch duration profilers (`R5F_0`, `R5F_1`, `A53_RT`).
- `0x400..0x7FF`: 4 × 64-bin distributed LUTRAM (`RAM64M8`) hardware histograms.

Verified in RTL simulation via Vivado `xsim 2026.2`: **`33 / 33` assertions PASS (`0 FAIL`)** `[EDA]`.

![Vivado xck26 Footprint and Thermals](assets/fig06_vivado_xck26_footprint_and_thermals.png)
