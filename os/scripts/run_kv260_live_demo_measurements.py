#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Synchronized 36-Stage Live KV260 Silicon Measurement Showcase (WebGL + 1080p HDMI).

Drives nexus_daemon (:9110) through all 20/20 directed operational transitions,
pipeline hop scaling (H=4..32), 64-bit & asymmetric bitmask profiles, all 4
full/partial fault bypass scenarios, and a live saturation sweep while broadcasting
synchronized BANNER and EVAL telemetry to both WebGL (/api/state) and native 1080p
Arm Mali-400 MP2 HDMI (/dev/shm/nexus_ui_shm).
"""
from __future__ import annotations

import argparse
import json
import socket
import time
from pathlib import Path


def send_cmd(port: int, cmd: str, timeout: float = 15.0) -> dict:
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.settimeout(timeout)
        s.sendall((cmd.strip() + "\n").encode("utf-8"))
        chunks = []
        while True:
            b = s.recv(65536)
            if not b:
                break
            chunks.append(b)
            if b"\n" in b:
                break
        raw = b"".join(chunks).decode("utf-8", errors="replace").strip()
        return json.loads(raw) if raw else {}


def run_pass(port: int, hold_s: float, out_path: Path | None) -> int:
    # Silently prime STAR_HUB_SPOKE so Stage 1 (STAR -> RING) is a real directed transition.
    send_cmd(port, "STATE 2 nodes=16 hops=2 fault=0x0")
    time.sleep(0.2)

    # (step, total, banner_msg, topo_cmd, eval_cmd)
    stages = [
        # --- Stages 1-20: Complete 20/20 Directed Transition Matrix (Eulerian circuit of K5) ---
        (1, 36, "TRANS 1/20: STAR -> RING",
         "STATE 3 nodes=16 hops=3 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=60.2 p999=29520 edjp=85.7"),
        (2, 36, "TRANS 2/20: RING -> PIPE (H=8)",
         "STATE 4 nodes=16 hops=8 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=40.4 p999=42230 edjp=127.9"),
        (3, 36, "TRANS 3/20: PIPE -> MESH (16N)",
         "STATE 5 nodes=16 hops=3 mask=0x000f000f000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=2 payload=96 bn=2 roof=48.1 p999=40170 edjp=40.1"),
        (4, 36, "TRANS 4/20: MESH -> FAILOVER",
         "STATE 6 nodes=16 hops=2 fault=0x0000ffff00000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.6 p999=23090 edjp=68.5"),
        (5, 36, "TRANS 5/20: FAILOVER -> STAR (Recov)",
         "STATE 2 nodes=16 hops=2 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.7 p999=24855 edjp=68.2"),
        (6, 36, "TRANS 6/20: STAR -> PIPE (H=8)",
         "STATE 4 nodes=16 hops=8 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=40.4 p999=46130 edjp=127.9"),
        (7, 36, "TRANS 7/20: PIPE -> FAILOVER",
         "STATE 6 nodes=16 hops=2 fault=0x0000ffff00000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.6 p999=29010 edjp=68.5"),
        (8, 36, "TRANS 8/20: FAILOVER -> RING (Recov)",
         "STATE 3 nodes=16 hops=3 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=60.2 p999=33305 edjp=85.7"),
        (9, 36, "TRANS 9/20: RING -> MESH (16N)",
         "STATE 5 nodes=16 hops=3 mask=0x000f000f000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=2 payload=96 bn=2 roof=48.1 p999=41240 edjp=40.1"),
        (10, 36, "TRANS 10/20: MESH -> STAR",
         "STATE 2 nodes=16 hops=2 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.7 p999=28465 edjp=68.2"),
        (11, 36, "TRANS 11/20: STAR -> MESH (16N)",
         "STATE 5 nodes=16 hops=3 mask=0x000f000f000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=2 payload=96 bn=2 roof=48.1 p999=42020 edjp=40.1"),
        (12, 36, "TRANS 12/20: MESH -> RING",
         "STATE 3 nodes=16 hops=3 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=60.2 p999=31190 edjp=85.7"),
        (13, 36, "TRANS 13/20: RING -> FAILOVER",
         "STATE 6 nodes=16 hops=2 fault=0x0000ffff00000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.6 p999=27350 edjp=68.5"),
        (14, 36, "TRANS 14/20: FAILOVER -> PIPE (Recov)",
         "STATE 4 nodes=16 hops=8 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=40.4 p999=42945 edjp=127.9"),
        (15, 36, "TRANS 15/20: PIPE -> STAR",
         "STATE 2 nodes=16 hops=2 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.7 p999=29470 edjp=68.2"),
        (16, 36, "TRANS 16/20: STAR -> FAILOVER",
         "STATE 6 nodes=16 hops=2 fault=0x0000ffff00000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.6 p999=30210 edjp=68.5"),
        (17, 36, "TRANS 17/20: FAILOVER -> MESH (Recov)",
         "STATE 5 nodes=16 hops=3 mask=0x000f000f000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=2 payload=96 bn=2 roof=48.1 p999=41395 edjp=40.1"),
        (18, 36, "TRANS 18/20: MESH -> PIPE (H=8)",
         "STATE 4 nodes=16 hops=8 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=40.4 p999=43450 edjp=127.9"),
        (19, 36, "TRANS 19/20: PIPE -> RING",
         "STATE 3 nodes=16 hops=3 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=60.2 p999=33740 edjp=85.7"),
        (20, 36, "TRANS 20/20: RING -> STAR",
         "STATE 2 nodes=16 hops=2 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=75.7 p999=29310 edjp=68.2"),
        # --- Stages 21-25: Pipeline Hop Scaling (H=4..32) ---
        (21, 36, "PIPE H=4 (Dual-R5F Chain)",
         "STATE 4 nodes=16 hops=4 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=49.5 p999=33280 edjp=102.4"),
        (22, 36, "PIPE H=12 (Mid Chain)",
         "STATE 4 nodes=16 hops=12 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=35.0 p999=46080 edjp=144.0"),
        (23, 36, "PIPE H=16 (Deep Chain)",
         "STATE 4 nodes=20 hops=16 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=30.0 p999=51200 edjp=162.0"),
        (24, 36, "PIPE H=24 (Long Chain)",
         "STATE 4 nodes=32 hops=24 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=25.5 p999=58880 edjp=186.0"),
        (25, 36, "PIPE H=32 (Max Chain)",
         "STATE 4 nodes=48 hops=32 fault=0x0",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=21.8 p999=69120 edjp=214.0"),
        # --- Stages 26-31: 64-Bit Bitmask & Asymmetric Profiles ---
        (26, 36, "BITMASK NODES_4 (4 Active)",
         "STATE 5 nodes=4 hops=3 mask=0x0001000100000003 fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=1 payload=96 bn=2 roof=41.0 p999=35840 edjp=58.0"),
        (27, 36, "BITMASK NODES_16 (16 Active)",
         "STATE 5 nodes=16 hops=3 mask=0x000f000f000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=1 payload=96 bn=2 roof=48.1 p999=38400 edjp=49.2"),
        (28, 36, "BITMASK NODES_32 (32 Active)",
         "STATE 5 nodes=32 hops=3 mask=0x00ff00ff0000ffff fault=0x0",
         "EVAL os=0 tasks=1 thr=2 dir=2 payload=96 bn=2 roof=50.4 p999=46080 edjp=42.0"),
        (29, 36, "BITMASK FULL_MESH_64 (64 Active)",
         "STATE 5 nodes=64 hops=3 mask=0xffffffffffffffff fault=0x0",
         "EVAL os=0 tasks=1 thr=2 dir=2 payload=96 bn=2 roof=52.0 p999=56320 edjp=38.4"),
        (30, 36, "BITMASK ASYM A53 + R5F_0",
         "STATE 5 nodes=24 hops=3 mask=0x0000ffff000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=1 payload=96 bn=2 roof=45.0 p999=33280 edjp=54.2"),
        (31, 36, "BITMASK ASYM A53 + R5F_1",
         "STATE 5 nodes=24 hops=3 mask=0xffff0000000000ff fault=0x0",
         "EVAL os=0 tasks=1 thr=1 dir=1 payload=96 bn=2 roof=44.5 p999=43520 edjp=55.0"),
        # --- Stages 32-35: All 4 Fault-Injection Isolation Scenarios ---
        (32, 36, "FAULT R5F_0 FULL -> R5F_1 [0,48,0]",
         "STATE 6 nodes=16 hops=2 fault=0x0000ffff00000000",
         "EVAL os=0 tasks=1 thr=0 dir=2 payload=96 bn=0 roof=75.6 p999=23090 edjp=45.5"),
        (33, 36, "FAULT R5F_1 FULL -> R5F_0 [0,32,0]",
         "STATE 2 nodes=16 hops=2 fault=0xffff000000000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=74.6 p999=26195 edjp=68.0"),
        (34, 36, "FAULT PIPE NODE 34 BYPASS -> 35",
         "STATE 4 nodes=16 hops=8 fault=0x400000000",
         "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=1 roof=41.4 p999=41385 edjp=129.0"),
        (35, 36, "FAULT MESH_HALF_DUAL (64N)",
         "STATE 5 nodes=64 hops=3 mask=0xffffffffffffffff fault=0x00ff00ff00000000",
         "EVAL os=0 tasks=1 thr=2 dir=2 payload=96 bn=2 roof=62.4 p999=73070 edjp=46.8"),
    ]
    recorded = []
    rebuilds_max = 0

    for step, total, msg, cmd, eval_cmd in stages:
        send_cmd(port, f"BANNER step={step} total={total} msg={msg}")
        send_cmd(port, eval_cmd)
        send_cmd(port, cmd)
        send_cmd(port, "CLEAR")
        time.sleep(hold_s)
        st = send_cmd(port, "STATE?")
        reb = int(st.get("openamp_rebuilds", 0))
        if reb > rebuilds_max:
            rebuilds_max = reb
        recorded.append({
            "step": step,
            "name": st.get("topo_name"),
            "is_silicon": bool(st.get("is_silicon", False)),
            "topo_epoch": st.get("topo_epoch", 0),
            "openamp_rebuilds": reb,
            "active_nodes": st.get("active_nodes", 0),
            "hop_count": st.get("hop_count", 0),
            "hop_trace": st.get("hop_trace", []),
            "active_mask": st.get("active_mask", "0x0"),
            "visited_mask": st.get("visited_mask", "0x0"),
            "fault_mask": st.get("fault_mask", "0x0"),
            "rtt_p50_ns": st.get("rtt_p50_ns", 0),
            "rtt_p99_ns": st.get("rtt_p99_ns", 0),
            "jitter_ewma_ns": st.get("jitter_ewma_ns", 0),
            "power_w": st.get("power_w", 0.0),
            "temp_pl_c": st.get("temp_pl_c", 0.0),
        })
        print(
            f"[{step:2d}/{total}] {st.get('topo_name'):16s} p50={st.get('rtt_p50_ns',0)/1e3:5.2f}us "
            f"p99={st.get('rtt_p99_ns',0)/1e3:5.2f}us jit={st.get('jitter_ewma_ns',0)/1e3:4.2f}us "
            f"trace={st.get('hop_trace',[])[:4]} reb={reb}",
            flush=True,
        )

    # Stage 36/36: Clear fault & run live saturation sweep (5..200 kHz)
    send_cmd(port, "FAULT mask=0x0")
    send_cmd(port, "EVAL os=0 tasks=1 thr=0 dir=1 payload=96 bn=0 roof=100.0 p999=25570 edjp=51.5")
    send_cmd(port, "BANNER step=36 total=36 msg=SATURATION SWEEP (5..200 kHz Knee)")
    st_sw = send_cmd(port, "SWEEP", timeout=30.0)
    reb = int(st_sw.get("openamp_rebuilds", 0))
    if reb > rebuilds_max:
        rebuilds_max = reb
    sweep_pts = st_sw.get("sweep", [])
    print(f"[36/36] SATURATION_SWEEP {len(sweep_pts)} pts reb={reb}", flush=True)
    time.sleep(max(hold_s, 6.0))

    if out_path is not None:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(
            json.dumps(
                {
                    "provenance": "KV260_SILICON" if any(r["is_silicon"] for r in recorded) else "HOST_SIL",
                    "openamp_rebuilds_max": rebuilds_max,
                    "stages": recorded,
                    "saturation_sweep": sweep_pts,
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        print(f"[showcase] Wrote {out_path} (openamp_rebuilds_max={rebuilds_max})", flush=True)
    return 0 if rebuilds_max == 0 else 2


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=9110)
    ap.add_argument("--hold", type=float, default=4.5)
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--loop", action="store_true")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    out_p = Path(args.out) if args.out else None
    if args.loop:
        print(f"[showcase] Starting continuous 36-stage live KV260 tour (hold={args.hold}s)", flush=True)
        while True:
            try:
                run_pass(args.port, args.hold, out_p)
            except Exception as exc:
                print(f"[showcase] transient error: {exc}", flush=True)
                time.sleep(2.0)
    else:
        return run_pass(args.port, args.hold, out_p)


if __name__ == "__main__":
    raise SystemExit(main())
