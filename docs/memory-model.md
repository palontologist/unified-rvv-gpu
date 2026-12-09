# Memory model (v0.1)

Status: Phase 0 deliverable for the unified CPU/GPU SoC. Describes the memory
contract the runtime, drivers, RTL accelerators and tests share. It is
implementation-oriented, not a formal ISA memory model.

Reference implementations: `examples/rtl/` (RTL snapshot), `sim/` (Chipyard,
Verilator, Renode harnesses), `docs/accelerator-mmio-abi.md` (control plane).

## 1. Address spaces

| Space | Access | Reference platform |
| --- | --- | --- |
| DRAM | CPU + DMA masters | 0x80000000 base (Chipyard `DecodeKvRocketConfig`, Renode `riscv_virt`, StarFive JH7100) |
| MMIO (accelerator) | CPU only | Platform-defined; `decode_kv` at 0x7000 in the Chipyard reference peripheral |
| MMIO (UART etc.) | CPU only | e.g. 0x10000000 (Renode virt), 0x10020000 (Chipyard UART) |
| Scratchpad (SPAD) | DMA + accelerator | On-chip, 4096 x 128-bit words; not CPU-addressable in current RTL |
| GPU private memories | GPU core | Program/data RAM, L1 cache (`l1_cache.sv`) |

Goal: one physical address space. CPU and accelerator point at the same
buffers; "device-local" memory is a performance distinction, not a copy
barrier. The SPAD is the current exception (DMA-only staging).

## 2. Coherency and ordering

Current DMA clients are **non-coherent** bus masters. Rules for buffers shared
with an accelerator:

1. **Preferred**: place shared buffers in uncached/IO memory, or use a
   coherent port when the SoC provides one (not available today).
2. Otherwise the software must perform explicit cache maintenance
   (flush/invalidate) around handoff. A `fence` orders accesses but does not
   clean dirty L1 lines.
3. The MMIO control plane is strongly ordered enough for command submission,
   but MMIO writes are posted: never assume a read back of a side-effect
   register means the write completed. Poll the documented status/done bits.

Verification note: the decode-kv tests handed a cached buffer to the DMA after
a `fence` and observed correct data on `DecodeKvRocketConfig`. That is an
observation on one configuration, not a guarantee - treat buffers as
non-coherent unless the platform proves otherwise.

DMA completion in tests is detected with a **byte-count delta** plus the done
bit; the done bit alone can be stale from the previous descriptor.

## 3. Alignment and granularity

- DMA beats: 128-bit (16 bytes). Source addresses 16-byte aligned are
  recommended; strides are in beats.
- Scratchpad: 128-bit words.
- INT4 weights: 8 nibbles per 32-bit word.
- INT8 activations: 8 lanes per 64-bit register (`Cat(hi, lo)`).

## 4. Buffer formats (v0.1)

- **Framebuffer**: 32-bit base + byte stride; RGBA8888 (RGB888 via `FB_CFG`).
- **KV cache**: paged, 16 tokens per page, head-major within a page,
  INT8 (1 B) or FP16 (2 B) per element, `HEAD_DIM` elements per head.
  Address formula (`kv_pager.sv`):
  `addr = page_table[token / 16] + base + ((head * 16 + token % 16) * HEAD_DIM * elem_bytes)`,
  `bytes = HEAD_DIM * elem_bytes`, `base` is K or V base for the current request.
- **Weights**: INT4 packed; GEMM tile consumes 8 lanes per beat.
- **Scale**: Q8 signed fixed point (`(dot * scale) >> 8`).
- **Attention**: Q/K elements are signed 16-bit; accumulator 32-bit.

## 5. Register discipline

- All MMIO registers 32-bit little-endian.
- `IRQ_STATUS` is write-1-to-clear; `STATUS`/`ID`/counters are read-only.
- One command producer at a time per register block (no atomics in v0.1).
- Command registers that self-clear (start/valid pulses) must not be written
  again until the previous command has completed or its status is consumed.

## 6. Open questions

- Hardware coherence vs software cache maintenance for accelerator buffers.
- Unified vs device-local memory for the LPDDR platform.
- IOMMU/SMMU presence (none today) and DMA address-width limits.
- Cacheable vs uncached mapping policy per buffer class.

## 7. What has since been demonstrated

The shared-buffer contract now has a passing test against real RTL:
`test/test_graphics_shared_fb.py` pre-fills a sentinel in a memory model,
launches a draw, and confirms the accelerator's pixels land at
`FB_BASE + y*FB_STRIDE + x*4` where the CPU side can read them - 661 pixels,
`FB_WRITES` equal to the memory's observed write count, zero out-of-range
fragments, zero error responses, full-word strobes only, and no duplicate
pixels (distinct pixels written == write count).

What that does **not** cover, and where the questions above still bite:

- Confirmed **in the SoC, with a real caching CPU**, by `docs/coherence-experiment.md`:
  the accelerator draws 682 pixels, a cold CPU read returns them correctly, but
  after the CPU writes six pixels and a `fence`, the GPU rewrites those same six
  and the CPU **still reads its own values at all six**. Non-coherence is now a
  measurement, not an assumption. Practical rule for the driver: before the CPU
  reads memory an accelerator may have written, either map that buffer uncached or
  invalidate the lines. A driver that spin-reads a flag in memory to detect
  completion will hang or read stale data.
- Same experiment, second finding: with `nMSHRs = 0` on this core, CPU-side bulk
  reads of a device-written buffer cost ~1000 cycles per cold access. Readback
  verification, `glReadPixels`-style paths, and any software post-processing of
  GPU output pay that, and it will dominate frame timing long before GPU write
  bandwidth does.
- Completion is observed by polling. The `irq` output exists in RTL but no test
  asserts a CPU actually receives it, so the interrupt half of the handoff is
  still unproven.
- Scan-out still reads the internal framebuffer model rather than the shared
  DRAM buffer, so there are currently two copies of the image on the display
  path - the exact thing the unified design argues against.
- Write path is one outstanding, un-burstified 32-bit write. Fine for 640x480
  (needs ~0.15 B/cycle); it is not the path to any bandwidth target.
