# Capability matrix (v0.1)

Phase 0 deliverable: what the unified CPU/GPU design *claims*, what actually
exists, and the evidence for each entry. Nothing here is silicon-measured.

Status legend: **Spec** (documented only) - **RTL** (implemented in
`examples/rtl`) - **Verified** (simulation: Chipyard/Verilator, block
harness, Renode) - **Macro** (ASIC proof macro, not signoff).

## Compute / vector

| Capability | v0.1 target | Status | Evidence |
| --- | --- | --- | --- |
| RVV 1.0 (functional, Spike) | VLEN 128..4096, SEW 8/16/32, LMUL 1..8 | Verified (functional) | `docs/ara-rvv-spike.md`: same ELF PASS at VLEN 64/256/512 (`vadd`, dot), scalar-recomputed; bare-metal Spike only — no RTL, no Linux |
| RVV 1.0 (RTL host, Ara/CVA6) | VLEN 128..4096 target | Partial (RTL runs) | Builds with `sim/chipyard/ara-local-fixes.patch` (Verilator DFG fix); `vadd` PASS on RTL at VLEN=4096; `vmul`, `vmacc`, `vredsum` each PASS alone, mul->reduce path under investigation (see `docs/ara-rvv-spike.md`) |
| Simple-V dynamic vectorization | optional | Spec | same |
| Unified register file (scalar + vector) | 32 vector regs | Spec | - |
| Vector ALU | element-wise int ops | RTL | `examples/rtl/vec_alu.sv`, `vreg.sv` |
| INT8 dot-product MACs | 8 lanes/tile | Verified | `gemm_tile_int4.sv`, GEMM acc checks in `sim/` |
| INT4 weights | 8 per 32-bit word | Verified | same |
| Q8 scale | `(dot * scale) >> 8` | Verified | same |
| FP16 KV elements | 2 B/elem | Verified | KV sweep (`HEAD_DIM * 2` bytes) |
| Attention dot | signed 16-bit Q/K, 32-bit acc | Verified | `attention_decode.sv`, ATTN checks |

## Graphics

| Capability | v0.1 target | Status | Evidence |
| --- | --- | --- | --- |
| Triangle rasterizer | 16.16 fixed point | RTL | `rasterizer.sv` (Renode ABI model PASS) |
| Texture unit | nearest/bilinear | RTL | `texture_unit.sv` |
| Framebuffer IF | RGBA8888, stride | RTL | `framebuffer_if.sv` |
| AXI4-Lite accel wrapper | reg map + IRQ + reset | Verified (sim) | `test/test_graphics_accel_axi.py` PASS (tiny-gpu) |
| **Shared-memory framebuffer** | GPU writes RGBA to CPU-addressable DRAM | **Verified (sim)** | `test/test_graphics_shared_fb.py`: CPU pre-fills sentinel, GPU renders 661 px to `FB_BASE`, CPU reads back + CRC32 `0x0b613437`; `FB_WRITES` matched the memory model, 0 drops, 0 bus errors, no duplicate pixels |
| HDMI scanout | 640x480@60 RGB888 | RTL (FPGA top) | `fpga/top_artix7.sv`, XDC pins |
| Scanout reader (single-copy) | Sequential TL Gets from FB base+stride, count+checksum | **Verified (sim, SoC)** | `graphics_scanout_test.c` PASS on GraphicsRocketConfig + GraphicsUncachedRocketConfig (2026-12-16): CPU-pattern row and graphics bbox checksums match direct reads |
| Programmable shaders | RVV vector path | Spec | - |

## Memory / bandwidth

