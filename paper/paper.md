# Fused CPU-GPU Computing on RISC-V: A Unified RVV Architecture for Laptop-Class and Embedded Platforms

**Anonymous submission (double-blind review version)**

---

## Abstract

Unified-memory systems (Apple Silicon, AMD Strix Halo, NVIDIA Jetson Thor with CUDA 13 hardware-coherent Unified Virtual Memory) have largely eliminated explicit CPU-GPU copies. What they do not unify is execution: CPU and GPU remain separate processors with separate instruction sets, compilers, driver stacks, and a kernel-launch boundary, while coherence, synchronization, firmware memory partitioning, and (in hybrid laptops) frame copies between integrated and discrete GPUs remain as costs. This paper targets that remaining gap for laptop-class and embedded systems with a fused RISC-V architecture in which vector-capable cores execute scalar control code and data-parallel work under one ISA and one memory model, following the RISC-V Vector (RVV) direction. We are explicit about status: the current Verilog prototype, built on the open tiny-gpu base, implements RV32IM with custom 128-bit vector extensions (16 vector registers) rather than standard RVV; standard RVV (32 architectural vector registers, configurable VLEN) is specified as the target ISA, not claimed as implemented. Integrated in a Chipyard SoC and verified in cycle-accurate simulation (Chipyard/Verilator, Renode, block Verilator, cocotb), a decode accelerator (DMA, INT4 GEMM, paged KV, attention) passes expected-vs-observed tests in three environments, a graphics accelerator writes a shared-memory framebuffer readable by the CPU (661 pixels block-level, 682 in-SoC), the submission path costs 97 cycles round-trip, and shared-framebuffer coherence is verified under strict all-probe tests in both cached-DRAM and uncached-window placements (Section 5.3). We report cycle counts and limitations, and withdraw throughput/energy advantage claims pending end-to-end accelerator comparisons on the same kernels (scalar baselines measured in Section 5.2).

**Keywords:** RISC-V; RVV; unified CPU-GPU; unified memory; heterogeneous computing; vector SIMD; open-source hardware; laptop-class systems; edge AI.

---

## 1. Introduction

The classical split between a general-purpose CPU and a discrete GPU is increasingly expensive in energy-constrained, interactive systems: two ISAs and programming models, kernel-launch and synchronization boundaries, and data movement between separate memory pools. Recent unified-memory architectures have addressed much of the last problem (Section 2.1). They have not addressed the first two, and in hybrid laptops the memory problem itself persists at the display path (Section 2.1). This paper therefore makes a narrower claim than "unified memory": it investigates **execution unification** — one RISC-V ISA, one memory model, and one programming model for scalar control and vector data-parallel work — in laptop-class and embedded systems.

We propose a **fused CPU-GPU architecture** in which RISC-V cores with vector units execute both workload classes interchangeably, with compositional cores providing GPU-like parallelism and (in the target design) standard RVV providing vector-length-agnostic binaries across implementations from 128-bit embedded lanes to wide laptop/accelerator tiles.

**Scope.** The target is laptop-class general-purpose systems: RV64 application cores, virtual memory, Linux, integrated display, and a battery power envelope, together with lower-power embedded systems sharing the same core. The current prototype is substantially smaller (RV32, no MMU, no coherent accelerator port, FPGA-scale bandwidth; Section 6). It is a vehicle for validating the ISA, scheduling, and memory-contract design — including measuring where the design currently fails — not a laptop-competitive product. Microcontroller environments without virtual memory are explicitly out of the target scope, although the same core family applies there.

Our contributions are:

1. A scoped motivation: what unified memory solved, what it did not, and the specific remaining costs in shipping laptop/edge products (Section 2).
2. A credited lineage and a concrete open Verilog prototype: RV32IM with custom INT4/FP32 and 128-bit vector extensions, sparsity-aware execution, a Tomasulo-style reorder buffer, per-thread L1 caches, and a graphics pipeline, built on the open tiny-gpu base (Sections 3–4).
3. Integration of the graphics and decode accelerators into a real RISC-V SoC (Chipyard) behind a documented MMIO contract, with a shared-DRAM framebuffer path (Section 4).
4. Reproducible, cycle-accurate evaluation with expected-vs-observed outputs, cycle counts, and a coherence investigation (strict all-probe tests on both placements, after two block bugs that masqueraded as incoherence) that defines the driver obligation (Sections 5.3, 6).
5. A custom Artix-7 FPGA carrier-board specification for physical bring-up, and an honest roadmap: standard-RVV host integration, coherent accelerator port, multi-outstanding DMA, and IRQ delivery (Sections 4, 6).

