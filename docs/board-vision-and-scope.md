# Board vision and scope

Status: scoping note (v0.1). Companion to `docs/capability-matrix.md`
(status legend: **Spec** / **RTL** / **Verified** / **Macro**),
`docs/mobile-soc-roadmap.md`, `docs/display-and-vector-path.md`,
`docs/memory-model.md`, `docs/edge-llm-decode-spec.md`, and
`docs/memory-coordination-engine.md`.

## Motivation (scoped)

Unified-memory products (Apple Silicon, AMD Strix Halo, NVIDIA Jetson
Thor with CUDA 13 hardware-coherent Unified Virtual Memory) have largely
eliminated explicit CPU<->GPU copies, and this project does not claim
otherwise. What remains ununified in a laptop is *execution*: separate
CPU/GPU ISAs, compilers, driver stacks and launch boundaries, plus
coherence/synchronization overheads that replaced the copies, and
hybrid-laptop frame copies between integrated and discrete GPUs.

This project targets that remaining gap with a single RV64+RVV
instruction-and-memory model, prototyped first as an open FPGA board
where a RISC-V CPU and accelerators share one DRAM address space through
a documented MMIO contract — and measured, in cycle-accurate simulation,
for exactly the costs that decide whether unification is real:
submission latency, DMA throughput, and cache coherence.

Target scope is laptop-class general-purpose systems (RV64, virtual
memory, Linux, integrated display, battery envelope) and the low-power
systems sharing the same core. The FPGA work is a prototype vehicle for
validating the ISA/scheduler/memory design at small scale, not a
laptop-competitive product claim.

## Tier 0 — Proven in simulation today

Tested on Chipyard+Verilator (Rocket RV64GC SoC), Renode
(`riscv_virt` RV32 + StarFive JH7100 RV64), block-level Verilator, and
cocotb/iverilog (`docs/decode-kv-verification-results.md`):

| Capability | Evidence | Label |
|---|---|---|
| decode_kv accelerator (DMA -> INT4 GEMM -> paged KV -> attention) | PASS in Chipyard, block harness, and Renode; `GEMM acc=32 (expect 32)`, stress `reqs=100 rsps=100` | Verified |
| Shared-memory framebuffer | 661 px in cocotb, CRC32 `0x0b613437`, 0 drops/errors; 682 px in the SoC (`docs/memory-model.md`) | Verified |
| Submission path | 107-cycle empty round trip, ~57-78 cycles/job flat, 98.4% data-plane share at 16 KiB (`docs/submission-perf-baseline.md`) | Verified |
| DMA block efficiency | 87.95% utilization with double-buffering — block-level with a modeled response pipeline, **not** SoC-measured | Verified (block) |
| SoC-level DMA throughput | 2.02 cycles per 16 B beat (7.92 B/cycle) at driver depth 16; 6.02 at depth 1. Floor: 2 cycles/beat from 8 B TL beats | Verified |
| Coherence | **Verified fresh on both placements** (strict all-probe Variant A = 1011): DRAM via L2 probing, uncached window via PMA bypass; MMIO readback window also verified (16930). Earlier 1012 was a rasterizer-redraw artifact (`docs/coherence-experiment.md` correction) | Verified (sim, SoC) |
| IRQ delivery | Pin -> PLIC (src 2) -> M-mode trap -> claim/complete -> W1C pin-drop, exit 258 (`graphics_irq_test.c`) | Verified (sim, SoC) |
| ASIC readiness | Sky130 proof macro: clean 30 ns, borderline 25 ns, fail 20 ns (`docs/openlane-macro-results.md`) | Macro |

## Tier 1 — Best version of the board (FPGA, buildable next)

Phase 1 MVP from `docs/mobile-soc-roadmap.md`:

- RISC-V host CPU on the FPGA submits kernels/command buffers over the
  documented MMIO ABI (`docs/accelerator-mmio-abi.md`).
- Accelerator renders/computes (triangle, texture, vector kernels) into
  a shared DRAM framebuffer — CPU reads it back with no copy API, using
  the measured uncached/invalidate protocol until a coherent port lands
  (`docs/memory-model.md`, `docs/linux-driver-prototype.md`).
- HDMI scans out **that same shared buffer** (Milestone D1,
  `docs/display-and-vector-path.md`) — one copy of the image.
- Linux UIO driver + `tinygpu.Device` backend bound to real hardware
  (Stage 1, `docs/linux-driver-prototype.md`).
- Acceptance: deterministic render + measured speedup over the
  software-only path for at least one demo kernel.

