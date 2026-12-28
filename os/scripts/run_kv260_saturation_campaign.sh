#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Full Empirical Saturation & Scaling Campaign on Kria KV260 Silicon
set -euo pipefail

ROOT_DIR="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}"
OUT_DIR="${ROOT_DIR}/data/measured/kv260_silicon"
BUILD_DIR="${ROOT_DIR}/build_kv260"
mkdir -p "${OUT_DIR}"

echo "=== [1/4] Native A53 Build & CTest ==="
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j4
ctest --test-dir "${BUILD_DIR}" --output-on-failure | tee "${OUT_DIR}/ctest_kv260.txt"

echo "=== [2/4] Isolate cpu2-3 for RT sweeps ==="
bash "${ROOT_DIR}/os/scripts/setup_core_isolation.sh" rt

echo "=== [3/4] Bare-Metal Dual-R5F Saturation Sweep (Poll + IRQ) ==="
sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sudo "${BUILD_DIR}/nexus_scale_bench" --hw --pin 2 --out "${OUT_DIR}/bm_hybrid_poll.json"
sudo "${BUILD_DIR}/nexus_scale_bench" --hw --pin 2 --irq --out "${OUT_DIR}/bm_irq.json"

echo "=== [4/4] FreeRTOS V10.6.1 Dual-R5F Saturation Sweep ==="
sudo NEXUS_R5F0_ELF=nexus_r5f0_freertos.elf NEXUS_R5F1_ELF=nexus_r5f1_freertos.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sudo "${BUILD_DIR}/nexus_scale_bench" --hw --pin 2 --freertos --out "${OUT_DIR}/freertos_hybrid_poll.json"
sudo "${BUILD_DIR}/nexus_scale_bench" --hw --pin 2 --freertos --irq --out "${OUT_DIR}/freertos_irq.json"

echo "DONE: KV260 empirical saturation datasets saved under ${OUT_DIR}"