---

## 2. Background and Motivation

### 2.1 What unified memory solved — and what remains

Modern systems have largely solved the separate-pool problem at the physical level. Apple M-series processors place CPU, GPU, and memory system behind one physical pool reachable through Metal shared buffers, so explicit host-device copies are avoidable — although CPU and GPU do not share virtual pages, coherence is not automatic, and software must still manage storage modes and synchronization explicitly [10]. AMD Strix Halo (Ryzen AI Max) similarly maps one soldered LPDDR5X pool into GPU virtual address spaces via GPUVM/GTT, but firmware still partitions it: a BIOS UMA carve-out is invisible to the OS, Windows caps the GPU-allocatable fraction, and on Linux users tune kernel GTT limits to unlock the pool [7]. NVIDIA Jetson Thor goes furthest: CUDA 13 provides Unified Virtual Memory with full hardware coherence, direct GPU access to pageable host memory through host page tables, and concurrent CPU/GPU access to managed allocations [8, 9]. We concede these points; a motivation based on "separate memory pools" alone would be aiming at a solved problem.

Four specific shortcomings remain in shipping products, and they define this work's scope:

- **(S1) Copies became synchronization.** On Apple Silicon, allocating a shared Metal buffer triggers system "wiring" and coherence passes over the whole buffer before kernels launch; the cost moved from copying to cache synchronization and storage-mode management [10].
- **(S2) Two execution stacks remain.** CPU and GPU keep distinct ISAs, compilers, shader pipelines, command queues, and firmware/driver stacks, with a launch boundary on every dispatch — a measurable overhead for the many small, latency-sensitive kernels (UI composition, video, canvas, small ML ops) that dominate everyday laptop use.
- **(S3) Hybrid laptops still copy frames.** In iGPU+dGPU laptops the panel is wired to the iGPU; the dGPU renders into its own memory and frames are copied to the iGPU for scan-out unless a display MUX is fitted, which NVIDIA's Advanced Optimus documentation notes "introduces a performance and latency overhead" [11]. dGPU power-gating failures additionally charge idle battery.
- **(S4) "Unified" firmware partitioning.** As the Strix Halo carve-out shows, a physically unified pool can still be statically partitioned by firmware, with the split fixed at boot and the capacity choice soldered in place.

### 2.2 How the proposed design addresses S1–S4

The fused design attacks the execution boundary, not the memory pool: one RISC-V ISA for scalar control and vector data-parallel work removes the second compiler/launch path (S2); a single address space with driver-visible buffer classes removes storage-mode ambiguity (S1, partially — see the coherence limitation in Section 5.3); a single display path in which the vector/graphics units fill the same framebuffer the display controller scans out removes the hybrid frame copy (S3); and a documented, software-visible memory contract replaces opaque firmware carve-outs (S4). These are design goals validated only at prototype scale in Section 5; no claim is made of parity with commercial UMA parts.

### 2.3 RISC-V and RVV as the unifying substrate — stated honestly

RISC-V's modularity scales one base ISA from embedded to application cores, and RVV lives in the same register/memory model as the scalar ISA, so a core can interleave control flow and vector work without a device boundary; vector-length agnosticism further lets one binary target 128-bit embedded lanes and wide tiles without recompilation [1, 2].

**Implementation status, to avoid overclaim:** the prototype in Section 4 does *not* implement standard RVV. Standard RVV specifies 32 architectural vector registers and software-configurable vector length (VLEN/SEW/LMUL) [2]. The prototype implements a custom 128-bit vector extension (16 vector registers, fixed width, CUSTOM2 opcode) inspired by RVV's model. Standard RVV is the specified target ISA of the architecture (Section 3); the current hardware contribution is the surrounding core, accelerator, memory-contract, and measurement infrastructure into which a verified RVV host (e.g. an Ara/CVA6-class core, whose vector-store invalidation mechanism addresses the coherence gap measured in Section 5.3) is to be integrated. "Fused system" (CPU + MMIO accelerators, demonstrated) and "unified core" (one RVV pipeline for all workload classes, research track) are kept as separate claims throughout.

