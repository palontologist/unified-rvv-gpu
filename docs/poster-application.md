# Poster application: Fused CPU-GPU on RISC-V (draft, 2026-12-16)

Status: ready-to-submit draft. All claims below are either **Verified** in
this repo (see `docs/capability-matrix.md`) or explicitly labeled
**Spec/target**. Nothing is silicon-measured yet; say so in the abstract.

## Title (pick one)

1. **Fused CPU-GPU on RISC-V: an RVA23 host, custom accelerators, and the
   costs measured in between**
2. One ISA, Two Engines: Measuring a Fused RISC-V CPU-GPU System
3. From RVA20 to RVA23: Re-anchoring an Open Fused CPU-GPU Research SoC

Recommended: #1 - it names the host profile (the 2026 hot topic), the
custom work, and the measurement contribution.

## Abstract (application form, ~200 words)

Open RISC-V SoCs usually pair a standard application-class CPU with
vendor accelerators, but the costs that decide whether "fused" systems
actually work - submission latency, DMA throughput, cache coherence
between CPU and accelerator - are rarely measured in the open. We present
an open fused CPU-GPU research SoC (Chipyard SoC, custom graphics and
INT4 decode accelerators behind a versioned MMIO contract and a shared
DRAM framebuffer) and report cycle-accurate measurements: ~70 cycles per
submission, 2.02 cycles per 16 B DMA beat at driver depth 16, fresh CPU
reads of accelerator-written data under strict all-probe tests on both
cached and uncached placements, and single-copy scanout verification. We
further situate the host against the ratified RVA23S64 profile with a
per-extension audit across Rocket, Ara+CVA6 and Kunminghu-V2, and we
report RTL execution of standard RVV kernels on an Ara vector unit,
including an isolated multiply-to-reduction anomaly under
investigation. The poster argues that the durable research layer is the
measured memory contract and the profile discipline, not a custom host
ISA.

## Extended abstract outline

1. **Motivation.** Unified memory products solved the copy problem;
   execution unification (one ISA, one compiler, one launch model) and the
   coherence/sync costs that replace copies remain open. Automotive and
   edge AI pull the same requirements (deterministic latency, RVV compute,
   isolated safety domains).
2. **System.** Rocket RV64 host + graphics accelerator (rasterizer,
   texture, framebuffer interface, scanout reader) + INT4 GEMM / paged-KV
   / attention decode accelerator, MMIO ABI, UIO driver path, Linux 6.12
   guest UIO round-trip demonstrated in Renode.
3. **Measurements (Verified).**
   - Submission: 107-cycle empty round trip, ~57-78 cycles/job flat.
   - DMA: 2.02 cycles per 16 B beat at depth 16 (6.02 at depth 1),
     port-width-bound floor.
   - Coherence: strict all-probe Variant A = fresh on DRAM and uncached
     placements (after two block bugs that had masqueraded as
     incoherence); MMIO readback window verified.
   - IRQ: pin -> PLIC -> trap -> claim -> W1C, exit 258; Linux UIO IRQ
     path PASS in Renode.
   - Scanout: count+checksum matches CPU direct reads, both configs.
   - Scalar baselines on the same harness (matadd, matmul, dp4a, gemv).
4. **Host profile work (Spec/target).** RVA23S64 checklist with
   per-extension columns for Rocket (today), Ara+CVA6 (interim), and
   KMH-V2 (reference). Why: Ubuntu 26.04 mandates RVA23, and the automotive
   and server ecosystems are converging on it.
5. **RVV RTL bring-up.** Ara builds in Chipyard with a documented local
   patch; vadd passes on RTL; vmul/vmacc/vredsum pass individually but a
   multiply-to-reduce path fails - isolation experiments underway (report
   latest evidence on the poster).
6. **Honest limits.** No silicon numbers, no standard-RVV host in the
   prototype, accelerator port not yet coherent-by-hardware, one DDR-less
   FPGA top.

## Figure plan

- F1: SoC block diagram (CPU, accelerators, MMIO, shared DRAM, scanout).
- F2: Capability matrix excerpt (Verified / RTL / Spec / Macro).
- F3: Coherence experiment - the two bugs and the corrected verdict.
- F4: RVA23S64 checklist columns (Rocket vs Ara vs KMH-V2).
- F5: Ara RVV run evidence (vadd pass; isolation table).

## Keywords

RISC-V; RVV; fused CPU-GPU; RVA23; cache coherence; accelerator memory
contract; open-source hardware; edge AI; automotive computing.

## Positioning against the poster landscape (RISC-V Summit Europe 2026)

The poster floor is heavy on security (CHERI, side channels, PQC), CPU
microarchitecture blocks (prefetchers, verification, tracing), compilers
(LLVM/MLIR) and RVV kernel micro-optimizations. Few posters present a
whole fused CPU+accelerator system with measured memory-contract costs,
and none in this list pair an RVA23 profile audit with RVV RTL bring-up.
Do not compete on crypto or ISA-extension novelty; the niche is
system-level measurement of the CPU-accelerator boundary on an RVV-ready
host.

## Claim checklist (paste on the poster)

| Claim | Status |
| --- | --- |
| Submission/DMA/coherence/IRQ/scanout numbers | Verified (sim, SoC) |
| Linux UIO round trip | Verified (Renode guest) |
| RVV on Ara RTL: vadd | Verified (RTL) |
| RVV multiply-to-reduce path | Open - under isolation |
| RVA23S64 compliance of any host | Spec/target, checklist only |
| Silicon numbers | None yet - stated as future work |
