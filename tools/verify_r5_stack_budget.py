#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Static worst-case stack budget verifier for NEXUS-RT Cortex-R5F ELFs (-fstack-usage)."""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "firmware" / "build"
OUT = ROOT / "data" / "processed" / "r5_static_stack_report.json"

LIMITS = {
    "nexus_r5f0_bm": 4096,
    "nexus_r5f1_bm": 4096,
    "nexus_r5f0_freertos": 1792,  # 448 words for Router task
    "nexus_r5f1_freertos": 1792,
}


def parse_su(path: Path) -> list[dict]:
    entries = []
    for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        parts = line.split("\t")
        if len(parts) >= 3:
            fn = parts[0].split(":")[-1]
            size = int(parts[1])
            kind = parts[2].strip()
            entries.append({"file": path.name, "func": fn, "bytes": size, "kind": kind})
    return entries


def main() -> int:
    report = {}
    all_ok = True
    for name, limit in LIMITS.items():
        obj_dir = BUILD / f"obj_{name}"
        if not obj_dir.exists():
            print(f"[stack-check] MISSING {obj_dir}")
            return 1
        all_entries = []
        for su in sorted(obj_dir.glob("*.su")):
            all_entries.extend(parse_su(su))
        dyn = [e for e in all_entries if "dynamic" in e["kind"]]
        worst = sorted(all_entries, key=lambda x: x["bytes"], reverse=True)[:5]
        max_fn = worst[0]["bytes"] if worst else 0
        ok = (len(dyn) == 0) and (max_fn < limit)
        all_ok = all_ok and ok
        report[name] = {
            "pass": ok,
            "limit_bytes": limit,
            "max_single_func_bytes": max_fn,
            "dynamic_frames": len(dyn),
            "top5": worst,
        }
        print(f"[stack-check] {name:22s} max_fn={max_fn:4d} B / {limit} B  dynamic={len(dyn)}  -> {'PASS' if ok else 'FAIL'}")

    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(report, indent=2), encoding="utf-8")
    return 0 if all_ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