### 2.4 Related work and lineage

This work builds directly on the open-source **tiny-gpu** project by Adam Maj [12], which established the RISC-V GPU RTL base (scalar core, thread/block model, accelerator structure) from which the prototype in Section 4 evolved; that lineage is credited here explicitly. Open-source GPU implementations such as Miaow [5] and VeriGPU [6] demonstrate GPU microarchitecture in the open but retain a distinct accelerator model and a large codebase. tiny-gpu takes a different approach: starting from a minimal, documented RISC-V scalar core and adding GPU-relevant features incrementally, making the design transparent and extensible. The new contributions over the base are the laptop-scoped motivation (Section 2), SoC integration behind a versioned MMIO contract, the shared-DRAM framebuffer path, the decode accelerator verification across three environments, and the cycle/coherence measurements (Sections 4–5).

---

## 3. Proposed Unified Architecture

### 3.1 Design principles

1. **One ISA, one memory space (target).** All cores execute RISC-V; vector operations use the RVV model in the target design (custom vector extension in the current prototype, Section 2.3). There is no separate device address space.
2. **Composable cores.** Each core is a RISC-V CPU with a vector unit (target) or vector extension (prototype); cores are replicated to scale throughput like a GPU.
3. **Energy-aware execution.** Sparsity detection skips work for zero operands; caches and scratchpad double-buffering reduce off-chip traffic. (No energy claims are made from simulation; see Section 5.4.)
4. **Open and documented.** Open Verilog, a versioned MMIO register contract, and an explicit capability matrix separating *Spec / RTL / Verified / Macro* status for every claimed feature.

Laptop-class prerequisites for the target design — RV64 application cores, an MMU (Sv39-class) shared by scalar and vector execution, a coherent L2/accelerator port, and a Linux display stack — are part of the architecture specification and roadmap (Section 6). They are not present in the current prototype and are not claimed.

### 3.2 Core microarchitecture (current prototype)

Each core contains:

- A 7-stage pipeline (IDLE, FETCH, DECODE, REQUEST, WAIT, EXECUTE, UPDATE).
- Scalar RV32IM ALU and register file (32 x 32-bit).
- Custom vector register file (16 x 128-bit) and vector ALU — a fixed-width extension, *not* standard RVV (Section 2.3).
- Per-thread private L1 data cache (2-way set-associative, write-through).
- Tomasulo-style ROB for out-of-order writeback and hazard management.
- Program counter and load-store unit.

Threads are grouped into blocks and dispatched to cores by a central dispatcher. Each thread maintains private architectural state (PC, scalar and vector registers stored in `examples/rtl/`, L1 cache via `l1_cache.sv`) while executing the same kernel in SIMD fashion.

### 3.3 Scheduling and sparsity

A single scheduler advances a block through the pipeline. Before EXECUTE, it checks the ROB for unresolved writes to the source registers; if a hazard exists, the pipeline stalls until resolution or forwarding. For ML workloads, the scheduler detects when all threads in a block have zero-valued operands for an ALU operation and skips EXECUTE, writing zero directly to save power and cycles.

### 3.4 Memory system

Global memory is shared and unified. Each core's threads access it through private L1 caches (write-through, LRU replacement). A memory controller arbitrates among channels to throttle traffic and relay responses. The data bus is 128 bits wide when vector mode is enabled, allowing a single load/store to move a full vector register. **Coherence status:** caches are per-thread; accelerator writes reach the L2 (DRAM placement) or an uncacheable window, and Section 5.3 verifies fresh reads under strict tests in both placements, with an MMIO readback window as a cache-bypassing alternative. The driver nevertheless keeps an explicit ownership/completion protocol (Section 5.3).

### 3.5 ISA extensions (as implemented)

The prototype extends RV32IM with custom opcodes:

| Opcode | Name | Description |
|---|---|---|
| CUSTOM0 | RET | Thread retirement |
| CUSTOM1 | DP4A / FP32 | Scalar INT4 dot-product accumulate; FP32 stubs |
| CUSTOM2 | Vector SIMD (custom, not RVV) | 128-bit packed vector operations |

Vector operations include 16-lane INT8 add/multiply/MAC, 4-lane INT4 DP4A (each 8 x INT4), and FP32 stubs, plus a prefetch hint. Special registers (%blockIdx, %blockDim, %threadIdx) are mirrored in both scalar and vector register files to support the SIMT programming model. Standard RVV instructions, 32 architectural vector registers, and configurable VLEN remain specification-stage (Sections 2.3, 6).

---

## 4. Implementation

The prototype is implemented in approximately 20 SystemVerilog files (snapshot in `examples/rtl/`: `core.sv`, `gpu.sv`, `rasterizer.sv`, `texture_unit.sv`, `framebuffer_if.sv`, `vec_alu.sv`, `vreg.sv`, `rob.sv`, `l1_cache.sv`, `dma_engine.sv`, `scratchpad.sv`, `decode_kv_top.sv`, `gemm_tile_int4.sv`, `kv_pager.sv`, `attention_decode.sv`, and wrappers) and evolved through seven milestones:

1. RV32IM scalar core.
2. INT4/FP32 custom extensions for ML inference.
3. Sparsity-aware execution.
4. Out-of-order execution with Tomasulo-style ROB.
5. Per-thread L1 data cache.
6. Graphics pipeline (rasterizer, texture unit, framebuffer).
7. 128-bit vector extensions (INT8/INT4 SIMD, FP32 stubs).

Two accelerators are integrated behind standard bus interfaces beyond the base tiny-gpu design:

- **Graphics accelerator** (`graphics_accel_axi.sv`): AXI4-Lite control (versioned MMIO register block, IRQ status write-1-to-clear, reset) wrapping the rasterizer/texture/framebuffer blocks; pixels stream out an AXI4-Lite master to `FB_BASE + y*FB_STRIDE + x*4` in shared DRAM (single outstanding write, no bursts — adequate for the 640x480 target, not a bandwidth path).
- **Decode accelerator** (`decode_kv_top.sv`): DMA engine + double-buffered scratchpad (2 x 4096 x 128-bit) + INT4 GEMM tile (8 MACs/cycle, Q8 scale) + paged-KV address generator (16 tokens/page) + attention decode, integrated into a Chipyard SoC (`DecodeKvRocketConfig`, Rocket RV64GC, MMIO at 0x7000, TileLink DMA client).

### 4.1 Hardware platform

For physical bring-up, a custom carrier board targets:

- FPGA: AMD Xilinx Artix-7 (XC7A100T-2FGG484I).
- Memory: DDR3L x16 (MT41K256M16TW-107:P). *No DDR controller is integrated in the FPGA top yet (scan-out there still reads an internal model); the single-copy scanout path is verified in simulation (Section 5.3).*
- Video output: HDMI 1.4 via SII9022A transmitter (640x480@60 in the current RTL top).
- Power: USB-C PD with multi-rail regulation (1.0 V, 1.8 V, 1.35 V, 3.3 V).

The board was developed with a code-first workflow (Solder CLI) and is KiCad-compatible.

### 4.2 Verification environment

Simulation uses Icarus Verilog + cocotb (block level, tiny-gpu harness) and, for the integrated results in Section 5, Verilator block harnesses, a full Chipyard SoC in Verilator (cycle-accurate RTL, `mcycle` and RTL perf-counter deltas; identical binaries are bit-deterministic), and Renode board models (`riscv_virt` RV32, StarFive JH7100 RV64, plus a Python decode_kv peripheral). Kernels are bare-metal RISC-V programs driving the accelerators over MMIO; completion is observed by polling status/done bits and DMA byte-count deltas. All numbers below are cycle-accurate simulation of RTL — not FPGA or silicon measurements — and are reported in cycles, not converted to GB/s or watts (Section 5.4).

---

## 5. Evaluation

### 5.1 Functional validation: expected vs. observed

