# Poster submission (revised 2026-12-16)

Internal changelog vs the previous version (do not submit this section):

- DMA: kept the block-level 87.95% (labeled) and added the **SoC-measured**
  2.02 cycles/16 B beat (7.92 B/cycle) at driver depth 16, port-width-bound floor.
- Added measured submission latency (107-cycle empty round trip, ~57-78 cycles/job).
- Added the coherence outcome: strict all-probe tests read **fresh** on both
  cached-DRAM and uncached placements after two block bugs that had
  masqueraded as incoherence; MMIO readback window verified.
- Added IRQ: pin -> PLIC -> trap -> claim -> W1C verified in the SoC, and a
  **Linux 6.12 UIO submit/IRQ/ack round trip PASS in Renode**.
- Added single-copy scanout verification (count+checksum vs CPU direct reads).
- Corrected the RVV framing: the prototype's vector unit is a fixed-width
  custom extension; standard **RVV** is now exercised functionally on Spike
  (multi-VLEN PASS) and is being brought up on an Ara RTL host (builds with a
  documented patch; vadd correct; a multiply-to-reduction anomaly is under
  investigation - do not claim more than that).
- Re-anchored the host profile to **RVA23S64** with a per-extension audit
  (Rocket today / Ara+CVA6 / Kunminghu-V2 reference), because Ubuntu 26.04
  mandates RVA23.
- Scalar baselines are now measured (matadd, matmul, dp4a, gemv), so the
  "pending scalar baseline" wording is gone; real-board tok/s/W (llama.cpp)
  remains the open calibration.

---

## Title

Edge AI on RISC-V: Tiny Vector Acceleration with Local-First Infrastructure for Global Scale

## Format

Poster (accepted). Preferred technical track: AI/ML; also Embedded/IoT,
Custom compute including Accelerators and Extensions.

## Description (for the website schedule)

Running AI inference at the edge is limited less by raw math than by data
movement. We present a tiny RISC-V + vector/accelerator system for
local-first inference that improves effective bandwidth per token through
DMA double-buffering, scratchpad tiling, and INT4/KV-aware data paths (with
on-the-fly packed/dequantized data movement as the next step). Measured in a
Chipyard SoC, the multi-outstanding DMA path sustains 2.02 cycles per 16 B
beat (7.92 B/cycle at driver depth 16, port-width bound), on top of a
block-level 19.71% -> 87.95% bandwidth-utilization improvement in
microbenchmark simulation. An analytical 7B INT4 decode estimate reaches
23.80 tok/s at 102 GB/s (9.3% roofline gap), and a Sky130 OpenLane macro GDS
flow is completed as tool-reported proof. The same prototype verifies
accelerator-to-CPU coherence under strict all-probe tests on both cached and
uncached placements, end-to-end completion IRQ delivery, and a Linux UIO
submit/IRQ/ack round trip in a Renode guest, while a standard-RVV host is
being brought up (functional Spike PASS at multiple VLENs; Ara RTL executing
vadd correctly). The architecture lets each node run private, low-latency AI
autonomously, while a local-first sync model scales fleets globally without
cloud lock-in.

## Extended abstract

Edge AI on RISC-V: RVV Vector Acceleration and Local-First Infrastructure
for Globally Scaled Edge Inference

This talk presents a tiny GPU-class RISC-V vector/accelerator design and its
local-first inference runtime as a co-designed stack for privacy-preserving
edge AI. The core analysis is that batch=1 LLM/edge inference is usually
limited by data movement, not raw math: useful throughput is driven by
effective bandwidth (tok/s ~= usable_BW / bytes_per_token). We show how a
small RISC-V-controlled accelerator (DMA + double-buffered scratchpad + INT4
GEMV + KV/attention path) turns that constraint into a practical design
target by sustaining memory bandwidth and reducing bytes moved per token.

