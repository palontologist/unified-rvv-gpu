# Edge LLM Decode Spec (Unified RVV, Market-Focused)

## Goal
Use the unified RVV CPU+GPU direction to target a **cost-optimized edge LLM decode SoC**: win on **tok/s/W**, **$/tok/s**, and batch=1 latency by optimizing **memory/data movement**.

## Target (v1)
- Model: 1.5B–7B INT4 weight-only, FP16/FP32 accum
- Context: 2k / 8k (paged KV), KV FP16 baseline + INT8 option
- Batch: 1 decode (GEMV-dominated)
- SoC B target: RISC-V control + RVV/tensor tile, 64-bit LPDDR5X (~102 GB/s), 10–15W, 8–16GB DRAM

## Roofline
`tok/s ~= usable_BW / (weight_bytes + KV_read + KV_write)`

| Model | Ctx | 68 GB/s (10W) | 102 GB/s (12W target) | 136 GB/s (18W) |
|---|---:|---:|---:|---:|
| 7B INT4 FP16 KV | 2048 | 17.5 | **26.3** | 35.0 |
| 7B INT4 FP16 KV | 8192 | 14.4 | **21.6** | 28.8 |
| 7B INT4 INT8 KV | 8192 | 16.3 | **24.5** | 32.7 |
| 1.5B INT4 FP16 KV | 2048 | 81.6 | **122.3** | 163.1 |

Run: `python3 examples/llm_decode_roofline.py`.

## Architecture mapping (unified RVV)
- RVV scalar/control core runs ahead: tile scheduling, DMA descriptors, paged KV management.
- Vector/tensor engine: INT4 fused dequant+GEMV, FP32 accum, attention microkernels.
- Explicit memory hierarchy: regs/accum -> scratchpad SRAM (double-buffer) -> shared L2 -> LPDDR5X.
- DMA engine: async burst/strided/gather for weight tiles and KV pages.
- Perf counters: bytes/token, BW util, stall %, cycles/token, tok/s/W.

## Roadmap
- [x] Step 1: spec + roofline (`docs/edge-llm-decode-spec.md`, `examples/llm_decode_roofline.py`)
- [ ] Step 2: DMA + double-buffered scratchpad (BW-util microbench)
- [ ] Step 3: INT4 GEMV tile (fused dequant) + matvec benchmark
- [ ] Step 4: Paged KV + batch=1 decode attention, KV INT8
- [ ] Step 5: End-to-end decode-step sim (tok/s, ms/token, tok/s/W, roofline gap)
- [ ] Step 6: Scale lanes/channels only after near-roofline BW utilization

## Market note
Same bandwidth => similar raw tok/s as edge GPU; win is **lower power/cost/BOM + better batch=1 latency**. Not a datacenter HBM competitor.
