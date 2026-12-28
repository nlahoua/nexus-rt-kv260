#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Runs Vivado 2026.2 xvlog/xelab/xsim self-checking assertions for nexus_axilite_profiler."""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RTL = ROOT / "hardware" / "rtl"
SIM = ROOT / "hardware" / "sim"
WORK = Path("F:/vivado_tmp_nexus_20261226/xsim") if Path("F:/").exists() else (ROOT / "hardware" / "build" / "xsim")
OUT = ROOT / "data" / "processed" / "rtl_assertion_report.json"

VIVADO_BIN = Path("F:/Xilinx/2026.2/Vivado/bin")


def run_step(cmd: list[str], cwd: Path) -> str:
    env = os.environ.copy()
    clean_parts = [
        p for p in env.get("PATH", "").split(os.pathsep)
        if p and "\n" not in p and "\r" not in p and "Microsoft Windows" not in p
    ]
    env["PATH"] = os.pathsep.join(clean_parts)
    res = subprocess.run(cmd, cwd=str(cwd), env=env, capture_output=True, text=True)
    out = res.stdout + "\n" + res.stderr
    if res.returncode != 0:
        print(out)
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}")
    return out


def main() -> int:
    WORK.mkdir(parents=True, exist_ok=True)
    xvlog = str(VIVADO_BIN / "xvlog.bat")
    xelab = str(VIVADO_BIN / "xelab.bat")
    xsim = str(VIVADO_BIN / "xsim.bat")

    run_step([
        xvlog, "--sv",
        str(RTL / "nexus_hist_lutram64.v"),
        str(RTL / "nexus_axilite_profiler.v"),
        str(SIM / "tb_nexus_profiler_assertions.sv"),
    ], WORK)
    run_step([xelab, "tb_nexus_profiler_assertions", "-s", "nexus_prof_sim"], WORK)
    out = run_step([xsim, "nexus_prof_sim", "-runall"], WORK)

    m = re.search(r"RTL_ASSERTIONS:\s*PASS=(\d+)\s+FAIL=(\d+)\s+TOTAL=(\d+)", out)
    if not m:
        print(out)
        print("[rtl-sim] Missing summary marker!")
        return 1
    p, f, t = int(m.group(1)), int(m.group(2)), int(m.group(3))
    print(f"[rtl-sim] PASS={p} FAIL={f} TOTAL={t}")
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps({
        "tool": "Vivado xsim 2026.2",
        "testbench": "tb_nexus_profiler_assertions.sv",
        "pass": p, "fail": f, "total": t,
    }, indent=2), encoding="utf-8")
    return 0 if (f == 0 and p >= 24) else 2


if __name__ == "__main__":
    raise SystemExit(main())
