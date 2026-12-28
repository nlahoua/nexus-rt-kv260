#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Unified KV260 Silicon Full Re-Validation Campaign
# Rebuilds AArch64 binaries, deploys updated R5F ELFs, re-runs all fixed 4-quadrant sweeps,
# all fixed evaluation datasets, plus real dead-R5F failover, OpenAMP teardown baseline,
# babbling-idiot isolation, closed-loop PID control, blocking UIO IRQ, CRC-32C integrity,
# 112B-vs-256B/Poisson ablation, and a 60s stressed soak run.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="${ROOT_DIR}/data/measured/kv260_silicon"
EVAL_DIR="${OUT_DIR}/eval"
mkdir -p "${EVAL_DIR}"

echo "[1/6] Stop live UI / daemons so cpu2-3 are fully isolated..."
sudo pkill -f run_kv260_live_demo_measurements.py || true
sudo pkill -f nexus_hdmi_viz || true
sudo pkill -f nexus_web_server.py || true
sudo pkill -f nexus_daemon || true
sleep 0.5

echo "[2/6] Rebuild KV260 AArch64 binaries & run CTest..."
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build_kv260" -DCMAKE_BUILD_TYPE=Release
cmake --build "${ROOT_DIR}/build_kv260" -j4
ctest --test-dir "${ROOT_DIR}/build_kv260" --output-on-failure

echo "[3/6] Deploy Bare-Metal R5F ELFs & re-run BM sweeps + evaluations..."
sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
  bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sleep 0.5

# Dynamically resolve remoteproc node for r5f_0 (do NOT assume remoteproc1!)
R5F0_RP=""
for r in /sys/class/remoteproc/remoteproc*; do
  [[ -d "${r}" ]] || continue
  if grep -qi "r5f_0\|r5f@ff9a0100\|ff9a0100" "${r}/name" 2>/dev/null; then
    R5F0_RP="${r}"
    break
  fi
done
if [[ -z "${R5F0_RP}" ]]; then
  for r in /sys/class/remoteproc/remoteproc*; do
    [[ -d "${r}" ]] && echo "  found remoteproc: ${r} name=$(cat "${r}/name" 2>/dev/null || true)"
  done
  echo "[warn] Could not match r5f_0 explicitly; defaulting to CMD_HALT_CRASH for real_failover"
else
  echo "[info] Resolved R5F_0 remoteproc: ${R5F0_RP} ($(cat "${R5F0_RP}/name" 2>/dev/null || true))"
fi

# Backup previous silicon dataset before overwriting (repo is not a git repository!)
if [[ -d "${OUT_DIR}" ]]; then
  BK_DIR="${ROOT_DIR}/data/measured/kv260_silicon_backup_$(date +%Y%m%d_%H%M%S)"
  cp -a "${OUT_DIR}" "${BK_DIR}"
  echo "[info] Backed up previous silicon data -> ${BK_DIR}"
fi

# Apply FULL RT core isolation (sched_rt_runtime_us=-1, cpuidle off on cpu2-3, IRQ affinity 0-1)
bash "${ROOT_DIR}/os/scripts/setup_core_isolation.sh" rt

sudo "${ROOT_DIR}/build_kv260/nexus_scale_bench" --hw --pin 2 --out "${OUT_DIR}/bm_hybrid_poll.json"
sudo "${ROOT_DIR}/build_kv260/nexus_scale_bench" --hw --irq --pin 2 --out "${OUT_DIR}/bm_irq.json"
sudo "${ROOT_DIR}/build_kv260/nexus_scale_bench" --hw --poisson --pin 2 --out "${EVAL_DIR}/eval_poisson_bm_poll.json"

sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp directions --os BareMetal --runs 30 --out "${EVAL_DIR}/eval_directions_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp evt --os BareMetal --samples 100000 --out "${EVAL_DIR}/eval_evt_bm_poll.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --irq --pin 2 --exp evt --os BareMetal --samples 100000 --out "${EVAL_DIR}/eval_evt_bm_irq.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp reconfig --runs 30 --out "${EVAL_DIR}/eval_reconfig_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp topo_matrix --os BareMetal --runs 6 --out "${EVAL_DIR}/eval_topo_matrix_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp babbling_idiot --out "${EVAL_DIR}/eval_babbling_idiot_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp control_loop --out "${EVAL_DIR}/eval_control_loop_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp blocking_irq --out "${EVAL_DIR}/eval_blocking_irq_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp crc_integrity --out "${EVAL_DIR}/eval_crc_integrity_bm.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp ablation --out "${EVAL_DIR}/eval_ablation_bm.json"

# Destructive failover test, then CLEAN reinstall before openamp_baseline (last in BM phase!)
if [[ -n "${R5F0_RP}" ]]; then
  sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp real_failover \
    --crash-cmd "echo stop > ${R5F0_RP}/state" \
    --recover-cmd "echo start > ${R5F0_RP}/state" \
    --out "${EVAL_DIR}/eval_real_failover_bm.json"
  sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
  sleep 0.5
  sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp openamp_baseline --runs 30 --rproc-cycle --out "${EVAL_DIR}/eval_openamp_baseline.json"
else
  sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp real_failover --out "${EVAL_DIR}/eval_real_failover_bm.json"
  sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
    bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
  sleep 0.5
  sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp openamp_baseline --runs 30 --out "${EVAL_DIR}/eval_openamp_baseline.json"
fi

echo "[4/6] Deploy FreeRTOS V10.6.1 R5F ELFs & re-run RTOS sweeps + evaluations..."
sudo NEXUS_R5F0_ELF=nexus_r5f0_freertos.elf NEXUS_R5F1_ELF=nexus_r5f1_freertos.elf \
  bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sleep 0.5

sudo "${ROOT_DIR}/build_kv260/nexus_scale_bench" --hw --freertos --pin 2 --out "${OUT_DIR}/freertos_hybrid_poll.json"
sudo "${ROOT_DIR}/build_kv260/nexus_scale_bench" --hw --freertos --irq --pin 2 --out "${OUT_DIR}/freertos_irq.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp directions --os FreeRTOS_V10.6.1 --runs 30 --out "${EVAL_DIR}/eval_directions_rtos.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp evt --os FreeRTOS_V10.6.1 --samples 100000 --out "${EVAL_DIR}/eval_evt_rtos_poll.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --irq --pin 2 --exp evt --os FreeRTOS_V10.6.1 --samples 100000 --out "${EVAL_DIR}/eval_evt_rtos_irq.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp topo_matrix --os FreeRTOS_V10.6.1 --runs 6 --out "${EVAL_DIR}/eval_topo_matrix_rtos.json"
sudo "${ROOT_DIR}/build_kv260/nexus_eval_bench" --hw --pin 2 --exp rtos_tasks --runs 10 --out "${EVAL_DIR}/eval_rtos_tasks.json"

echo "[5/6] Restore Bare-Metal ELFs and run 60s stressed soak baseline..."
sudo NEXUS_R5F0_ELF=nexus_r5f0_bm.elf NEXUS_R5F1_ELF=nexus_r5f1_bm.elf \
  bash "${ROOT_DIR}/hardware/package/install_on_kv260.sh" "${ROOT_DIR}/hardware/package"
sleep 0.5
bash "${ROOT_DIR}/os/scripts/run_kv260_soak_stress.sh" --duration-s 60 --out "${EVAL_DIR}/eval_soak_stress_60s.json"

echo "[6/6] FULL RE-VALIDATION COMPLETE!"
