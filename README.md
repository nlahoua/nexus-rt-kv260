<div align="center">

# NEXUS-RT — Formally Verified 2PC Dynamic OpenAMP Topology, 200 MHz AXI-Lite Profiler & Coupled 3D Digital Twin on AMD Kria KV260

**Silicon-verified, formally proved (Lean 4 `v4.16.0`, `88` theorems, `0 sorry`) heterogeneous real-time routing architecture across `4× Cortex-A53` (Ubuntu `24.04`), `2× Cortex-R5F` Split-Mode (Bare-Metal & FreeRTOS `V10.6.1` in zero-wait TCM), and a `200.000 MHz` PL AXI-Lite hardware profiler with persistent OpenAMP links.**

[![Hardware](https://img.shields.io/badge/Hardware-Kria%20KV260%20%E2%86%92%20K26C-00A8E8?style=flat-square&logo=amd)](hardware/package/)
[![PL Timing](https://img.shields.io/badge/PL%20200%20MHz-WNS%20%2B0.138%20ns-22D3EE?style=flat-square)](docs/assets/reports/nexus_timing_summary.rpt)
[![Lean 4](https://img.shields.io/badge/Lean%204%20v4.16.0-88%20Theorems%20%C2%B7%200%20sorry-10B981?style=flat-square)](formal/nexus_lean/)
[![Silicon](https://img.shields.io/badge/Silicon%20Datasets-23%20%C2%B7%200%20Rebuilds-A78BFA?style=flat-square)](data/measured/kv260_silicon/eval/)
[![Live UI](https://img.shields.io/badge/Live%20UI-Mali--400%201080p%20%2B%20Three.js-F59E0B?style=flat-square)](ui/hdmi_mali/)
[![Paper](https://img.shields.io/badge/Paper-IEEEtran%204--Page%20PDF-EF4444?style=flat-square)](paper/nexus_rt_kv260.pdf)
[![CI](https://img.shields.io/github/actions/workflow/status/nlahoua/nexus-rt-kv260/ci.yml?branch=main&style=flat-square&label=CI)](.github/workflows/ci.yml)
[![License](https://img.shields.io/badge/License-PolyForm%20Noncommercial%201.0.0-64748B?style=flat-square)](LICENSE)

</div>

> **Philosophy — *Expose complexity instead of hiding it.***  
> Every real KV260 failure mode uncovered during evaluation is fixed at the root and documented with raw silicon evidence: a dead-R5F split-brain gap closed via 3-node **2PC** + degraded-quorum autonomous failover (`58.6 µs` switchover, `0` lost), a FreeRTOS IRQ wake-stall bug (`has_pending_work()` cutting `PIPELINE(8)` from `732 µs → 30.1 µs`), `256 B → 80/112 B` exact-payload RX MMIO lifting pipelined `STAR` saturation from `65.9k → 110.6k msg/s`, a non-circular bottleneck model (`OOS MAPE = 15.95%`), and distribution-free 99% upper confidence bounds instead of cherry-picked fits.

## Live 3D Digital Twin & Silicon Evaluation Gallery

| Coupled Three.js WebGL Cockpit (`:8095`) | `1080p` Mali-400 MP2 HDMI Coupled View | `1080p` HDMI Evaluation View | `1080p` HDMI Fault / Failover View |
| :---: | :---: | :---: | :---: |
| ![NEXUS-RT WebGL 3D Cockpit](docs/assets/coupled_3d_cockpit_verified.png) | ![NEXUS-RT HDMI 3D Coupled 1080p](docs/assets/kv260_hdmi_3d_coupled_1080p.png) | ![NEXUS-RT HDMI Eval 1080p](docs/assets/kv260_hdmi_eval_1080p.png) | ![NEXUS-RT HDMI Failover 1080p](docs/assets/kv260_hdmi_failover_1080p.png) |

| Theoretical vs. Silicon Saturation Ceiling | Topology Transition Matrix (`2PC` vs. OpenAMP Rebuild) |
| :---: | :---: |
| ![Theoretical vs Silicon Saturation](docs/assets/fig01_theo_vs_silicon_saturation.png) | ![Topology Transition Matrix](paper/figures/fig10_topo_transition_matrix.png) |

---

## 5 Core Deliverables (Verified on KV260 Silicon)

1. **Formally Verified Dynamic Topology State Machine** (`shared/include/nexus_abi.h`, `a53/src/layer3/topology_fsm.cpp`, `firmware/r5_router/nexus_r5_router.cpp`):
   - 8-state FSM (`BOOT_INIT`, `IDLE_STANDBY`, `STAR_HUB_SPOKE`, `RING_3CORE`, `PIPELINE_DAISY`, `MESH_BITMASK`, `FAILOVER_BYPASS`, `SATURATION_SWEEP`).
   - Double-buffered routing tables & 64-bit destination bitmasks switched via a distributed 3-node **2PC** protocol (`PREPARE`/`COMMIT`/`ABORT`) with autonomous heartbeat watchdog (`check_peer_liveness()`) and degraded-quorum failover — **`openamp_rebuilds == 0`** across all **304 sweep points** and **23 evaluation datasets** `[MEAS]`.
2. **200 MHz AXI-Lite FPGA Hardware Profiler** (`hardware/rtl/nexus_axilite_profiler.v`, `nexus_hist_lutram64.v`):
   - 64-bit `5.000 ns` timebase (`magic = 0x4E585052` `"NXPR"`, `200000000 Hz` verified at `0xA0010000` `[MEAS]`) with 3 independent atomic hi-word shadows (`FPD`, `R5F_0`, `R5F_1`).
   - 4 pipelined RTT + IPDV/EWMA-Q4 jitter + unclipped 64-bin `RAM64M8` LUTRAM histograms (`bin_shift=10`), 8 queue fill/HWM/drop/occupancy trackers, 3 CPU duty & context-switch timers, and 6 doorbell/timer IRQ lines (`335–355 ns` measured rise→ACK latency `[MEAS]`).
3. **Persistent OpenAMP Interface** (`shared/include/nexus_openamp.h`, `a53/src/layer1/openamp_bus.cpp`):
   - VirtIO 1.0 split vrings + 16-byte `rpmsg_hdr` + Name-Service (`addr 53`) across 3 isolated `32 KiB` links (`BRAM_CH0` @ `0xA004_0000`, `BRAM_CH1` @ `0xA005_0000`, Non-Secure `OCM Link 2` @ `0xFFFE_0000`), exact-payload RX MMIO (`80 B` / `112 B`), real `openamp_rebuilds` accounting, and Linux `/dev/uio*` blocking IRQ (`SPI 89`/`90`).
4. **System Scaling & Non-Circular Saturation Model** (`analysis/theoretical_scaling.py`, `analysis/evaluate_study.py`, `a53/apps/nexus_scale_bench.cpp`):
   - Independent low-rate (`2 kHz`) bottleneck-stage queueing model evaluated out-of-sample on `RING_3CORE` and `PIPELINE_DAISY (H=8)`: **`OOS MAPE = 15.95%`** (max `22.43%`), with **no** measured high-rate caps fed into calibration.
   - Pipelined empirical saturation ceiling on KV260 reaches **`110.5–110.6 k msg/s` (Poll)** / **`109.1 k msg/s` (IRQ)** on `STAR_HUB_SPOKE` (`0/304` `max > 1 ms`, `0` stale drops) `[MEAS]`.
5. **Coupled Physical-Logical 3D Visualization** (`web/`, `ui/hdmi_mali/`):
   - Interactive Three.js WebGL cockpit (`:8095`) **and** native `1920×1080` Arm Mali-400 MP2 DRM/KMS/GBM/GLES2 renderer verified directly on the KV260 GPU (`GL_RENDERER: Mali-400 MP`, OpenGL ES 2.0 `[MEAS]`).

---

## Executive Verification Matrix

Measured on real **AMD/Xilinx Kria KV260** (`xck26-sfvc784-2LV-c`, Ubuntu `24.04`, kernel `6.8.0-1036-xilinx`, Vivado `2026.2` @ `200.000 MHz`).

| Gate | Tool / Target | Result | Provenance |
|---|---|---|:---:|
| **Gate 1 — Host C++20 & Unity v2.6.1** | `cmake` / `ninja` / `ctest` (GCC 15.2) | **6 / 6 PASS** (`0.07 s`, incl. `17/17` topology, 2PC, watchdog, CRC, fair-share) | `[TEST]` |
| **Gate 1B — KV260 Native AArch64** | `cmake` / `ctest` (GCC 13.3, Ubuntu 24.04) | **6 / 6 PASS** (`0.11 s`) | `[TEST]` |
| **Gate 2 — Dual-R5F TCM & Stack Budget** | `arm-xilinx-eabi-g++` (`BM` & `FreeRTOS V10.6.1`) | **4 / 4 ELFs PASS** (`0` malloc, `max_fn = 376 B`, `dynamic = 0`, up to `19` tasks) | `[TEST]` |
| **Gate 3 — Formal Verification** | Lean 4 `v4.16.0` (`formal/nexus_lean/`) | **88 theorems, `0` `sorry`, `0` custom axioms** (incl. 3-node 2PC & dead-peer failover) | `[FORMAL]` |
| **Gate 4A — RTL Assertions** | Vivado `xsim 2026.2` | **33 / 33 PASS (`0 FAIL`)** | `[EDA]` |
| **Gate 4B — PL Synth, Impl & Bitstream** | Vivado `2026.2` @ `200.000 MHz` (`xck26`) | **`WNS = +0.138 ns`, `TNS = 0.000 ns`, `WPWS = +1.000 ns`**, `11,424` LUTs (`9.75%`), `7,155` FFs (`3.05%`), `16` `RAMB36E2` (`11.11%`) | `[EDA]` |
| **Gate 5 — Coupled 3D Web Cockpit** | Agentic Browser (`http://127.0.0.1:8095`) | **PASS (`0` console errors, `0` failed requests, `0` OpenAMP rebuilds)** | `[TEST]` |
| **Gate 6 — KV260 Silicon 4-Quadrant Sweep** | `bm/freertos × poll/irq`, `76 pts` each | **304 / 304 pts clean (`0/304` `max > 1 ms`, `0/216` non-mcast mismatch, `openamp_rebuilds = 0`)** | `[MEAS]` |
| **Gate 7 — `PF0` vs. `PF3` (`N=20`) + HDMI** | Isolated `cpu2-3` vs. Live WebGL + Mali-400 | **`0.00 µs` median `p50` delta (at `2.56 µs` bin width; `+0.15–0.32 µs` mean RTT delta), `+0.37 W` UI power** | `[MEAS]` |
| **Gate 8 — Extended Silicon Re-Validation** | `nexus_eval_bench` (**23 datasets**, real crash, PID, UIO, CRC, soak) | **ALL PASS (`0` rebuilds, `0` stale drops), `IEEEtran` 4-page PDF (`0` errors)** | `[MEAS]` |
| **Gate 9 — 12-Stage Live Showcase** | WebGL `?v=7` + Native `1080p` Mali-400 HDMI | **`TEST 1/12..12/12` live on KV260, `88 Thm / 33-33`, `R5F_0`/`R5F_1` fault viz** | `[MEAS]` |

## Key KV260 Silicon Findings (Clean Re-Validated `[MEAS]`)

- **Exact-Payload RX & Pipelined Saturation:** Reading exact `80 B` (`64 B` pkt) vs. `256 B` lifts single-thread ping-pong from `50.9k → 72.1k msg/s` (`-5.58 µs` RTT) and pipelined `STAR_HUB_SPOKE` saturation from `65.9k → 110.5–110.6k msg/s` (Poll) / `109.1k msg/s` (IRQ) with `0/304` `max > 1 ms`, `0/216` non-mcast mismatches, and `0` stale drops.
- **2PC Switching vs. Real OpenAMP Baseline:** `66.9–73.0 µs` `p50` (`0.0–10.0 µs` inter-R5F skew, **`0` drops across A53/R5Fs, `0` OOO, `0` rebuilds**) vs. **`685.8 µs`** VirtIO teardown/rebuild (`10×` slower) and **`10.07 ms`** `remoteproc` stop/start (`146×` slower).
- **Real Dead-`R5F_0` Failover & Rejoin (`remoteproc`):** `abort_prevented_split_brain = true`, `15.12 ms` detect, **`58.6 µs`** degraded-quorum switchover, **`0` lost packets**, **`100/100`** post-failover ok, `rejoin_switch_ok = true`, **`20/20`** post-recover ok (`10.16 ms` recovery, `openamp_rebuilds = 0`).
- **FreeRTOS IRQ Pipeline & 19-Task Scheduling:** `has_pending_work()` cuts `PIPELINE(8)` @ `2/5/10 kHz` from `732/327/211 µs` → **`30.1/29.9/29.9 µs`**, `H=2..32` unclipped (`20.5 → 61.4 µs`). Under 19 tasks, IRQ workers genuinely execute (`obs = (19, 19)`, `worker_exec = 59`, `worker_seen_mask = 0xffff`, flat `p50 = 17.05 µs`).
- **Industrial Suites:** Closed-loop PID `1/2/5 kHz` (`9,000` ticks, **`0` misses**, `p99` jitter `240–255 ns`); Linux `/dev/uio*` blocking IRQ (`13.6k/s`, `91.4 µs`, `1,002` ctx_sw); in-datapath `CRC-32C` (`36.6k/s`, **`100/100` bitflips detected**); babbling-idiot fair-share (`cap=4`, `R5F_1` bounded `p99 = 41.1 µs`); `60 s` stressed soak (`0` drops, `11` std-kernel misses); net incremental energy **`0.85 µJ/msg`** (`39.12 µJ/msg` gross).
- **Non-Circular Model & Distribution-Free Tails:** `OOS MAPE = 15.95%` (max `22.43%`); `BM Poll` `10^5` samples: `p50 = 12.91 µs`, `p99 = 15.81 µs`, `p99.9 = 19.23 µs` (99% UCB **`19.30 µs`**), **`max = 24.98 µs`**, `0` deadline misses.

---

## Quick Start

```bash
# 1. Host build & CTest (6/6 suites incl. Unity v2.6.1, 2PC, watchdog, CRC-32C, fair-share)
cmake -S . -B build_host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build_host -j
ctest --test-dir build_host --output-on-failure

# 2. Formal verification (Lean 4 v4.16.0 — 88 theorems, 0 sorry, 0 custom axioms)
cd formal/nexus_lean && lake build && cd ../..

# 3. Regenerate non-circular scaling model & statistical evaluation plots
python3 analysis/theoretical_scaling.py --calibrate-from data/measured/kv260_silicon
python3 analysis/evaluate_study.py

# 4. Deploy prebuilt bitstream + 4 R5F ELFs onto AMD Kria KV260
bash hardware/package/install_on_kv260.sh

# 5. Re-run KV260 silicon validation sweeps & launch Live 3D UI (WebGL :8095 + 1080p Mali-400 HDMI)
bash os/scripts/run_kv260_full_revalidation.sh
bash os/scripts/start_nexus_live_ui.sh
```

## Repository Structure

```text
nexus-rt-kv260/
├── a53/              # Cortex-A53 Layer 1/2/3 C++20 runtime, 2PC FSM, daemon & bench apps
├── analysis/         # theoretical_scaling.py (non-circular), evaluate_nexus.py & evaluate_study.py
├── data/
│   ├── measured/     # Real KV260 silicon JSON/CSV (4 sweeps + 23 eval datasets)
│   └── processed/    # eval_study_stats.json & theoretical_scaling_model.json
├── docs/
│   ├── assets/       # 3D WebGL & 1080p Mali-400 HDMI captures, plots & Vivado 2026.2 reports
│   ├── ARCHITECTURE_AND_PROFILER.md
│   └── SCALING_AND_SATURATION_REPORT.md
├── firmware/         # Dual Cortex-R5F (BM & FreeRTOS V10.6.1) router & TCM linker scripts
├── formal/           # Lean 4 v4.16.0 proofs (5 modules, 88 theorems, 0 sorry)
├── hardware/         # Vivado 2026.2 RTL/XDC/TCL, xsim TB, prebuilt bit/xsa/4×R5F ELFs & DT overlays
├── os/scripts/       # Core isolation, KV260 sweeps, 60 s stress soak & live UI launcher
├── paper/            # IEEEtran 4-page technical paper (LaTeX + PDF) & 10 vector figures
├── shared/           # Shared C/C++ ABI, register map, OpenAMP structs & CRC-32C
├── tests/            # Unity v2.6.1 adapter & 6 CTest suites (incl. 17/17 topology tests)
├── third_party/      # Unmodified upstream ThrowTheSwitch Unity v2.6.1 (MIT)
├── tools/            # Link checker and helper utilities
├── ui/hdmi_mali/     # Native 1080p Arm Mali-400 MP2 DRM/KMS/GBM/GLES2 3D renderer
└── web/              # Live Three.js WebGL 3D Digital Twin server & cockpit (:8095)
```

## Documentation, Publication Artifacts, Citation & License

- **IEEEtran Technical Paper:** [paper/nexus_rt_kv260.pdf](paper/nexus_rt_kv260.pdf) · [LaTeX Source](paper/nexus_rt_kv260.tex) · [10 Figures](paper/figures/)
- **Analysis & Data:** [analysis/evaluate_study.py](analysis/evaluate_study.py) · [analysis/theoretical_scaling.py](analysis/theoretical_scaling.py) · [Stats JSON](data/processed/eval_study_stats.json) · [23 Silicon Datasets](data/measured/kv260_silicon/eval/)
- **Technical Docs:** [Architecture & AXI-Lite Profiler](docs/ARCHITECTURE_AND_PROFILER.md) · [Scaling & Saturation Report](docs/SCALING_AND_SATURATION_REPORT.md)
- **Citation & Licensing:** [CITATION.cff](CITATION.cff) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) · [NOTICE](NOTICE) · [LICENSE](LICENSE) (**PolyForm Noncommercial 1.0.0**)

Reading, academic study, and personal noncommercial research are permitted, plus a 30-day internal non-production technical evaluation for prospective employers and clients (see [`NOTICE`](NOTICE)). Any commercial use, production deployment, or commercial product/service integration requires a separate commercial license — inquiries via [@nlahoua](https://github.com/nlahoua).