Two test families are reported. (i) The genesis tiny-gpu kernels — matrix addition (RV32I, 8 threads, C[i] = A[i] + B[i], exercising %blockIdx/%blockDim/%threadIdx), matrix multiplication (RV32IM), and vector DP4A (CUSTOM2, VDP4A.I4) — pass functionally in the tiny-gpu cocotb harness [12]; their per-kernel cycle counts were not re-measured in the integrated harness and are **not** claimed here. (ii) The integrated-accelerator tests below, all reproducible from the repository harnesses.

**decode_kv (expected -> observed, block harness):**

| Check | Expected | Observed |
|---|---|---|
| DMA | bytes=128, total_cycles=16, stall=8, util=50.00% | bytes=128, total_cycles=16, stall=8, util=50.00% |
| GEMM (INT4 tile) | acc=32 | acc=32 |
| KV pager | addr=0x00001010, bytes=8 | addr=0x00001010, bytes=8 |
| Attention | score=8, seen_done=1 | score=8, seen_done=1 |
| Stress (100-beat, 40-stage response pipeline) | reqs=100, rsps=100, max_inflight=32, bytes=1728, probe=8 | reqs=100, rsps=100, max_inflight=32, bytes=1728, probe=8 (exactly 100 issued: no over-issue; in-flight peaks at the MAX_OUTSTANDING=32 limiter) |
| Back-to-back descriptors | done=1, bytes=1744, buf_sel toggled | done=1, bytes=1744 |

The same MMIO/ABI tests PASS on the Chipyard+Verilator SoC (smoke + stress: 100x soak, DMA edge cases including stride=2, zero-length and 64 KiB max descriptors, page-boundary crossing, KV sweep pages 0–3/heads 0,2,7/K+V/INT8+FP16, attention sweep ctx_len 1/2/4 with negative scores) and on Renode RV32 and RV64 models.

**Graphics shared framebuffer (expected -> observed):**

| Level | Test | Expected | Observed |
|---|---|---|---|
| cocotb, AXI memory model | CPU pre-fills sentinel; GPU renders triangle; CPU reads back | 661 px at `FB_BASE`, FB_WRITES == model write count, CRC32 match | 661 px, CRC32 `0x0b613437`, 0 dropped/out-of-range fragments, 0 bus errors, distinct pixels == writes |
| Chipyard SoC (Rocket RV64GC + `graphics_accel_axi`) | Variant B (cold): draw, then CPU reads framebuffer | Drawn colour visible to CPU (all reads miss L1) | 682 pixel writes; cold CPU read returns the drawn colour — write path reaches L2/DRAM through the real memory hierarchy |
| Chipyard SoC | Variant A (warm): CPU dirties 6 pixels, `fence`, GPU rewrites them, CPU re-reads | Fresh GPU values *if* coherent | All six probes read fresh GPU colour (exit 1011, strict all-probe test) in both DRAM and uncached-window placements, after fixing a rasterizer redraw bug that initially masqueraded as incoherence (Section 5.3) |

### 5.2 Performance baseline: submission path and DMA (measured cycles)

Chipyard/Verilator, `DecodeKvRocketConfig`. The CPU window decomposes as `cpu = doorbell->completion`, `accel = DMA RUN-state cycles` (RTL counter, data-plane only), `overhead = cpu - accel - poll granularity`, with the invariant `stall <= accel <= cpu` holding at every size.

Control plane (cycles, driver DMA depth 16): MMIO read 11 (pipelined), posted write 12, write+readback 24, program-job (5 descriptor writes) 61, **empty round trip (zero-length job) 97** — i.e. per-job submission overhead is ~60–76 cycles, flat in job size.

Amortization (selected rows; full table in repository):

| Beats | Bytes | CPU cycles | Accel cycles | Overhead | Cycles/beat | Data-plane share |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 16 | 88 | 7 | 59 | 88.0 | 8.0% |
| 16 | 256 | 124 | 39 | 63 | 7.8 | 31.5% |
| 64 | 1024 | 234 | 136 | 76 | 3.7 | 58.1% |
| 256 | 4096 | 610 | 521 | 67 | 2.4 | 85.4% |
| 1024 | 16384 | 2146 | 2064 | 60 | 2.10 | 96.2% |