Rather than treating hardware and software as separate layers, we analyze
their contract: how DMA descriptors, tile layout, quantized/KV formats, and
completion interrupts shape runtime scheduling; and how local-first state
sync lets each node operate autonomously while scaling to fleets. Evidence
is labeled by class throughout:

- **RTL simulation (Verified):** decode path passes in three environments
  (block Verilator, Chipyard SoC, Renode). SoC DMA: 2.02 cycles per 16 B
  beat at depth 16 (6.02 at depth 1) after a multi-outstanding delivery fix,
  with a 2-cycle floor from 8 B TileLink beats. Submission: 107-cycle empty
  round trip, ~57-78 cycles/job. Accelerator-to-CPU coherence: fresh reads
  under strict all-probe tests on cached-DRAM and uncached placements (two
  block bugs had masqueraded as incoherence), plus a verified MMIO readback
  window. Completion IRQ: pin -> PLIC -> trap -> claim -> W1C.
- **Linux guest (Verified, Renode):** Linux 6.12 boots to userspace and a
  UIO client completes a mmap -> submit -> blocking IRQ read -> ack round
  trip against the accelerator model.
- **Microbenchmark simulation (Verified, block):** DMA bandwidth utilization
  19.71% -> 87.95% with double buffering (modeled response pipeline).
- **Analytical:** 7B INT4 decode at 102 GB/s ~= 23.80 tok/s (42 ms/token,
  9.3% roofline gap); roofline numbers are models, not measurements.
- **Tool-reported:** Sky130 OpenLane macro GDS flow completed.
- **Scalar baseline (Verified):** matadd 8,216 cycles; matmul 11.50
  cycles/MAC; dp4a 20.63; gemv 18.91 - the denominator for future speedup
  claims.
- **RVV host bring-up (in progress):** standard RVV kernels PASS functionally
  on Spike at VLEN 512-2048 effective; an Ara vector unit builds in
  Chipyard with a documented local patch and executes vadd correctly on RTL,
  with a multiply-to-reduction anomaly under active isolation.

The host profile target is anchored to RVA23S64 - the baseline Ubuntu 26.04
mandates - with a per-extension checklist audited across our Rocket host,
an Ara+CVA6 interim host, and Kunminghu-V2 as reference. Our own prototype
vector unit is a fixed-width custom extension today; standard RVV (32
architectural registers, configurable VLEN) is the specified target, not
claimed as implemented.

We also outline the next improvement from recent memory-bandwidth research:
on-the-fly packed KV/weight decompression and DRAM-aware tiling to raise
effective bandwidth without adding compute units.

## Three to Five Things the Audience Will Learn

1. How to map decode inference to tiny RISC-V vector/accelerator hardware:
   length-agnostic RVV-style thinking, INT4/INT8 data paths, and why decode
   kernels should be sized by bytes/token and sustained bandwidth.
2. The hardware/software contract for a tiny accelerator: DMA descriptors,
   double-buffered scratchpad scheduling, MMIO control/completion, vector/
   state isolation, and memory-layout knobs (tile/stride/format/prefetch) -
   including how completion IRQs and a Linux UIO path are verified.
3. How to make memory-bound inference faster without "more math":
   bandwidth-utilization tuning, quantized KV, and on-the-fly packed/
   dequantized data movement to increase effective bandwidth.
4. A local-first edge AI architecture pattern: on-device inference and data
   ownership, offline-first operation, conflict-safe model/config/telemetry
   sync, and cloud as best-effort rather than the execution path.
5. How to evaluate claims honestly: separating simulated, analytical,
   tool-reported, and real-board measurements; how profile anchoring (RVA23)
   keeps a stack portable; and a benchmark plan using llama.cpp on RISC-V
   boards to calibrate model-vs-real tok/s/W.

## Hardware, Software, or Both

Both, with a software emphasis. The presentation covers the accelerator
microarchitecture (DMA, scratchpad, GEMM/KV/attention datapath) and the
RISC-V-facing hardware contract, but focuses mainly on the inference runtime,
memory-layout/scheduling decisions, measurement methodology, and local-first
fleet orchestration.

