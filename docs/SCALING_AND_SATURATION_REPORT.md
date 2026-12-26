# NEXUS-RT — Theoretical Scaling, Calibrated M/D/1 Model & Empirical KV260 Silicon Saturation Report

> **Provenance:** All empirical metrics (`[MEAS]`) below were measured directly on **AMD/Xilinx Kria KV260 silicon (`xck26-sfvc784-2LV-c`, Ubuntu `24.04`, kernel `6.8.0-1036-xilinx`, `200.000 MHz` PL)** with `cpu2-3` isolated (`sched_rt_runtime_us = -1`, `performance` governor, C-states disabled on `cpu2-3`) across **304 sweep points** (`4 quadrants × 76 points`) plus **`N=20` `PF0` vs. `PF3` statistical trials** (`120` captured samples). **`openamp_rebuilds == 0` everywhere.**

## 1. Hardware Resource Ceilings (`xck26`, Formally Proved in Lean 4 `ScalingBounds.lean` `[FORMAL]`)
- **Single `uint64_t` Bitmask Partition:** `64` logical nodes (`32` A53 + `16` R5F_0 + `16` R5F_1).
- **R5F `60 KiB` BTCM Ceiling (Bare-Metal):** **`40` nodes/core** (`80` total across Dual-R5F).
- **R5F `60 KiB` BTCM Ceiling (FreeRTOS V10.6.1):** **`19` dedicated tasks/core** (`38` total across Dual-R5F).
- **Persistent OpenAMP SRAM:** `3 × 32 KiB = 96 KiB`, `192` total VirtIO/RPMsg descriptor slots (`32` TX + `32` RX per link, `256 B` frames).

## 2. Calibrated M/D/1 Theory vs. Real KV260 Silicon Saturation (`[THEO]` vs. `[MEAS]`)

Service times are calibrated directly from the measured `2 kHz` KV260 silicon baselines (`analysis/theoretical_scaling.py --calibrate-from data/measured/kv260_silicon`, zero hand-tuned fudge factors), bounded by the empirical **A53↔FPD AXI-Lite bus saturation ceiling (`65.9 k msg/s`)**.

| Topology | OS Mode | Transport | Theo. Knee [kHz] | Meas. Knee [kHz] | Theo. Cap [kHz] | Meas. Cap [kHz] | Cap Dev [%] |
|---|---|---|---:|---:|---:|---:|---:|
| `STAR_HUB_SPOKE` | `BareMetal` | `OpenAMP_HybridPoll` | `47.4` | `60.0` | `65.9` | **`65.9`** | **`+0.00%`** |
| `RING_3CORE` | `BareMetal` | `OpenAMP_HybridPoll` | `47.4` | `60.0` | `65.9` | **`65.9`** | **`+0.05%`** |
| `PIPELINE_DAISY (H=8)` | `BareMetal` | `OpenAMP_HybridPoll` | `32.4` | `45.0` | `45.0` | **`44.7`** | **`-0.69%`** |
| `MESH_BITMASK`* | `BareMetal` | `OpenAMP_HybridPoll` | `47.4` | `45.0` | `65.9` | **`39.1`** | `-40.62%`* |
| `RING_3CORE` | `BareMetal` | `OpenAMP_IRQ` | `47.4` | `60.0` | `65.9` | **`65.4`** | **`-0.78%`** |
| `RING_3CORE` | `FreeRTOS_V10.6.1` | `OpenAMP_HybridPoll` | `47.4` | `60.0` | `65.9` | **`65.9`** | **`+0.03%`** |
| `RING_3CORE` | `FreeRTOS_V10.6.1` | `OpenAMP_IRQ` | `47.4` | `60.0` | `65.9` | **`65.3`** | **`-0.82%`** |

\* *`MESH_BITMASK` performs true 2× multicast fan-out (splitting each injected packet into simultaneous `R5F_0` and `R5F_1` return paths); `39.1 k` normalized injected packets/s corresponds to **`~78.2 k` raw completion messages/s** hitting the A53 drain ring!*

![Theoretical vs Silicon Saturation](assets/fig01_theo_vs_silicon_saturation.png)

## 3. 4-Quadrant Comparison: Bare-Metal vs. FreeRTOS `V10.6.1` × Hybrid Poll vs. Doorbell IRQ (`[MEAS]`)