| Capability | v0.1 target | Status | Evidence |
| --- | --- | --- | --- |
| DMA engine | linear/strided, 128-bit beats | Verified | `dma_engine.sv`; 100-beat stress, max in-flight 32 |
| Double-buffered SPAD | 2 x 4096 x 128-bit | RTL | `scratchpad.sv`, `desc_buf_sel` |
| Paged KV address generator | 16 tokens/page, 256 entries | Verified | `kv_pager.sv`, KV sweep |
| Unified DRAM (CPU + DMA) | single address space | Verified (sim) | `sim/chipyard`, `sim/renode` |
| LPDDR5/5X bandwidth profiles | SKU A/B/C = 68/102/136 GB/s | Spec (modeled) | `docs/edge-llm-decode-spec.md`, `bandwidth-playbook.md` |
| Submission-path latency | ~70 cyc/job, 107 cyc round trip | Verified (sim) | `docs/submission-perf-baseline.md` |
| Scalar CPU baseline (same harness) | matadd 8,216 cyc; matmul 11.50 cyc/MAC; dp4a 20.63 cyc/MAC; gemv 18.91 cyc/MAC, all verified | Verified (sim) | `docs/scalar-baseline.md` |
| SoC-level DMA throughput | steady-state bytes/cycle | **Verified**: 2.02 cyc per 16 B beat = 7.92 B/cyc at driver depth 16 (6.02 at depth 1); floor is 2 cyc/beat from 8 B TL beats | `docs/submission-perf-baseline.md` (2026-12-15 update); multi-outstanding wrapper, integrity PASS at depth 32 |
| Coherent accelerator port | hardware coherence | **Verified (sim, SoC) on both placements** | Strict all-probe Variant A = 1011 (fresh) on DRAM (L2 probing) and uncached window (PMA bypass) after rasterizer-redraw + beat-alignment fixes; MMIO readback window verified both (16930). Earlier 1012 verdict was a redraw artifact. See `docs/coherence-experiment.md` correction |
| CPU readback of device memory | usable verification path | Slow: ~1000 cycles per cold access (`nMSHRs = 0` in this core) | same |

## Control plane / software

| Capability | v0.1 target | Status | Evidence |
| --- | --- | --- | --- |
| MMIO ABI | versioned 32-bit register block | Verified | `accelerator-mmio-abi.md`; Renode model PASS |
| IRQ | one completion/error line | **Verified (sim, SoC)** | `graphics_irq_test.c` on GraphicsRocketConfig: pin -> PLIC src2 -> MEI trap -> claim -> W1C pin-drop, exit 258 (2026-12-15) |
| Bare-metal tests | MMIO + DMA + GEMM + KV + ATTN | Verified | `sim/chipyard`, `sim/verilator`, `sim/renode` |
| Linux UIO driver | see `linux-driver-prototype.md` | Verified (Renode guest) | `docs/linux-uio-renode.md`: PID-1 `/uio_hello /dev/uio0` mmap + START + PLIC IRQ + ack, `RESULT: PASS` (2026-12-16); real-hardware run pending |
| Runtime scaffold | Device/Buffer/Kernel | RTL-independent | `tinygpu/` |
| ASIC flow | Sky130 proof macro | Macro | `docs/openlane-macro-results.md`: clean 30 ns, borderline 25 ns, fail 20 ns |

## Decode workload reference (model estimates, not measured)

From `docs/edge-llm-decode-spec.md` / repo README: 1.5B-7B INT4, 2k/8k ctx,
KV INT8 option; 7B INT4 @ 2k on SKU B ~= 23.8 tok/s (42 ms/token) with a 9.3%
roofline gap. Treat these as models until measured on the FPGA board.

## Profile presets

| Profile | VLEN | Dtypes | Memory | Use |
| --- | --- | --- | --- | --- |
| Edge-A | 128 | INT4/INT8/FP16 | LPDDR5 68 GB/s | decode, small graphics |
| Edge-B | 256 | + FP32 | LPDDR5X 102 GB/s | default dev board |
| Mobile-C | 512+ | + FP32 | LPDDR5X 136 GB/s | later platform |

## RVA23S64 profile checklist (reference audit, 2026-12-16)