Steady-state cost at driver depth 16 is flat at **2.02 cycles per 16-byte beat (7.92 B/cycle)** (521/256, 2064/1024) and reproduces exactly on re-run (2064 = 2064). This is a 2.9x improvement over the depth-1 configuration measured earlier in this study (6.02 cycles/beat, 6168 accel cycles at 1024 beats), obtained after fixing the wrapper: the Chipyard DMA client now issues up to 32 concurrent Gets with per-source-id assembly and in-order delivery (integrity-verified at depth 32: 32 distinct-word beats spot-checked in order, no loss/reorder), while the driver programs depth 16. Depth sweep at 1024 beats (accel cycles): depth 1: 7182, 4: 2063, 8: 2062, 16: 2061, 32: 2063 — saturating at depth 4, because the floor is now **2 cycles/beat from the 8-byte TileLink beat** (two D beats per 16-byte Get at one beat/cycle), not queue depth. Injected-latency checks confirm the depth choice: depth 8 already saturates at latency 32 (2094 cycles), depth 16 saturates at latency 64 (2373). The root cause of the original single-outstanding behavior was subtle and is worth recording: FIRRTL optimized the delivery condition `qlen != 0 && donv(head)` into the 6-bit `(qlen & donv[head])`, whose truncation to the 1-bit `mem_rsp_valid` port is `qlen[0] & donv[head]` — delivery therefore stalled whenever the in-flight count was even, invisible at depth 1 (qlen==1). The fix drops the redundant count check (`donv(head)` set implies a non-empty queue, since donv is cleared on pop). The block-level DMA engine reaches 87.95% utilization (from 19.71% without double-buffering) against a modeled 40-stage response pipeline; no LPDDR bandwidth number is claimed from any of these simulation figures. Bandwidth-relevant findings: useful batching threshold ≈ 4 KiB-class transfers (data-plane share crosses 85% at 4 KiB, 96% at 16 KiB); a 128-bit port caps at ~15.95 B/cycle; the first 682-pixel graphics draw costs ~5k cycles (~8 cycles/pixel) end-to-end.

**Scalar CPU baseline (measured, same harness).** Plain scalar C implementations of the compute kernels on the same Rocket host (`-O2`, rv64imac, best-of-3 `mcycle`, LCG-filled inputs outside the timed windows, untimed independent verification in different loop order; all PASS):

| Kernel | Work | Cycles (best) | Cycles/op |
|---|---|---:|---:|
| matadd i32 | N=1024 | 8,216 | 8.02 /elem |
| matmul i32 | 32x32x32 | 376,727 | 11.50 /MAC |
| dp4a int4 (scalar nibble unpack) | 1024 pairs x 8 | 168,997 | 20.63 /MAC |
| gemv int4xint8 | 64x256 | 309,808 | 18.91 /MAC |

The INT4 kernels cost 19–21 scalar cycles/MAC, dominated by nibble unpack/sign-extension — the gap the GEMM/DP4A tiles exist to close. These are denominators for future comparisons, not speedups: the accelerator numbers above measure submission and transfer, and the GEMM tile's 8 MACs/cycle is a compute-only peak excluding DMA, so no end-to-end advantage is claimed from juxtaposing them.

**Baseline comparisons included and excluded.** Included: control-plane vs data-plane decomposition (above), block-level DMA utilization with/without double-buffering (19.71% -> 87.95%, modeled pipeline, labeled as such), and the cold/warm coherence variants as an ablation of cache state. Excluded (explicitly *not* claimed): throughput or energy advantage over a scalar-CPU software baseline on the same kernels, and any tok/s or GB/s figure. The decode roofline numbers sometimes quoted for this design (e.g. 7B INT4 @ 2k ctx, 102 GB/s SKU ≈ 23.8 tok/s, 1.98 tok/s/W) are analytical models (`examples/llm_decode_roofline.py`), not measurements, and appear in this paper only as targets. Scalar baselines for the kernels are now measured (table above); the missing comparison is end-to-end accelerator execution of the identical kernel definitions through the full program+DMA+compute+readback path, required before any advantage claim (Section 6).

### 5.3 Coherence: verified on both placements (and two bugs that masqueraded as incoherence)

