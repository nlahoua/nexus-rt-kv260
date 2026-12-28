#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Safe KV260 core isolation for isolated RT benchmarks on cpu2-3 (UI pinned to cpu0-1).
set -euo pipefail
MODE="${1:-rt}"
if [[ "${MODE}" == "rt" ]]; then
    echo -1 | sudo tee /proc/sys/kernel/sched_rt_runtime_us >/dev/null || true
    for c in 0 1 2 3; do
        gov="/sys/devices/system/cpu/cpu${c}/cpufreq/scaling_governor"
        [[ -f "${gov}" ]] && echo performance | sudo tee "${gov}" >/dev/null || true
    done
    for s in /sys/devices/system/cpu/cpu[23]/cpuidle/state*/disable; do
        [[ -f "${s}" ]] && echo 1 | sudo tee "${s}" >/dev/null || true
    done
    for aff in /proc/irq/*/smp_affinity_list; do
        [[ -w "${aff}" ]] && echo "0-1" | sudo tee "${aff}" >/dev/null 2>&1 || true
    done
    echo "[isolation] RT mode enabled (sched_rt_runtime_us=-1, cpu2-3 isolated)"
else
    echo 950000 | sudo tee /proc/sys/kernel/sched_rt_runtime_us >/dev/null || true
    for s in /sys/devices/system/cpu/cpu[23]/cpuidle/state*/disable; do
        [[ -f "${s}" ]] && echo 0 | sudo tee "${s}" >/dev/null || true
    done
    echo "[isolation] SMP default restored"
fi