Tier 2 target decomposition against the ratified RVA23 profile
(`riscv-profiles`, RVA23U64 + RVA23S64 mandatory sets). KMH-V2 column
audited from its `ISAExtensions` string (`Parameters.scala`,
`kunminghu-v2` branch): every RVA23U64/S64 mandatory extension *name*
is listed (with B expanded to Zba/Zbb/Zbs) — listing is not compliance
verification (memory-model properties, Zkt timing, etc. still need
audit/testing). K3 column per Xu/Jenkins, RISC-V Summit Europe 2026
(100% mandatory coverage claim, `rva23u64` in hwprobe on X100).

| Extension group | Rocket (sim host today) | Ara + CVA6 (interim target) | KMH-V2 (reference) | K3/X100 (silicon ref) |
| --- | --- | --- | --- | --- |
| Base U: M A F D C, Zicsr, Zicntr | march-nominal* | yes (target) | lists | yes (profile) |
| RVA22 adds: B (Zba/Zbb/Zbs), Zicbom/Zicbop/Zicboz, Zic64b, Zfhmin, Zkt, Zihpm, memory props (Ziccif/Ziccrse/Ziccamoa/Zicclsm, Za64rs) | absent in docs | unaudited — audit on integration | lists | yes (profile) |
| RVA23 adds: V, Zvfhmin, Zvbb, Zvkt, Zicond, Zcb, Zcmop/Zimop, Zfa, Zawrs, Zihintntl, Supm | no V | V planned; rest unaudited | lists (VLEN=128) | yes (`rva23u64` hwprobe) |
| S64: Sv39, Svade, Svbare, Ss1p13, Sstvecd/stvala, Ssccptr, Sscounterenw, Sscofpmf, Svpbmt, Svinval, Svnapot, Sstc, Ssnpm, Ssu64xl, Sha | unaudited (Chipyard MMU config; profile properties not audited) | unaudited (CVA6 Sv39 target) | lists | yes (S64, Supm split per talk) |
| VLEN | — (no V) | 4096 (config) | 128 | not stated in talk |

\* march-nominal = the `-march` string claims it; the elaborated
hardware config has not been profile-audited. XLEN=64 throughout.

## Known gaps

- **Shared-memory framebuffer verified at two levels.** Block level, against an
  AXI4-Lite memory model in cocotb: CPU pre-fills a sentinel, GPU renders 661 px
  to `FB_BASE`, CPU reads it back and CRCs it (`FB_WRITES` == model writes, CRC32
  `0x0b613437`, 0 drops, 0 bus errors). SoC level, against a real caching Rocket
  core: 682 pixel writes reach L2 and a cold CPU read sees them
  (`docs/coherence-experiment.md`). The open question is no longer whether
  addressing works but coherence - see the row above.
- The graphics block is not yet integrated into the Chipyard SoC; only
  `decode_kv` is. No bandwidth measurement exists for graphics writeback.
- No unified RVV core RTL yet (the central gap).
- No coherent accelerator port; buffers rely on software maintenance.
- IRQ path verified end-to-end in the SoC test flow (PLIC trap + claim + W1C, exit 258); Linux UIO IRQ path PASSes in the Renode guest (`docs/linux-uio-renode.md`), real-hardware IRQ handling still pending.
- ASIC work is a macro proof, not a packaged chip.
- **SoC DMA is port-width bound**: multi-outstanding delivery is fixed and
  integrity-verified (2.02 cycles/16 B beat at driver depth 16, vs 6.02 at
  depth 1), but the floor is 2 cycles/beat from 8 B TL beats, so the
  block-level 87.95% utilization still does not transfer. Wider beats/bursts
  needed before any LPDDR bandwidth claim is defensible
  (`docs/submission-perf-baseline.md`, 2026-12-15 update).
- **Harness UART is silent unless configured correctly** (testchipip SimUART:
  `txen` resets 0, and `div` must be 4344 because the adapter decodes at 868 on a
  100 MHz clock while the SoC runs at 500 MHz). Bring-up tests in
  `decode-kv-verification-results.md` are evidenced by exit codes, not by the
  progress text they print. Fixed and verified in
  `docs/submission-perf-baseline.md`; throughput stays 115200 baud.
