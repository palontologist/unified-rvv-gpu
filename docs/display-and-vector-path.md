# Display and vector path (v0.1)

Status: design note (Phase 1-2). Companion to `memory-model.md`,
`capability-matrix.md`, `memory-coordination-engine.md`,
`mobile-soc-roadmap.md`, and the measured baselines.

## 1. Why a GPU is needed when the screen is already there

The screen is a consumer; the GPU is a content factory. Scan-out is cheap:

| Target | Pixels/s | Frame RGBA | Scan-out BW (with blanking) |
| --- | ---: | ---: | ---: |
| 1080p60 (1920x1080) | 124 M | 8.3 MB | ~0.6 GB/s |
| 1440p60 (2560x1440) | 221 M | 14.7 MB | ~1.0 GB/s |
| 1440p144 | 531 M | 14.7 MB | ~2.4 GB/s |

A display controller with one or two DRAM ports covers scan-out at any of
these. What is expensive is *producing* the pixels: shading, texturing,
blending, UI composition, video and ML. Every modern SoC therefore has a
display controller *plus* a GPU: the controller scans out, the GPU fills.

Pixel clock notes for the FPGA path: 640x480@60 is 25.175 MHz (current),
1080p is 148.5 MHz, 1440p is ~241 MHz. Parallel RGB/HDMI 1.4 at 1440p on an
Artix-7-2 is a real timing-closure question, not a given.

## 2. What the unified instruction base needs

RVV is the right base: one ISA where the scalar pipeline runs the OS and the
vector pipeline runs data-parallel work. To be a *good* GPU-ish base it needs:

1. **Wide multi-lane datapath**: VLEN 512-1024, 8-16 lanes, split vector
   register file. Reference RTL today: 128-bit, 8 lanes, 16 registers.
2. **Vector memory done properly**: unit-stride, strided and indexed
   (gather/scatter) loads, high MSHR count, multiple outstanding requests,
   wide beats. Measured evidence: one 128-bit response port caps at
   15.95 B/cycle; the SoC wrapper path is 6.02 cyc/beat single-outstanding.
3. **Divergence machinery**: masks, `vmerge`, `vcompress` - RVV's answer to
   warp divergence.
4. **Pixel/tensor math**: saturating fixed-point, rounding shifts (`vnclip`),
   widening multiplies, FP16 (`Zvfh`), INT8/INT4 dot-product extensions
   (commercial RVV chips, e.g. SpacemiT's matrix unit, show the value).
5. **Latency hiding**: multiple vector contexts / VT-style virtual processor
   threads (SCALE lineage) or decoupled access-execute.
6. **Coherent accelerator port**: the graphics coherency experiment measured
   that shared memory works but coherence does not. A unified core needs
   accelerator masters inside the coherence domain.

## 3. Fill-rate budget

Fill = pixels x overdraw x shader cost. At 1440p60 with 4x overdraw and a
simple shader, ~0.9 Gpix/s is needed; 8 RVV lanes at 1 GHz give ~8 G simple
ops/s, so a few dozen ops/pixel is plausible. 2D/UI is comfortable; heavy 3D
is not the target. The limits are memory bandwidth for textures/overdraw and
latency hiding, not raw ALU.

## 4. Milestones

| # | Milestone | Acceptance | Blockers |
| --- | --- | --- | --- |
| D1 | Scan-out reads the shared DRAM framebuffer (single copy) | CPU-written pixel appears in the scanout stream without a second framebuffer | **Sim-verified 2026-12-16** (`graphics_scanout_test.c` PASS both configs: CPU-pattern row + graphics bbox checksums match direct reads). FPGA DDR controller + HDMI timing still pending (board) |
| D2 | Display controller at 1080p | stable output at 148.5 MHz pixel clock | timing closure on Artix-7-2 |
| D3 | Coherent accelerator master | CPU reads fresh GPU pixels without maintenance | RVV host with extensible hierarchy |
| D4 | RVV pixel kernels | triangle fill + flat shading in RVV, measured | wide RVV host |
| D5 | Fixed-function assist | rasterizer/texture/ROP behind MMIO, vector shaders around it | D1-D4 |
| D6 | Benchmarks | triangle rate, fill rate, glmark2-style 1080p, power | D5 |

## 5. What we already know (measured, not modeled)

- Shared framebuffer works; CPU L1 is not coherent with accelerator writes
  (warm case returns sentinel). Driver must map shared buffers uncached or
  invalidate before reading.
- CPU readback is a frame-time cost: `nMSHRs = 0` serializes cold loads at
  ~1000 cycles each on the current Rocket config.
- DMA bandwidth is port-width bound (15.95 B/cycle/port), not depth bound.
- Submission cost is flat (~70 cycles/job), so command-buffer submission is
  cheap relative to data movement.

## 6. Non-goals

- Flagship 3D GPU performance, ray tracing, or Vulkan conformance.
- 4K/8K display on the current FPGA.
- Hardware coherence as an assumption (it must be designed and measured).