DDR bridge sketch (reference: open486 on the same Arty A7-100T,
`docs/open486-litedram-reference.md`): LiteDRAM DDR3L controller/PHY
(read-levelled by own init, no soft CPU; BSD-2) behind a bridge with
L2/write-combining and a dedicated display read port. Three master
classes with distinct QoS: CPU (latency-sensitive), accelerator DMA
(throughput), display scan-out (deadline — must never underflow).
open486 partitions 16 MB of its DDR3L as separate VRAM; this design's
acceptance test is stricter: scan-out reads the *shared* framebuffer
buffer directly (D1), one copy.

Blockers, in order:

1. No DDR memory controller on the FPGA top yet — there scan-out still
   reads an internal framebuffer model (two copies). The single-copy
   scanout path is sim-verified (`graphics_scanout_test.c`, both configs
   PASS); the LiteDRAM bridge sketched above is the board-phase path.
2. SoC DMA is port-width bound (see Tier 0): multi-outstanding delivery
   is fixed and integrity-verified (2.02 cycles/beat at depth 16), but
   the floor is 2 cycles/beat from 8 B TL beats — wider beats/bursts
   needed before any LPDDR bandwidth claim (`docs/capability-matrix.md`).
3. IRQ delivery verified in bare-metal SoC test (PLIC trap path); Linux-side IRQ handling still pending.
4. Graphics is not yet integrated into the Chipyard SoC; only
   `decode_kv` is.

## Tier 2 — Best version of the architecture (laptop-class SoC)

Long-term target (profiles in `docs/capability-matrix.md`):

- **Cores:** small RV64GCV application cores (VLEN 128-256), wider
  RVV/vector tile (VLEN 512+, 8-16 lanes) for graphics/ML
  (`docs/display-and-vector-path.md`).
- **Memory:** unified LPDDR5X at 68/102/136 GB/s (Edge-A/B,
  Mobile-C profiles) — spec profiles, not measured.
- **Coherence:** accelerator masters inside the coherence domain
  (Milestone D3). A `fence` does not substitute for this.
- **Display:** controller + GPU as content factory. Scan-out is cheap
  (~0.6 GB/s at 1080p60); producing pixels is the expensive part.
  Fill budget: 2D/UI comfortable on 8 lanes @ 1 GHz, heavy 3D not the
  target (`docs/display-and-vector-path.md`).
- **Workloads:** 2D/UI composition and video/image kernels, triangle
  fill + flat shading in RVV (D4), GEMM/conv/activations as vector
  loops, camera -> kernel -> display demo
  (`docs/mobile-soc-roadmap.md`), and batch=1 edge LLM decode.
- **LLM decode (model, not measurement):** 7B INT4 @ 2k context on the
  102 GB/s SKU ~= 23.8 tok/s, 42 ms/token, 9.3% roofline gap. The
  claimed win is tok/s/W and batch=1 latency at 10-15 W, not beating
  datacenter GPUs (`docs/edge-llm-decode-spec.md`).
- **Memory coordination:** the MCE — per-lane sensors, residency
  table, predictive prefetch of known-ahead KV/weight tiles, and QoS
  so streaming accelerators cannot starve the CPU
  (`docs/memory-coordination-engine.md`).
- **Docking:** the same RVV binary scales from on-die VLEN to an
  external wide vector tile without recompilation
  (`docs/unified-cpu-gpu-rvv.md`) — spec only.

### Non-goals

- Flagship 3D GPU performance, ray tracing, or Vulkan conformance.
- 4K/8K display on the current FPGA.
- Production smartphone tapeout, modem/baseband, proprietary GPU
  driver compatibility.
- Any performance claim over commercial UMA parts until measured
  against a baseline.

### Central open gap

No unified RVV core RTL yet: RVV 1.0 (32 architectural vector
registers, configurable VLEN) is **Spec**-stage in
`docs/capability-matrix.md`. The implemented vector units are custom
extensions. "Fused system" (CPU + MMIO accelerators, proven) and
"unified core" (one RVV pipeline doing scalar + vector + graphics,
research track) are kept as separate claims.

## Bottom line

- **Board best version:** a Linux-running open dev board where CPU +
  accelerator demonstrably share one DRAM framebuffer through one MMIO
  contract, with cycle-measured submission/DMA/coherence numbers and
  one software-baseline comparison.
- **Architecture best version:** a laptop-class RV64+RVV SoC — unified
  LPDDR5X, coherent accelerator port, wide vector memory path,
  MCE-guided placement, DRM/KMS + UIO software — winning on
  simplicity, openness, tok/s/W and small-kernel latency rather than
  peak TFLOPS.
- **Motivation in one line:** memory unification is largely solved;
  execution unification is not — and the remaining costs have moved
  into coherence, launch, and programming-model boundaries that a
  single-ISA design can attack directly.