| Quadrant | `STAR` 2 kHz avg / p50 / p99 | `STAR` 2 kHz Jitter EWMA | `R5F_0` CPU% (`2k → 80k Hz`) | `RING` 2 kHz avg | `ctx_sw_max` (200 MHz HW) |
|---|---|---|---|---|---|
| **Bare-Metal Hybrid Poll** | `19.1 / 20.5 / 23.0 µs` | `443 ns` | **`97.1% → 98.7%`** | `24.2 µs` | — |
| **Bare-Metal Doorbell IRQ** | `20.1 / 20.5 / 20.5 µs` | **`267 ns`** | **`2.1% → 60.3%`** | `25.4 µs` | — |
| **FreeRTOS V10.6.1 Poll** | `19.6 / 20.5 / 23.0 µs` | `842 ns` | **`100.0% → 100.0%`** | `25.3 µs` | **`345 ns`** (`139k` sw) |
| **FreeRTOS V10.6.1 IRQ** | `21.7 / 23.0 / 23.0 µs` | **`163 ns`** | **`4.0% → 73.1%`** | `29.4 µs` | **`470 ns`** (`16.8k` sw) |

![4-Quadrant BM vs FreeRTOS and IRQ vs Poll](assets/fig02_bm_vs_freertos_and_irq_vs_poll.png)

![Queue Fill, Drop Rate, and EWMA Jitter](assets/fig03_queue_fill_cpu_load_and_jitter.png)

![Hop Scaling and 64-Node Bitmask Scaling](assets/fig04_topology_hop_and_64node_scaling.png)

## 4. `PF0` (Headless Isolated) vs. `PF3` (Live Dual-UI) Statistical Study (`N=20`, Bare-Metal `[MEAS]`)

| Profile | Scenario | RTT `p50` [µs] | RTT `p99` [µs] | EWMA Jitter [ns] | Board Power [W] | PL Temp [°C] | Hop Trace | Rebuilds |
|---|---|---:|---:|---:|---:|---:|---|---:|
| **`PF0`** | `RING_3CORE` | `25.60 ± 0.00` | `28.54 ± 3.14` | `946 ± 400` | `3.165 ± 0.109` | `24.14` | `[0, 32, 48, 0]` | **`0`** |
| **`PF0`** | `STAR_HUB_SPOKE` | `20.48 ± 0.00` | `21.89 ± 1.31` | `965 ± 557` | `3.135 ± 0.028` | `24.13` | `[0, 32, 0]` | **`0`** |
| **`PF0`** | `FAILOVER_BYPASS` | `20.48 ± 0.00` | `22.14 ± 2.91` | `815 ± 377` | `3.120 ± 0.013` | `24.11` | `[0, 48, 0]` | **`0`** |
| **`PF3`** | `RING_3CORE` | `25.60 ± 0.00` | `29.95 ± 4.16` | `1,345 ± 750` | `3.533 ± 0.050` | `24.15` | `[0, 32, 48, 0]` | **`0`** |
| **`PF3`** | `STAR_HUB_SPOKE` | `20.48 ± 0.00` | `24.06 ± 4.27` | `1,263 ± 780` | `3.541 ± 0.043` | `24.19` | `[0, 32, 0]` | **`0`** |
| **`PF3`** | `FAILOVER_BYPASS` | `20.48 ± 0.00` | `22.91 ± 2.11` | `1,086 ± 532` | `3.544 ± 0.040` | `24.15` | `[0, 48, 0]` | **`0`** |

- Running the full coupled Dual-UI (`nexus_web_server.py :8095` + native 1080p Mali-400 MP2 `nexus_hdmi_viz`) pinned to `cpu0-1` adds **`0.00 µs` median `p50` latency** on isolated `cpu2-3`, `+0.8–2.2 µs` tail `p99`, **`+0.37 W` total board power** (`INA260`), and negligible PL die temperature delta (`+0.01–0.06 °C`, `AMS`).

![PF0 vs PF3 Isolation and Failover](assets/fig05_pf0_vs_pf3_isolation_and_failover.png)

![Vivado xck26 Footprint and Thermals](assets/fig06_vivado_xck26_footprint_and_thermals.png)

## 5. Extended KV260 Silicon Evaluation (23 Datasets, Re-Validated `[MEAS]`)