With a real caching CPU, Variant B (cold) reads fresh GPU pixels in all placements. Variant A (warm: CPU dirties six probe lines with a sentinel, `fence`, GPU redraws, CPU re-reads) now also reads fresh on all six probes (exit 1011, strict all-probe test) in **both** placements: cached DRAM framebuffer (graphics Puts route through the InclusiveCache, which probes/invalidates the dirty L1 lines) and an uncached device-memory window (TLTestRAM at 0x40000000, `RegionType.UNCACHED`; PMA-uncacheable CPU accesses bypass caches by construction). An MMIO readback window in the wrapper (CPU reads pixels via wrapper-issued TL Gets, bypassing CPU caches entirely) is likewise verified on both placements (all-six mask on direct and MMIO paths).

This verdict reversed an earlier measured-non-coherence conclusion (exit 1012) once two block bugs were found and fixed: (1) the rasterizer never reset its scan position between triangles, so a redraw emitted only the first row (21 pixels) and never reached the probe pixels — Variant A was measuring missing writes, not stale caches (soft-reset redraw emitted the full 661 and localized the bug; the RTL fix initializes scan position at setup); and (2) the wrapper passed AXI word data unshifted into the TileLink beat, so upper-half words landed in the lower half (invisible against DRAM/L2, exposed by TLTestRAM odd-word probes). The probe itself was also strengthened: it now requires all six probes to agree, where the earlier any-fresh rule let partial eviction masquerade as coherence. Driver obligations remain prudent engineering (completion via MMIO status/IRQ, explicit ownership) but are no longer forced by measured incoherence on this hierarchy; a second measured cost stands: on this core configuration (`nMSHRs = 0`), cold CPU reads of device-written buffers cost ~1000 cycles each, making CPU-side readback/post-processing the frame-time bottleneck, ahead of GPU write bandwidth. A scanout reader peripheral (sequential TileLink Gets from the framebuffer base with stride, accumulating count+checksum) likewise matches CPU direct-read sums over identical addresses on both placements — CPU-written rows and the graphics-drawn bbox alike — verifying the single-copy display path in simulation (clean finish on both configs). Completion IRQ delivery is verified end-to-end in the SoC bare-metal test: accelerator pin → PLIC (source 2) → M-mode external trap → claim/complete → write-1-to-clear drops the pin (exit 258).

### 5.4 Design parameters and reporting discipline

| Parameter | Default | Description |
|---|---|---|
| NUM_CORES | 2 | Compute cores |
| THREADS_PER_BLOCK | 4 | SIMD width per core |
| ROB_DEPTH | 16 | ROB entries per core |
| L1_SETS | 16 | L1 sets per thread |
| VECTOR_ENABLE | 1 | 128-bit data bus (0 = 32-bit) |
| DATA_MEM rows | 256 | Word-addressable data rows |
| PROGRAM_MEM rows | 256 | Word-addressable instruction rows |

Cycle counts are kernel- and configuration-dependent; differences under ~1% are code-layout noise (measured: re-layout shifted a 1024-beat figure by 3 cycles, 0.05%). We emphasize correctness, configurability, and measured costs (submission, coherence, readback) over headline throughput, and report no area/power numbers from simulation. An OpenLane Sky130 macro proof (clean at 30 ns, borderline 25 ns, failing 20 ns) exists as a flow check, not a packaged chip.

---

## 6. Limitations and Future Work

