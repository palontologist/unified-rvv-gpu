#!/usr/bin/env python3
"""Echo-style zero-copy demo (unified memory): avoid redundant host/device copies.

Model:
- discrete-style: host buffer + device buffer + copy in + copy out
- unified/echo-style: one shared buffer, no redundant copy

This is a software illustration of the "Echo" insight (arXiv:2609.05635):
on UMA, redundant copies waste bandwidth/time/energy.
"""
from __future__ import annotations
import time, argparse, statistics

def run(n_bytes: int, iters: int, compute_ops: int) -> dict:
    # "host" and "device" buffers (separate) vs one shared buffer
    host = bytearray(n_bytes)
    device = bytearray(n_bytes)
    shared = bytearray(n_bytes)
    for i in range(n_bytes):
        host[i] = i % 256
        shared[i] = i % 256

    def compute(buf: bytearray) -> None:
        # tiny compute to make it copy-dominated
        x = 0
        step = max(1, n_bytes // max(1, compute_ops))
        for j in range(0, n_bytes, step):
            x ^= buf[j]
        buf[0] = x & 0xFF

    def copy_dominated():
        # copy in
        device[:] = host
        compute(device)
        # copy out
        host[:] = device

    def zero_copy():
        compute(shared)

    # warmup
    for _ in range(5):
        copy_dominated(); zero_copy()

    t_copy=[]; t_zero=[]
    for _ in range(iters):
        t0=time.perf_counter(); copy_dominated(); t1=time.perf_counter(); t_copy.append(t1-t0)
        t0=time.perf_counter(); zero_copy(); t1=time.perf_counter(); t_zero.append(t1-t0)

    c=statistics.median(t_copy); z=statistics.median(t_zero)
    return {
        "bytes": n_bytes,
        "iters": iters,
        "compute_ops": compute_ops,
        "copy_ms": c*1000,
        "zero_copy_ms": z*1000,
        "speedup_x": c/z if z else float('inf'),
        "saved_pct": (1 - z/c)*100 if c else 0.0,
    }

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--mb", type=float, default=64)
    ap.add_argument("--iters", type=int, default=50)
    ap.add_argument("--compute-ops", type=int, default=1024, help="lower = more copy-dominated")
    args=ap.parse_args()
    r=run(int(args.mb*1024*1024), args.iters, args.compute_ops)
    print("Echo-style zero-copy benchmark (unified memory illustration)")
    for k,v in r.items():
        print(f"{k}: {v:.4f}" if isinstance(v,float) else f"{k}: {v}")
    print()
    print("Interpretation: copy-dominated workloads benefit most when host/device buffers are merged.")

if __name__=='__main__':
    main()