Full statistical evaluation (`Mann-Whitney U`, `Cliff's δ`, 95% bootstrap CIs, distribution-free binomial order-statistic 99% UCBs, non-circular bottleneck-stage model, and 10 × `300 DPI` vector figures) is generated by [evaluate_study.py](../analysis/evaluate_study.py) and compiled in the [IEEEtran Technical Paper](../paper/nexus_rt_kv260.pdf).

| Evaluation Dimension | Key Verified KV260 Silicon Result (`[MEAS]`) |
|---|---|
| **`80 B` vs. `256 B` RX Ablation** | `80 B` (`64 B` pkt): **`72.1 k/s` (`p50 = 12.91 µs`)** vs. `256 B`: **`50.9 k/s` (`18.49 µs`)** (`+41.8%`, `-5.58 µs`/pkt) |
| **Memory Regions (`4 KiB` raw)** | `BRAM_FPD`: `151.7 / 27.1 MB/s` (`5.6×`); `OCM_NS`: `180.6 / 39.0 MB/s` (`4.6×`); `DDR_CACHED`: `1,678.5 / 1,674.1 MB/s` |
| **Non-Circular Out-of-Sample Model** | Calibrated strictly from `2 kHz` `STAR` + unpipelined RX primitive; OOS **`MAPE = 15.95%`** (max `22.43%`; `PIPE(8)`: `82.6k` vs `90.5k`, `-8.7%`) |
| **2PC Reconfig vs. OpenAMP Baseline** | `2PC` spin-poll: **`66.9–73.0 µs` `p50`**, `0–10.0 µs` skew, **`0` A53/R5F/stale drops, `0` OOO, `0` rebuilds** vs. VirtIO rebuild **`685.8 µs`** (`90/30`) & `remoteproc` **`10.07 ms`** |
| **Real Dead-`R5F_0` Failover & Rejoin** | `abort_prevented_split_brain = true`, `15.12 ms` detect, **`58.6 µs`** switchover, **`0` lost, `100/100` ok**, `rejoin_switch_ok = true`, `20/20` ok (`10.16 ms`) |
| **FreeRTOS IRQ Pipeline Fix** | `has_pending_work()` cuts `PIPELINE(8)` @ `2/5/10 kHz`: `732/327/211 µs` → **`30.1/29.9/29.9 µs`**; `H=2..32`: `20.5 → 61.4 µs` (unclipped!) |
| **19-Task FreeRTOS IRQ** | `obs=(19,19)`, `worker_exec=59`, **`worker_seen_mask=0xffff`**, flat `p50=17.05 µs`, `p99=17.80–19.80 µs` |
| **Closed-Loop PID (`1/2/5 kHz`)** | `9,000` ticks, **`0` misses**, period jitter `p50=50–90 ns`, `p99=240–255 ns`, MAE `0.0089 / 0.0151 / 0.0274` |
| **Blocking `/dev/uio*` IRQ vs. Poll** | `UIO IRQ`: `13.6 k/s`, `p50=91.41 µs`, `1,002` ctx_sw, `0` timeouts vs. `BUSY_POLL`: `71.9 k/s`, `13.15 µs`, `2` ctx_sw |
| **CRC-32C Integrity (bit-by-bit)** | `CRC OFF`: `72.1 k/s` (`12.87 µs`) vs. `ON`: `36.6 k/s` (`26.69 µs`, `+13.82 µs`); **`100/100` bitflips detected** |
| **Babbling-Idiot Fair-Share (`cap=4`)** | `R5F_1` `12.86 µs` → `35.13 µs` (`p99=41.13 µs`, `max=47.88 µs`) while draining `11,988` `R5F_0` flood packets |
| **Stressed 60 s Soak & Energy** | `12×5 s` (`PREEMPT_DYNAMIC`): **`0` drops, `0` stale**, `11` std-kernel misses (`p50=18.58 µs`). Energy: **`0.85 µJ/msg` net** (`39.12 µJ/msg` gross) |
| **Distribution-Free Tails (`4×10^5` PL)** | `BM Poll`: `p50=12.91`, `p99=15.81`, `p99.9=19.23` (**`UCB99=19.30 µs`**), **`max=24.98 µs`**, `0` misses |

> **Raw Datasets:** [data/measured/kv260_silicon/eval/](../data/measured/kv260_silicon/eval/) · **Summary Stats:** [eval_study_stats.json](../data/processed/eval_study_stats.json) · **Paper:** [paper/nexus_rt_kv260.pdf](../paper/nexus_rt_kv260.pdf)