## Novel Thing(s) Described

- A memory-first tiny GPU/vector accelerator design for edge decode,
  optimized for effective bandwidth per token rather than peak TOPS.
- A co-designed DMA + double-buffer + scratchpad + packed-KV path that
  treats decompression/layout as part of the compute feed, not a storage
  afterthought.
- A local-first inference runtime model where the RISC-V node is the
  autonomous execution/ownership boundary and cloud sync is secondary.
- An evidence-labeled development loop: RTL sim -> bandwidth microbench ->
  analytical roofline -> OpenLane macro GDS -> real-board calibration,
  with a profile-anchored host target (RVA23S64).

## Technology Type and Status

A mixed hardware/software stack in prototype form.

- **Available now (prototype):** RTL modules and simulation tests for
  DMA/scratchpad/GEMM/KV/attention; SoC integration with measured submission,
  DMA, coherence and IRQ results; Linux UIO round trip in a Renode guest;
  Python microbench/roofline models; OpenLane Sky130 macro config and
  completed GDS run (tool-reported).
- **In progress:** standard-RVV host bring-up (Ara RTL in Chipyard; multiply-
  to-reduction isolation), packed-KV/on-the-fly unpack experiments,
  slew/antenna/timing cleanup, and real RISC-V board benchmarks (llama.cpp)
  for measured tok/s/W.
- **Planned:** DDR controller on the FPGA board, FPGA/peripheral end-to-end
  demo, and a small silicon test macro path; production silicon schedule is
  TBD pending measured board and macro-signoff results.

## Mapping to RISC-V (Non-Obvious Aspects)

The architecture-independent concept mapped to RISC-V is local-first edge
inference as a bandwidth-managed co-design problem. Non-obvious RISC-V
aspects include:

- Using RVV's vector-length agnosticism (vsetvl/vsetivli) to keep kernels
  portable across RISC-V vector implementations and small vector register
  files - validated functionally on Spike across VLENs, with RTL bring-up in
  progress on Ara.
- A lightweight RISC-V control-plane/accelerator contract via MMIO
  descriptors and completion interrupts (avoiding hot-path polling), with
  room for custom CSRs where appropriate - IRQ delivery verified end-to-end
  in the SoC and through a Linux UIO client in Renode.
- RISC-V privilege/PMP isolation for separating runtime, model/weight
  memory, and application memory without requiring heavy hypervisor
  machinery - and the isolation toolbox (ePMP/SPMP, Worlds) as the path for
  future mixed-criticality deployments.
- RVV memory-model/DMA considerations for streaming weights and KV cache
  coherently between CPU-visible memory and accelerator scratchpad - our
  measurements show where a fence is insufficient and where L2 probing or an
  uncached window is required, and we keep an explicit ownership protocol.
- Profile anchoring: RVA23S64 as the host target (Ubuntu 26.04 baseline),
  audited per extension, so local-first fleet software does not inherit
  vendor-specific ISA fragmentation.
- Local-first sync semantics on constrained RISC-V nodes: compute locally,
  replicate small state eventually, and tolerate intermittent connectivity.

## Key Conclusions

RVV plus a tiny memory-first accelerator can deliver practical edge
inference on small RISC-V systems when the design prioritizes sustained
bandwidth and bytes-per-token over peak compute. The main result so far is
that simple co-design (DMA double-buffering, tiling, quantized/KV-aware
layout) moves utilization near roofline in simulation, the SoC-level costs
are now measured rather than assumed, and OpenLane confirms the macro is
physically realizable at proof scale. The key open questions are: (1) how
much real-board tok/s/W matches the analytical model on current RISC-V
platforms, (2) how much additional gain packed/on-the-fly KV and weight
decompression provides at long context, and (3) which accelerator control/
CSR interfaces should be standardized to avoid RISC-V runtime fragmentation.
