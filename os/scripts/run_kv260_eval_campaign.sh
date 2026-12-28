#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Full Empirical Silicon Evaluation Campaign on Kria KV260
set -euo pipefail

ROOT_DIR="${1:-/home/ubuntu/nexus_rt_kv260}"
OUT_DIR="${ROOT_DIR}/data/measured/kv260_silicon/eval"
BUILD_DIR="${ROOT_DIR}/build_kv260"
mkdir -p "${OUT_DIR}"

echo "=== [1/5] Stop live UI/demo processes for clean RT isolation ==="
sudo pkill -f run_kv260_live_demo_measurements.py || true
sudo pkill -f nexus_hdmi_viz || true
sudo pkill -f nexus_web_server.py || true
sudo pkill -f nexus_daemon || true
sleep 1

echo "=== [2/5] Rebuild AArch64 build_kv260 (6/6 CTest) & HDMI viz ==="
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j4
ctest --test-dir "${BUILD_DIR}" --output-on-failure | tee "${OUT_DIR}/ctest_kv260_eval.txt"
make -C "${ROOT_DIR}/ui/hdmi_mali" -j4 || true

echo "=== [3/5] Isolate cpu2-3 for RT measurements ==="
bash "${ROOT_DIR}/os/scripts/setup_core_isolation.sh" rt

echo "=== [4/5] Bare-Metal Dual-R5F Evaluation Campaign (8 datasets) ==="
sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sleep 0.5

sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp threading  --runs 30   --os BareMetal --out "${OUT_DIR}/eval_threading_bm.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp directions --runs 30   --os BareMetal --out "${OUT_DIR}/eval_directions_bm.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp roofline               --os BareMetal --out "${OUT_DIR}/eval_roofline_bm.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp evt --samples 100000   --os BareMetal --out "${OUT_DIR}/eval_evt_bm_poll.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp evt --irq --samples 100000 --os BareMetal --out "${OUT_DIR}/eval_evt_bm_irq.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp reconfig   --runs 30   --os BareMetal --out "${OUT_DIR}/eval_reconfig_bm.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp observer   --runs 30   --os BareMetal --out "${OUT_DIR}/eval_observer_bm.json"
sudo timeout 120 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp thermal   --thermal-s 60 --os BareMetal --out "${OUT_DIR}/eval_thermal_bm.json"

echo "=== [5/5] FreeRTOS V10.6.1 Dual-R5F Evaluation Campaign (4 datasets) ==="
sudo NEXUS_R5F0_ELF=nexus_r5f0_freertos.elf NEXUS_R5F1_ELF=nexus_r5f1_freertos.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sleep 0.5

sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp directions --runs 30   --os FreeRTOS_V10.6.1 --out "${OUT_DIR}/eval_directions_rtos.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp evt --samples 100000   --os FreeRTOS_V10.6.1 --out "${OUT_DIR}/eval_evt_rtos_poll.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp evt --irq --samples 100000 --os FreeRTOS_V10.6.1 --out "${OUT_DIR}/eval_evt_rtos_irq.json"
sudo timeout 90 "${BUILD_DIR}/nexus_eval_bench" --hw --pin 2 --exp rtos_tasks --runs 10   --os FreeRTOS_V10.6.1 --out "${OUT_DIR}/eval_rtos_tasks.json"

echo "=== DONE: All 12 KV260 Silicon Evaluation datasets saved to ${OUT_DIR} ==="
ls -lh "${OUT_DIR}"
