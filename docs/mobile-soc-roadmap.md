# Mobile Unified CPU/GPU SoC Roadmap

This document turns the unified RVV CPU+GPU idea into a **realistic mobile-oriented prototype path**. It is intentionally scoped: **dev-board/FPGA prototype first, phone later**.

## Vision

A mobile-capable unified architecture:

- **Small RV64GCV application cores** for OS/control/userspace.
- **Wider RVV/vector tile or shared VPU** for graphics, image processing, and ML kernels.
- **Unified LPDDR memory** (single address space, no CPU↔GPU copy model).
- **Minimal fixed-function blocks** only where needed (display controller, video codec/ISP hooks, modem/security as platform blocks).
- **Linux/Android userspace** targeting RVV through LLVM/Mesa/runtime layers.

## Non-goals (initially)

- No production smartphone tapeout.
- No full modem/baseband implementation.
- No proprietary GPU driver compatibility.
- No claim of flagship mobile GPU performance.

## Phase 0 — Define the contract (now)

**Deliverables**
- [x] `docs/accelerator-mmio-abi.md`: MMIO register map, command descriptors, IRQ/reset, DMA rules.
- [x] `docs/memory-model.md`: unified vs device-local memory, cache/coherency expectations, pixel/buffer formats.
- [x] `docs/linux-driver-prototype.md`: UIO/DRM-KMS stub plan, userspace API, kernel module boundary.
- [x] Capability matrix: `docs/capability-matrix.md` (`VLEN`, supported dtypes (INT8/INT4/FP16/FP32), graphics ops, memory bandwidth targets).

**Reuse from existing repos**
- `tiny-gpu`: RTL blocks for rasterizer/texture/framebuffer/ROB/L1/vector ALU as reference/prototype IP.
- `unified-rvv-gpu/tinygpu`: `Device`/`Buffer`/`Kernel` runtime scaffold for sim/FPGA backends.

## Phase 1 — FPGA dev-board visualization MVP

**Target**: FPGA board with DDR/PSRAM, HDMI/DVI/LCD output, UART/JTAG, enough LUT/BRAM.

**MVP demo**
1. RV32IM/RV64 soft core or host CPU loads a kernel/command buffer.
2. Unified accelerator executes a simple graphics/compute task (triangle raster, texture sample, or vector add/matmul).
3. Output written to framebuffer and displayed over HDMI/LCD.
4. Same buffer is readable by CPU without explicit device copy (or with explicit copy only as fallback).

**Hardware tasks**
- [x] Wrap `rasterizer.sv`, `texture_unit.sv`, `framebuffer_if.sv` behind a standard bus (AXI-Lite control + AXI/TileLink memory). *(AXI4-Lite graphics wrapper `src/graphics_accel_axi.sv` verified in cocotb; TileLink MMIO peripheral exists for decode_kv.)*
- [x] Add MMIO control/status/IRQ registers. *(decode_kv control/status verified; graphics `IRQ_STATUS` W1C verified. The `irq` output pin itself is not asserted-checked in any test, and no interrupt is delivered to a CPU yet - polling only.)*
- [x] Add framebuffer DMA/master or shared-memory port. *(v2 wrapper streams pixels out an AXI4-Lite master at `FB_BASE + y*FB_STRIDE + x*4`; CPU/GPU shared-memory round trip verified in `test/test_graphics_shared_fb.py`. Single outstanding write, no bursts.)*
- [ ] Integrate display controller + DDR memory controller. *(HDMI parallel-RGB scanout RTL exists in the Artix-7 top; no DDR controller yet. Scan-out still reads the internal framebuffer model, not the shared DRAM buffer.)*

**Software tasks**
- [x] Bare-metal test: write MMIO, launch draw, poll IRQ/done. *(decode_kv: MMIO + DMA + GEMM + KV + ATTN verified on Chipyard/Verilator, block harness and Renode; graphics ABI verified in Renode and now against the real RTL in cocotb.)*
- [ ] Linux UIO prototype: userspace submits command buffers.
- [ ] Benchmark: software render vs accelerator render.
- [x] Scalar CPU baseline for compute kernels (matadd/matmul/dp4a/gemv) on the Chipyard harness, best-of-3 `mcycle` with expected-vs-observed verification. *(`docs/scalar-baseline.md`; end-to-end accelerator runs of the identical kernels still pending.)*

## Phase 2 — Linux graphics/compute prototype

**Target**: dev board running Linux with a simple display stack.

**Deliverables**
- [ ] Kernel driver skeleton (UIO first, then DRM/KMS render node exploration).
- [ ] Userspace runtime binding to `tinygpu.Device` backend.
- [ ] Mesa/LLVM feasibility spike: map a small subset of kernels/shaders to RVV/vector ops.
- [ ] Camera/framebuffer demo: capture or synthetic frame -> vector kernel -> display.

**Key decisions**
- UIO vs DRM/KMS vs custom char device.
- Buffer sharing: dma-buf, GEM-like allocator, or simple contiguous buffers.
- Coherency model: software-managed cache flushes vs hardware coherency.

## Phase 3 — Mobile-form-factor dev platform

**Target**: tablet/dev-board class system (not phone).

**Requirements**
- LPDDR or equivalent unified memory.
- Display panel/touch, camera sensor, Wi-Fi, storage, battery/power management.
- Linux userspace; Android/AOSP evaluation after Linux path is stable.

**Deliverables**
- [ ] Power/thermal budget model.
- [ ] DVFS/power-gating plan for vector tile.
- [ ] Minimal fixed-function media/display block integration plan.
- [ ] AOSP/RISC-V compatibility experiment (only after Linux graphics path works).

## Phase 4 — Phone feasibility (long term)

Only after Phases 1-3 prove the architecture:

- Modem/RF integration and certification constraints.
- ISP/camera pipeline, audio, sensors, secure enclave.
- Production GPU-class graphics stack (Vulkan/OpenGL ES).
- Product power/thermal/EMI/form-factor validation.

## Suggested first 3 issues

1. **Write MMIO ABI spec** for a minimal graphics accelerator (`CTRL`, `STATUS`, `FB_BASE`, `FB_STRIDE`, `CMD_PTR`, `IRQ_ACK`).
2. **Create AXI-Lite wrapper** around `rasterizer.sv` + `framebuffer_if.sv` with a simulated memory model.
3. **Build a Linux UIO hello-world**: map MMIO, push one draw command, observe framebuffer output in simulation.

## Success criteria for MVP

- Deterministic render result in simulation and FPGA.
- CPU can submit work through a documented MMIO interface.
- Visible framebuffer output (HDMI/LCD/image dump).
- Measured speedup or power/bandwidth benefit over software-only path for at least one demo kernel.