- **Standard RVV not implemented.** Custom 128-bit vector extension (16 registers, fixed width); RVV 1.0 (32 registers, configurable VLEN) is specification-stage. Next: integrate a verified RVV host core (Ara/CVA6-class) and re-express kernels as RVV loops validated against Spike/QEMU.
- **FP32 is stubbed.** Vector and scalar FP32 paths are placeholders pending IEEE-754-compliant IP.
- **Coherence is host-dependent (verified, Section 5.3).** On this Rocket+InclusiveCache hierarchy, graphics writes through the L2 (DRAM) or via an uncached window both read fresh under strict tests; coherence for other hosts/placements (e.g. a future RVV host without an invalidation path for accelerator masters) remains a selection criterion, and the driver keeps the conservative ownership/completion protocol regardless.
- **No MMU / virtual memory.** RV32 prototype without paging; laptop scope requires RV64 + Sv39 shared by scalar and vector execution.
- **SoC DMA is port-width bound.** Multi-outstanding delivery is fixed (2.02 cycles/beat at driver depth 16, integrity-verified); the remaining floor is 2 cycles/beat from 8-byte TileLink beats. Wider beats/bursts (or multiple channels) are required before any LPDDR bandwidth claim.
- **Display path incomplete on FPGA.** In simulation, a scanout reader peripheral reads the shared framebuffer over TileLink (count+checksum match CPU direct reads on both placements — single copy verified, Section 5.3). On the FPGA top there is still no DDR controller and scan-out reads an internal framebuffer model; HDMI timing closure remains open. No graphics writeback bandwidth measurement exists.
- **No branch-divergence handling beyond lockstep** (RVV masks/`vmerge` are the target mechanism, unimplemented); no multi-warp scheduling (one block runs to completion per core); **no memory coalescing**.
- **IRQ delivery verified in bare-metal SoC test only** (PLIC trap path); Linux-side IRQ handling is pending. **Physical bring-up** of the carrier board is in progress; no FPGA or silicon performance/energy numbers exist.
- **End-to-end accelerator comparison pending.** Scalar baselines are measured (Section 5.2); the accelerator must still run the identical kernel definitions through the full program+DMA+compute+readback path before any throughput/energy claim.

---

## 7. Conclusion

This paper presented a fused CPU-GPU architecture on RISC-V scoped to the gap that unified memory leaves open: separate ISAs, compilers, launch boundaries, and coherence/sync costs in laptop-class systems. Building on the credited open tiny-gpu base, the prototype implements RV32IM with custom vector extensions, sparsity-aware and out-of-order execution, and graphics/decode accelerators integrated into a real RISC-V SoC behind a documented MMIO contract. Cycle-accurate evaluation verifies the decode accelerator across three environments, demonstrates a shared-DRAM framebuffer path, measures a 97-cycle submission round trip and, after fixing a wrapper delivery bug, 2.02 cycles/beat DMA operation (from 6.02 single-outstanding), and verifies shared-framebuffer coherence under strict all-probe tests on both cached-DRAM and uncached-window placements (Section 5.3), with driver obligations retained as prudent engineering. Scalar baselines are measured (Section 5.2); standard RVV, a coherent accelerator port, and virtual memory are stated as the roadmap — not as results. The design is intended as a transparent, extensible platform for research in unified, energy-efficient, open computing.

---

## References

1. A. Waterman and K. Asanovic, "The RISC-V Instruction Set Manual, Volume I: User-Level ISA," RISC-V Foundation, 2019.
2. RISC-V International, "The RISC-V Vector Extension (RVV) Specification," 2021.
3. K. Asanovic et al., "The Rocket Chip Generator," UC Berkeley, 2016.
4. (Reserved for host-core integration references in the revised submission.)
5. M. Owaida et al., "Miaow: An Open Source GPU," 2015.
6. H. Perkins, "VeriGPU: An Open Source Verilog GPU," 2020.
7. AMD, "AMD Strix Halo System Optimization (ROCm Documentation)," https://rocm.docs.amd.com/en/docs-7.2.0/how-to/system-optimization/strixhalo.html
8. NVIDIA, "What's New in CUDA Toolkit 13.0 for Jetson Thor: Unified Arm Ecosystem and More," 2025. https://developer.nvidia.com/blog/whats-new-in-cuda-toolkit-13-0-for-jetson-thor-unified-arm-ecosystem-and-more/
9. NVIDIA, "CUDA Programming Guide — Unified Memory." https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/unified-memory.html
10. Apple, "Synchronizing CPU and GPU Work (Metal Documentation)." https://developer.apple.com/documentation/metal/synchronizing-cpu-and-gpu-work
11. NVIDIA, "Advanced Optimus Overview (Support)." https://nvidia.custhelp.com/app/answers/detail/a_id/5097/~/nvidia-advanced-optimus-overview
12. A. Maj, "tiny-gpu: An Open-Source RISC-V GPU in Verilog (genesis base for this work)," GitHub. https://github.com/adam-maj/tiny-gpu
13. Dagstuhl Publishing, "OASIcs - OpenAccess Series in Informatics," https://www.dagstuhl.de/oasics (official template for the resubmission).

---
