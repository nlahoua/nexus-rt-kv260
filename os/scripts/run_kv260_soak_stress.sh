#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Long-Duration KV260 Soak Test Under Background System Stress
# Supports unattended 24h runs (--duration-s 86400) and detects PREEMPT_RT vs standard kernel.
set -euo pipefail

DURATION_S=60
OUT_JSON="data/measured/kv260_silicon/eval/eval_soak_stress.json"
ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --duration-s) DURATION_S="$2"; shift 2 ;;
    --out)        OUT_JSON="$2"; shift 2 ;;
    *) shift ;;
  esac
done

mkdir -p "$(dirname "${OUT_JSON}")"
echo "[soak] kernel: $(uname -a)"
echo "[soak] preempt_rt: $(uname -v | grep -qi 'PREEMPT_RT' && echo 'YES' || echo 'NO (standard kernel)')"
echo "[soak] duration_s=${DURATION_S} out=${OUT_JSON}"

STRESS_PIDS=()
cleanup() {
  for pid in "${STRESS_PIDS[@]:-}"; do
    kill "${pid}" 2>/dev/null || true
  done
}
trap cleanup EXIT

if command -v stress-ng >/dev/null 2>&1; then
  # Pin background memory/io/net stressors strictly to housekeeping cpu0-1 so cpu2-3 remain isolated RT
  taskset -c 0,1 stress-ng --vm 1 --vm-bytes 256M --hdd 1 --hdd-bytes 64M --timeout "${DURATION_S}s" --quiet &
  STRESS_PIDS+=($!)
  echo "[soak] Started stress-ng on cpu0-1 (pid=${STRESS_PIDS[-1]})"
else
  echo "[soak] stress-ng not installed; running light dd+memcpy background load on cpu0-1"
  taskset -c 0,1 bash -c "while true; do dd if=/dev/zero of=/tmp/nexus_soak_io bs=1M count=32 conv=fdatasync >/dev/null 2>&1 || true; sleep 1; done" &
  STRESS_PIDS+=($!)
fi

sudo taskset -c 2 "${ROOT_DIR}/build_kv260/nexus_eval_bench" \
  --hw --pin 2 --exp soak --soak-s "${DURATION_S}" --out "${OUT_JSON}"

echo "[soak] COMPLETE: ${OUT_JSON}"
