#!/usr/bin/env python3
"""Analytical batch=1 LLM decode roofline (unified RVV edge target).

Same model as tiny-gpu/sw/llm_decode_roofline.py.
"""
from dataclasses import dataclass


@dataclass
class Model:
    name: str
    params_b: float
    weight_bytes: float
    layers: int
    kv_heads: int
    head_dim: int
    kv_bytes: float


MODELS = {
    "7b-int4": Model("Llama-class 7B INT4 (FP16 KV)", 7.0, 0.5, 32, 8, 128, 2.0),
    "7b-int4-kv8": Model("Llama-class 7B INT4 (INT8 KV)", 7.0, 0.5, 32, 8, 128, 1.0),
    "1.5b-int4": Model("Qwen-class 1.5B INT4 (FP16 KV)", 1.5, 0.5, 28, 2, 128, 2.0),
}

PLATFORMS = [
    ("Jetson Orin Nano 8GB", 68, 15),
    ("Jetson Orin NX 16GB", 102, 25),
    ("Proposed RVV SoC A (LPDDR5)", 68, 10),
    ("Proposed RVV SoC B (LPDDR5X target)", 102, 12),
    ("Proposed RVV SoC C (2ch LPDDR5X)", 136, 18),
]


def decode_tokens_per_s(model: Model, bw_gbs: float, ctx: int, overhead: float = 0.03):
    weight_bytes = model.params_b * 1e9 * model.weight_bytes
    kv_read = model.layers * 2 * model.kv_heads * model.head_dim * ctx * model.kv_bytes
    kv_write = model.layers * 2 * model.kv_heads * model.head_dim * 1 * model.kv_bytes
    total = weight_bytes + kv_read + kv_write
    tps = (bw_gbs * 1e9 * (1.0 - overhead)) / total
    return tps, weight_bytes / 1e9, (kv_read + kv_write) / 1e9, total / 1e9


for mkey in ["7b-int4", "7b-int4-kv8", "1.5b-int4"]:
    m = MODELS[mkey]
    print(f"\n=== {m.name} ===")
    for ctx in [512, 2048, 8192]:
        print(f"  ctx={ctx}")
        for name, bw, pw in PLATFORMS:
            tps, wg, kg, tg = decode_tokens_per_s(m, bw, ctx)
            print(f"    {name:35s} {tps:7.2f} tok/s  {tps/pw:5.2f} tok/s/W  total={tg:.3f} GB/tok")
