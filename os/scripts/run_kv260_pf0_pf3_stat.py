#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""N=20 Statistical PF0 (Headless Isolated) vs. PF3 (Full Live Dual-UI) Campaign on KV260.

Connects to nexus_daemon (:9110) running on Kria KV260 silicon, cycles:
  - RING_3CORE (state=3)
  - STAR_HUB_SPOKE (state=2)
  - FAILOVER_BYPASS (state=6, knocking out R5F_0)
  - CLEAR FAULT back to RING_3CORE
for N=20 trials, recording RTT p50/p99/max, EWMA jitter, CPU load, context switches,
INA260 power (W), AMS PL/PS die temperature (C), hop traces, and openamp_rebuilds.
"""
from __future__ import annotations

import argparse
import json
import os
import socket
import statistics
import time
from pathlib import Path


def read_hwmon() -> dict:
    out = {"power_w": 0.0, "temp_pl_c": 0.0, "temp_ps_c": 0.0}
    base = Path("/sys/class/hwmon")
    if not base.exists():
        return out
    for h in sorted(base.glob("hwmon*")):
        name_p = h / "name"
        if not name_p.exists():
            continue
        nm = name_p.read_text(encoding="utf-8", errors="ignore").strip().lower()
        if "ina260" in nm:
            p = h / "power1_input"
            if p.exists():
                try:
                    out["power_w"] = float(p.read_text().strip()) * 1e-6
                except ValueError:
                    pass
        elif "ams" in nm:
            for key, fname in (("temp_pl_c", "temp3_input"), ("temp_ps_c", "temp1_input")):
                tp = h / fname
                if tp.exists():
                    try:
                        out[key] = float(tp.read_text().strip()) * 1e-3
                    except ValueError:
                        pass
    return out


def daemon_cmd(port: int, cmd: str, timeout: float = 5.0) -> dict:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(timeout)
    try:
        s.connect(("127.0.0.1", port))
        s.sendall((cmd + "\n").encode("utf-8"))
        chunks = []
        while True:
            b = s.recv(65536)
            if not b:
                break
            chunks.append(b)
            if b.endswith(b"\n"):
                break
        return json.loads(b"".join(chunks).decode("utf-8"))
    finally:
        s.close()


def summarize(vals: list[float]) -> dict:
    if not vals:
        return {"n": 0, "mean": 0.0, "std": 0.0, "median": 0.0, "min": 0.0, "max": 0.0}
    return {
        "n": len(vals),
        "mean": round(statistics.mean(vals), 3),
        "std": round(statistics.stdev(vals) if len(vals) > 1 else 0.0, 3),
        "median": round(statistics.median(vals), 3),
        "min": round(min(vals), 3),
        "max": round(max(vals), 3),
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--profile", required=True, choices=("PF0", "PF3"))
    ap.add_argument("--n", type=int, default=20)
    ap.add_argument("--port", type=int, default=9110)
    ap.add_argument("--settle-s", type=float, default=0.35)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if out_path.exists():
        data = json.loads(out_path.read_text(encoding="utf-8"))
    else:
        data = {
            "provenance": "KV260_SILICON",
            "n_trials": args.n,
            "profiles": {},
        }

    # Verify daemon is on real silicon
    probe = daemon_cmd(args.port, "GET")
    if not probe.get("is_silicon", False):
        print(f"[stat] WARNING: daemon reports is_silicon=False!")

    scenarios = [
        ("RING_3CORE", "STATE 3 nodes=16 hops=3"),
        ("STAR_HUB_SPOKE", "STATE 2 nodes=16 hops=2"),
        ("FAILOVER_BYPASS", "STATE 6 nodes=16 hops=3"),
    ]

    prof_trials: dict[str, list[dict]] = {name: [] for name, _ in scenarios}
    rebuilds_max = 0

    for i in range(args.n):
        for name, cmd in scenarios:
            daemon_cmd(args.port, cmd)
            daemon_cmd(args.port, "CLEAR")
            time.sleep(args.settle_s)
            st = daemon_cmd(args.port, "GET")
            hm = read_hwmon()
            rebuilds = int(st.get("openamp_rebuilds", 0))
            if rebuilds > rebuilds_max:
                rebuilds_max = rebuilds
            trial = {
                "trial": i + 1,
                "is_silicon": bool(st.get("is_silicon", False)),
                "topo_epoch": st.get("topo_epoch", 0),
                "openamp_rebuilds": rebuilds,
                "completed": st.get("completed", 0),
                "dropped": st.get("dropped", 0),
                "rtt_min_ns": st.get("rtt_min_ns", 0.0),
                "rtt_avg_ns": st.get("rtt_avg_ns", 0.0),
                "rtt_p50_ns": st.get("rtt_p50_ns", 0.0),
                "rtt_p99_ns": st.get("rtt_p99_ns", 0.0),
                "rtt_max_ns": st.get("rtt_max_ns", 0.0),
                "jitter_ewma_ns": st.get("jitter_ewma_ns", 0.0),
                "jitter_max_ns": st.get("jitter_max_ns", 0.0),
                "cpu_pct": st.get("cpu_pct", [0, 0, 0, 0, 0, 0]),
                "ctx_sw_r5f0": st.get("ctx_sw_r5f0", 0),
                "ctx_sw_r5f1": st.get("ctx_sw_r5f1", 0),
                "ctx_sw_a53": st.get("ctx_sw_a53", 0),
                "q_hwm_pct": st.get("q_hwm_pct", []),
                "hop_trace": st.get("hop_trace", []),
                "visited_mask": st.get("visited_mask", "0x0"),
                "fault_mask": st.get("fault_mask", "0x0"),
                "power_w": round(hm["power_w"] if hm["power_w"] > 0 else float(st.get("power_w", 0.0)), 4),
                "temp_pl_c": round(hm["temp_pl_c"] if hm["temp_pl_c"] > 0 else float(st.get("temp_pl_c", 0.0)), 3),
                "temp_ps_c": round(hm["temp_ps_c"], 3),
                "r5f0_hb": st.get("r5f0_hb", 0),
                "r5f1_hb": st.get("r5f1_hb", 0),
            }
            prof_trials[name].append(trial)
        # Clear fault back to RING_3CORE between iterations
        daemon_cmd(args.port, "FAULT mask=0")
        print(f"[{args.profile}] trial {i+1}/{args.n} done (rebuilds_max={rebuilds_max})", flush=True)

    summary = {}
    for name, trials in prof_trials.items():
        summary[name] = {
            "rtt_p50_ns": summarize([t["rtt_p50_ns"] for t in trials]),
            "rtt_p99_ns": summarize([t["rtt_p99_ns"] for t in trials]),
            "rtt_max_ns": summarize([t["rtt_max_ns"] for t in trials]),
            "jitter_ewma_ns": summarize([t["jitter_ewma_ns"] for t in trials]),
            "jitter_max_ns": summarize([t["jitter_max_ns"] for t in trials]),
            "cpu_a53_rt_pct": summarize([t["cpu_pct"][2] for t in trials if len(t["cpu_pct"]) > 2]),
            "cpu_r5f0_pct": summarize([t["cpu_pct"][4] for t in trials if len(t["cpu_pct"]) > 4]),
            "cpu_r5f1_pct": summarize([t["cpu_pct"][5] for t in trials if len(t["cpu_pct"]) > 5]),
            "power_w": summarize([t["power_w"] for t in trials]),
            "temp_pl_c": summarize([t["temp_pl_c"] for t in trials]),
            "openamp_rebuilds_max": max(t["openamp_rebuilds"] for t in trials),
            "sample_hop_trace": trials[-1]["hop_trace"] if trials else [],
            "sample_visited_mask": trials[-1]["visited_mask"] if trials else "0x0",
            "sample_fault_mask": trials[-1]["fault_mask"] if trials else "0x0",
        }

    data["profiles"][args.profile] = {
        "openamp_rebuilds_max": rebuilds_max,
        "summary": summary,
        "trials": prof_trials,
    }
    out_path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    print(f"[stat] Saved {args.profile} (N={args.n}) to {out_path} (openamp_rebuilds_max={rebuilds_max})")
    return 0 if rebuilds_max == 0 else 2


if __name__ == "__main__":
    raise SystemExit(main())
