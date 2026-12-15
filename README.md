# unified-rvv-gpu

**Fused CPU-GPU computing on RISC-V** — an independent research and prototyping project exploring a unified, vector-capable architecture and software stack.

This repository collects my design notes, paper draft, and early runtime/codegen scaffolding for a unified RISC-V CPU+GPU direction (RVV/custom-extension inspired), with a focus on a single programming model, capability-driven runtime, and bandwidth-aware execution on constrained hardware targets.

## Contents

- **`paper/`** — Draft paper and submission materials: *"Fused CPU-GPU Computing on RISC-V: A Unified RVV Architecture for Edge and Embedded Platforms"* (PARMA-DITAM 2027 draft), including source and PDF.
- **`docs/unified-cpu-gpu-rvv.md`** — Unified CPU-GPU RVV architecture/design notes.
- **`tinygpu/`** — A minimal, backend-pluggable runtime and codegen scaffold (Python) intended to target an RTL simulator, FPGA, and future unified silicon.
  - `device.py` — portable `Device` interface (`caps`, alloc/free, copy, compile, launch, sync) and `DeviceCaps`
  - `buffer.py`, `kernel.py` — core types
  - `backends/sim.py` — simulator backend stub (to integrate with RTL/cocotb or a functional ISA simulator)
  - `codegen.py` — lowering stubs (RV32IM / custom / vector-style instruction emission)
- **`examples/tinygpu/`** — Example flows using the runtime scaffold (e.g. `vector_add.py`).

## Status

Work in progress, verified in cycle-accurate simulation (Chipyard/Verilator, Renode, block Verilator, cocotb):
- `decode_kv` (DMA + INT4 GEMM + paged KV + attention) verified end-to-end in three environments — see `docs/decode-kv-verification-results.md`.
- Shared-memory framebuffer verified at block and SoC level; cache **non-coherence measured** (exit 1012) — see `docs/coherence-experiment.md`, `docs/memory-model.md`.
- Submission-path baseline measured (~97 cycles/job round trip; SoC DMA 2.02 cycles/16 B beat at driver depth 16 after the multi-outstanding wrapper fix) — see `docs/submission-perf-baseline.md`.
- The Python `tinygpu` runtime remains a thin scaffold; RTL verification runs through the `sim/` harnesses.
- Scoped board/architecture vision (proven vs. spec, blockers, non-goals): `docs/board-vision-and-scope.md`.
- Architecture and software co-design are evolving (memory coalescing, caching, tiling, and bandwidth-aware scheduling are key priorities for FPGA targets such as Artix-7 + DDR3L).

## Quick start (scaffold)

```bash
PYTHONPATH=. python3 examples/tinygpu/vector_add.py
```

This runs the current scaffold flow (device capabilities, buffer allocation, kernel placeholder) and prints TODOs for simulator/FPGA integration.

## Edge LLM Decode (decode-first, market-focused)

Added a batch=1 decode direction (memory/data-movement first): 1.5B–7B INT4, 2k/8k ctx, KV INT8 option, SKU A/B/C (68/102/136 GB/s LPDDR5/5X).

- Spec/plan: `docs/edge-llm-decode-spec.md`, `docs/decode-build-plan.md`
- Models/sims: `python3 examples/llm_decode_roofline.py`, `python3 examples/dma_scratchpad_microbench.py`, `python3 examples/gemm_tile_microbench.py`, `python3 examples/decode_step_sim.py`
- RTL reference path: `examples/rtl/` (full tiny-gpu reference IP: GPU core with rasterizer/texture/framebuffer/L1/ROB/vector ALU, DMA + double-buffered scratchpad + INT4 GEMV `decode_top`, paged KV address generator, attention decode, `tb_decode_top.sv` / `tb_decode_kv_top.sv`)

Measured reference: 64KB linear DMA BW util 87.95% (lat=20,out=32, >85% pass); INT4 GEMV keeps up with SKU B (204 MACs/cycle needed @1GHz, 256 lanes); paged-KV INT8 max_err 0.0009; end-to-end 7B INT4 @2k SKU B 23.80 tok/s, 42.02 ms/tok, 1.98 tok/s/W, roofline gap 9.3%; iverilog decode_top RTL sim PASS.

Scope note: the 87.95% figure is **block-level** (`sim/verilator`, modeled 40-stage response pipeline). Measured at SoC level through Chipyard, the submission path costs only ~60-76 cycles per job and the DMA delivers 2.02 cycles per 16-byte beat (7.92 B/cycle) at driver depth 16 after the multi-outstanding wrapper fix (6.02 at depth 1) - still port-width-bound (8 B TL beats) with idealized SimDRAM latency, so no LPDDR bandwidth number is yet substantiated. See `docs/submission-perf-baseline.md`.

## Related work

This project is developed independently and builds on lessons from prior open-source GPU experimentation. A companion Linux kernel/driver exploration for tiny-gpu bring-up lives in a separate repository.

## Author

George Karani (FrontForum Focus) — georgekarani44@gmail.com
