# Submission Metadata (PARMA-DITAM — revised draft for a future edition)

> Note: the manuscript (`paper.md`) is anonymized for double-blind review.
> Author identity below is for submission-system metadata only and must
> not appear in the manuscript PDF. Resubmission must use the official
> OASIcs template, anonymized, with no draft notice.

## Title
Fused CPU-GPU Computing on RISC-V: A Unified RVV Architecture for Laptop-Class and Embedded Platforms

## Author
George Karani
FrontForum Focus
georgekarani44@gmail.com

## Abstract
Unified-memory systems (Apple Silicon, AMD Strix Halo, NVIDIA Jetson Thor with CUDA 13 hardware-coherent Unified Virtual Memory) have largely eliminated explicit CPU-GPU copies. What they do not unify is execution: CPU and GPU remain separate processors with separate instruction sets, compilers, driver stacks, and a kernel-launch boundary, while coherence, synchronization, firmware memory partitioning, and (in hybrid laptops) frame copies between integrated and discrete GPUs remain as costs. This paper targets that remaining gap for laptop-class and embedded systems with a fused RISC-V architecture in which vector-capable cores execute scalar control code and data-parallel work under one ISA and one memory model, following the RISC-V Vector (RVV) direction. We are explicit about status: the current Verilog prototype, built on the open tiny-gpu base, implements RV32IM with custom 128-bit vector extensions (16 vector registers) rather than standard RVV; standard RVV (32 architectural vector registers, configurable VLEN) is specified as the target ISA, not claimed as implemented. Integrated in a Chipyard SoC and verified in cycle-accurate simulation (Chipyard/Verilator, Renode, block Verilator, cocotb), a decode accelerator (DMA, INT4 GEMM, paged KV, attention) passes expected-vs-observed tests in three environments, a graphics accelerator writes a shared-memory framebuffer readable by the CPU (661 pixels block-level, 682 in-SoC), the submission path costs 97 cycles round-trip, and shared-framebuffer coherence is verified under strict all-probe tests in both cached-DRAM and uncached-window placements (Section 5.3). We report cycle counts and limitations, and withdraw throughput/energy advantage claims pending end-to-end accelerator comparisons on the same kernels (scalar baselines measured in Section 5.2).

## Keywords
RISC-V; RVV; unified CPU-GPU; unified memory; heterogeneous computing; vector SIMD; open-source hardware; laptop-class systems; edge AI.

## Review-response summary (internal — not for submission)
- R1 (motivation/UMA): conceded in §2.1 with Apple/Strix Halo/Jetson Thor CUDA 13; scope narrowed to laptop-class systems with explicit prerequisites; four specific remaining shortcomings S1–S4 named and mapped to design goals in §2.2.
- R2 (novelty/RVV/results/format): adam-maj/tiny-gpu credited as genesis base [12]; RVV status corrected everywhere (custom extension now, standard RVV spec-stage); §5 rewritten with expected-vs-observed tables and measured cycle counts; throughput/energy claims withdrawn pending scalar baseline; manuscript anonymized for double-blind with OASIcs template for resubmission.
- R3 (sketchy/no evaluation/prior work): §5 now reports decode_kv verification (3 environments), graphics shared-FB tests, submission-perf baseline tables, and a coherence investigation (verified fresh on both placements after fixing two block bugs that masqueraded as incoherence; §5.3); §6 lists gaps honestly. Still open: end-to-end accelerator comparison on the same kernels (scalar baselines now measured, §5.2), RVV host RTL, coherent accelerator port, DDR controller — stated as future work, not results.
