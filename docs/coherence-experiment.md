# CPU/GPU cache coherency experiment

Status: **designed and instrumented; results pending the Chipyard build.**

Source: `sim/chipyard/GraphicsPeripheral.scala`,
`sim/chipyard/chipyard.config.GraphicsRocketConfig.scala`,
`sim/chipyard/graphics_shared_fb_test.c`. Build:

```bash
make -C <chipyard>/sims/verilator CONFIG=chipyard.GraphicsRocketConfig
make gfx-run
```

## Why this exists

`test/test_graphics_shared_fb.py` proved the accelerator writes to a shared
address range, but the "CPU" in that test was a Python dictionary. It could not
answer the question that actually decides the unified-memory claim: **when the GPU
writes DRAM, does a CPU reading the same address see the new data, or a stale line
sitting in its own L1?** `docs/memory-model.md` asserts non-coherence as an
assumption; this test turns that assumption into a measurement.

## Integration

`GraphicsRocketConfig` = Rocket RV64GC + `graphics_accel_axi` (this repo's RTL,
blackboxed) at MMIO `0x8000`, alongside the existing `decode_kv` peripheral.

Because the accelerator speaks AXI4-Lite on both sides, the wrapper provides:

- **Control (CPU -> block):** a register-serialized AXI4-Lite master. Software
  writes `AWADDR/WDATA/WSTRB`, sets `CTRL[0]`, then polls `STATUS[0]` (done) and
  `STATUS[2]` (bus error). Reads go through `ARADDR` + `CTRL[1]` and land in
  `RDATA`. Deliberately simple: the point is correctness of the memory path, not
  MMIO throughput.
- **Pixels (block -> memory):** an AXI4-Lite slave converted into one
  `PutFullData` of 4 bytes on a TL client coupled to **SBUS**, so writes traverse
  the same L2 the CPU's misses go to. One write in flight.

## The two variants

| Variant | Sequence | What it proves |
|---|---|---|
| **B (cold)** | draw -> CPU reads framebuffer | Write path lands in memory the CPU can reach. Every read misses L1, so this is the *optimistic* case and must pass. |
| **A (warm)** | CPU fills all 4096 words (16 KiB) with `0xDEADBEEF` (dirtying L1) -> `fence` -> draw -> CPU re-reads | Whether the CPU sees GPU-written data or its own stale lines. `fence` orders accesses; it does **not** evict or invalidate, which is exactly the gap the doc describes. |

Reported per variant: `draw()` return code, count of pixels equal to the drawn
colour, count still equal to the sentinel (A only), accelerator `PIXEL_COUNT`,
and a CRC32 of the whole 16 KiB region read back by the CPU.

## Expected outcomes and what each would mean

1. **B correct, A stale (sentinel survives)** - the predicted result: the
   hardware is non-coherent, and a driver must perform explicit cache
   maintenance (or map shared buffers uncached) before the unified-memory story
   works from Linux. This is the case that turns a design assumption into a
   measured requirement, and it should be written into `memory-model.md` as a
   driver obligation.
2. **B correct, A correct** - the CPU's accesses happened to reach L2 (line
   evicted, or L1 too small to hold 16 KiB). Would mean the test does not
   discriminate, not that the hardware is coherent: Rocket's default L1D in this
   config is smaller than 16 KiB, so this outcome is plausible and would require
   shrinking the region under test to fit in L1 before drawing a conclusion.
3. **B incorrect** - the pixel path does not actually reach memory the CPU can
   read; integration bug, and nothing else here is meaningful until fixed.

Outcome 2 is the trap to watch for: a passing A test could be a cache-size
accident rather than coherence. Checked against the config **before** running:
`WithNHugeCores` sets `dcache = DCacheParams(nSets = 64, nWays = 8,
blockBytes = CacheBlockBytes)`, and `CacheBlockBytes` defaults to 64, giving an
L1D of **32 KiB**. The region under test is 64x64 RGBA = **16 KiB**, so it fits
with room to spare and all sentinel lines can stay resident. Variant A therefore
*can* demonstrate real staleness rather than an eviction coincidence.

Same lookup produced a second number relevant to the decode path: the huge core
uses `nMSHRs = 0`, so the L1D has no miss-status holding registers and CPU-side
loads serialize aggressively. That is worth remembering next to the
bandwidth-delay-product table in `submission-perf-baseline.md`.

## Correction: the bridge was not the bottleneck

An earlier version of this document claimed a register access through the
serialized bridge costs "thousands of cycles", roughly 100x worse than
`decode_kv`'s native TL register map, based on how long these runs took. **That
was wrong, and the measurement above refutes it:** stages 1-3 include the ID
read, a version read, ten configuration writes *and a full 682-pixel draw*, and
complete in 7 seconds of wall time. The bridge is fine.

The cost was the CPU's own cold memory accesses (~1000 cycles each, from
`nMSHRs = 0`), which the test made thousands of. Attributing that to the bridge
was an inference from wall-clock behaviour I had not decomposed - exactly the
mistake the stage limiter exists to prevent.

Remaining, smaller conclusion about the bridge: it is serialized (one
transaction in flight, several MMIO accesses each), so it is fine for control and
would not suit a high-rate MMIO programming path. `decode_kv`'s native register
map remains the better pattern.

## Results

**Measured non-coherence confirmed.** `exit = 1012`, wall time 7 s.

| Variant | Result | Meaning |
|---|---|---|
| **B (cold)** | state 1 | After the GPU draws, a CPU read of the same addresses returns the **drawn colour**. Pixels genuinely reach memory the CPU can read, through L2. |
| **A (warm)** | state 2 | CPU writes a sentinel to six pixels, `fence`, GPU rewrites those same pixels, CPU reads back **the sentinel at all six**. The accelerator's data never became visible. |

Phase costs (measured with `-DSTAGE=n`):

| Phase | Wall | Note |
|---|---|---|
| Bridge ID + version read | 6 s | includes SoC boot |
| + 10 configuration writes | 7 s | serialized bridge transactions are cheap |
| + **first draw (682 pixel writes)** | 7 s | ~5k cycles; ~8 cycles/pixel end to end |
| + 1600-word bulk scan | **>300 s** | ~1000 cycles per cold load |
| + 1600-word bulk prefill | **>300 s** | same cause |

The bulk memory phases were replaced with 6 probe addresses. The reason is a
property of this core, not of the accelerator: `WithNHugeCores` builds the L1D
with **`nMSHRs = 0`**, so cold loads and stores serialize at full L2/DRAM latency
instead of overlapping. Any CPU-side framebuffer readback path - a driver
verifying a render, a readback benchmark, a GL `glReadPixels` - will be dominated
by that, not by the GPU.

**The confound that had to be excluded first.** An earlier run reported 1012 on
the same shape, but its counters read `req682 a682 d682 px682` *after both
draws* - a total, not a per-draw count - which is consistent with the second draw
having written nothing. A sentinel that survives because nobody rewrote it is not
evidence of staleness. The test now snapshots `G_CNT_REQ` before variant A and
refuses to report a verdict (returning `1090+state`) if the counter did not
advance. The passing run satisfied that check, so the GPU demonstrably rewrote
those pixels while the CPU continued to see its own stale lines.

## What this means for the architecture

1. **`memory-model.md`'s "non-coherent, software must do cache maintenance" is now
   a measurement, not an assumption.** A `fence` orders accesses; it does not
   evict dirty lines, and there is no hardware snoop of the CPU's L1 from the
   device path.
2. **The driver gains a hard obligation.** Before any CPU read of accelerator-
   written memory, lines must be invalidated or the buffer must be mapped
   uncached. For a framebuffer that means either uncached reads (slow, but the
   only correct default) or a coherent port. This belongs in
   `linux-driver-prototype.md` before UIO code is written, because a driver that
   polls the framebuffer for completion will silently read stale data.
3. **It strengthens the case for the unified-core direction, and defines what
   "unified" must mean.** Attaching an accelerator to an uncached bus window is
   not the same as sharing a cache-coherent address space. Any RVV core chosen as
   the host should be evaluated on whether its cache hierarchy can be extended to
   accelerator masters - otherwise every shared buffer pays a maintenance cost at
   exactly the point the design claims to eliminate copies.
4. **The earlier worry was misplaced.** Neither the draw (682 pixel writes in
   ~5k cycles) nor the bridge dominated the runtime; the CPU's own cold accesses
   did. The accelerator's single-outstanding write path is adequate for the
   block-level frame budget measured in cocotb.

## Reproduce

```bash
make gfx-run                                   # exit 1012
# per-phase cost:
riscv64-none-elf-gcc -O2 -w -DSTAGE=3 ... graphics_shared_fb_test.c
```

## Broadcast-manager experiment (inconclusive)

`GraphicsBroadcastRocketConfig` replaces the L2 with TileLink's broadcast
coherence manager (`WithBroadcastManager`), testing whether the stale read is a
SiFive-L2 artifact: TileLink 1.9.3 requires an outer cache to probe inner
copies before acknowledging a device Put.

Result: the simulator builds and boots, but this test made no progress in 950 s
of wall time (only the UART banner; same test finishes in minutes against the
normal L2). So the broadcast hub is not a free coherence fix here - it either
deadlocks with the accelerator's TL client or is drastically slower.

Practical consequence: the uncached shared region + ownership protocol in
`linux-driver-prototype.md` section 7 remains the shipping design. Hardware
coherence stays a host-selection criterion (Ara/CVA6 already provide
invalidation ports; Rocket would need Zicbom or a maintenance device).

## Why it fails, and the fix options

Measured facts:
- Device writes reach L2/DRAM (variant B passes).
- A CPU L1 holding dirty lines keeps serving them after a fence (variant A,
  exit 1012).
- `fence.i` does **not** help: the same test with `fence.i` inserted after the
  fence still returns 1012. Rocket's DCache flush machinery is triggered by
  `M_FLUSH_ALL` from the frontend, and the frontend only forwards the flush to
  the D$ when it decides cached executable regions are untracked; the
  Zifencei spec does not require D$ invalidation, so this is not a reliable
  software trigger.

RTL reading:
- Rocket's DCache receives TileLink probes (`s1_probe`) and has a full
  line-flush/release path, but no CSR or external port triggers it.
- The SiFive inclusive L2 has probe-on-request logic
  (`MSHR.scala`, `s_pprobe` when `new_meta.hit && (new_needT || state ===
  TRUNK) && clients =/= 0`), yet inner copies survive a device Put in practice:
  the probe either does not fire for this client path or downgrades without
  invalidating. The L2 is the only coherence point; the L1 is not snooped.

Options, ranked:

| # | Approach | Effort | Verdict |
| --- | --- | --- | --- |
| 1 | One-directional sharing + MMIO completion (never CPU-read GPU-written DRAM) | design discipline | correct today |
| 2 | Uncached shared window (PMA plumbing + driver mapping) | days | correct, slow-but-acceptable given `nMSHRs=0` |
| 3 | Port Zicbom/CMO or add a maintenance CSR wired to the DCache flush port | days-weeks in a Rocket fork | only way to keep cached readback |
| 4 | L2 snoop/invalidate fix or ACE/CHI fabric | major RTL | not a research-project path |
| 5 | Unified core (GPU stores are LSU stores) | architecture direction | coherence by construction |

Recommendation: ship #2 for the platform, keep #5 as the research claim, and
treat "can the host's hierarchy be extended to accelerator masters?" as a
selection criterion for the RVV host (Ara/CVA6 already expose invalidation
ports).

## Update 2026-12-15: uncached window implemented — still stale (L2), IRQ delivered

**Option #2 implemented as an uncached device window.**
`GraphicsUncachedRocketConfig` adds a TLTestRAM framebuffer at
0x40000000 (16 KiB, `RegionType.UNCACHED`, behind `TLDelayer` +
fragmenter on SBUS); the test runs with `-DFB_ADDR=0x40000000u`.
Two wrapper bugs had to be fixed first, both invisible on the DRAM path:
TLTestRAM ties `a.ready` to `d.ready` combinationally, so the graphics
wrapper deadlocked (exit 304: AXI accepted, TL never issued) until it
asserted `tl.d.ready` while issuing and captures a same-cycle D beat;
a `TLDelayer` alone does not fix it (its ready path is combinational
too). DRAM-config regression after the wrapper fix: shared-fb still
1012, IRQ still passes (below).

**Result: still 1012.** Variant B fresh, Variant A stale — even though
the generated PMAChecker logic evaluates `cacheable = 0` for
0x40000000, sentinel stores drain fully before the draw (1M-cycle delay
inserted), and evicting the probed L1D sets (8 same-set DRAM reads per
probe line) does not change the verdict (3002 in the discriminator
build). The stale layer is therefore below L1 — the SiFive L2
allocates/tracks the window (or the device content itself is ordered
behind the CPU stores) — so **an uncached PMA window alone does not
fix coherence on Rocket + SiFive L2**. The driver obligations in
`linux-driver-prototype.md` section 7 (uncached mapping *plus*
ownership discipline, MMIO completion, never spin on shared memory)
remain necessary, and hardware coherence remains a host-selection
criterion (option #3/#5). Do not claim the uncached window as a
verified fix.

**Update later same day: through-L2 placement also stale.**
Moving the TLTestRAM from SBUS to MBUS (below the InclusiveCache, so
CPU *and* graphics traffic funnel through the L2 — the open486
"blitter through the bridge" pattern) still returns 1012. Timing probe
(`probe_cacheable.c`, 1000 reads of one address): FB window now
4,045 cycles ≈ DRAM L1-hit 4,043 (MMIO control 14,048; on SBUS the FB
was 9,459), confirming the InclusiveCache `managerFn` rewrite
(`regionType >= UNCACHED -> CACHED`, `supportsAcquireB = xfer` for all
downstream managers) makes the tile side treat the window as
cacheable and L1/L2 allocate it — yet graphics PutFulls through the
L2 still do not make CPU reads fresh (MSHR probe/merge handling for a
non-caching client's Put, or putbuffer/probeack merge ordering, does
not invalidate as required; not fully isolated). open486 avoids this
class entirely: its bridge L2 is write-through/no-allocate *over PC
RAM only* (framebuffer bit excluded from allocation), blitter writes
serialize through the same in-order FIFO, and the FB window is marked
uncached in L1 (`mt_uc`). The Rocket-side equivalents that remain:
(1) wrapper MMIO readback window (bypass CPU caches for readback —
decisive by construction), (2) InclusiveCache Put/probe debug
(waveform/counters, high cost), (3) Ara/CVA6 host with invalidation
filter. Recommendation stands: driver ownership protocol mandatory;
do not claim the uncached window or through-L2 placement as a fix.

**IRQ delivery verified end-to-end (was: polling only).**
`graphics_irq_test.c` on `GraphicsRocketConfig`: draw completes,
accelerator pin asserts, PLIC pending shows source 2, M-mode external
trap is taken, claim/complete succeeds, W1C drops the pin —
exit **258 (0x102)**. Two test bugs were found and fixed on the way:
the draw wait burned serialized bridge reads (now polls the mirrored
pin, same pattern as the shared-fb test), and the handler read
`mcause` into a `uint32_t`, truncating RV64 `0x800000000000000B` to
`0x0B` so it re-trapped forever without claiming. The trap path itself
was always working.

## Correction 2026-12-15 (later): Variant A was measuring a rasterizer redraw bug

Two further bugs were found while implementing the MMIO readback window,
and they invalidate the 1012-based conclusions above (retained for
history; superseded by this section):

1. **Rasterizer redraw bug (the big one).** `rasterizer.sv` never resets
   `cur_x/cur_y` between triangles. A second START without soft reset
   resumes the scan from the previous triangle's end position and emits
   only the first row (21 pixels) before exhausting — the six Variant A
   probes (rows 11–25) are never rewritten, so sentinel reads were
   expected regardless of coherence. Evidence: redraw write counts
   (21 without reset, 661 with soft reset, counters at wrapper 0x2C).
   Fix: initialize scan position from the bounding-box corner in
   `S_SETUP` (tiny-gpu `src/rasterizer.sv` + `examples/rtl/` snapshot).
2. **Wrapper beat-alignment bug.** The pixel latch passed AXI word data
   unshifted into the TileLink beat with a low-nibble mask, so words at
   byte offset 4 landed in the beat's lower half. Invisible against
   DRAM/L2 (which place by address), exposed by TLTestRAM odd-word
   probes reading uninitialized upper halves. Fix: shift data/mask by
   `awaddr[2]` into beat position (also fixed the same-cycle-D capture
   in the new readback FSM, mirroring the pixel path).

Also strengthened: `probe()` now requires **all six** probes to agree
(the earlier any-fresh rule let partial L1 eviction masquerade as
coherence; partial results now return 3).

**Corrected verdicts (strict all-probe, fixed RTL):**

| Placement | Variant A (direct CPU reads) | MMIO readback |
|---|---:|---:|
| DRAM (cached, through InclusiveCache) | **1011 fresh** (L2 probes invalidate dirty L1 lines on graphics Puts) | **16930** (mmask=63, dmask=63) |
| Uncached TLTestRAM window @0x40000000 (SBUS) | **1011 fresh** (PMA-uncacheable bypass) | **16930** |
| TLTestRAM on MBUS (through-L2) | superseded/confounded by redraw bug; not retested — SBUS window already works | - |

So on this hierarchy coherence holds in both shippable placements once
the block bugs are fixed. The driver ownership/completion protocol in
`linux-driver-prototype.md` section 7 remains prudent (and necessary
for hosts without an invalidation path for accelerator masters), but
it is no longer forced by measured incoherence here. The earlier
"stale layer is L2" and "through-L2 doesn't probe" conclusions above
are withdrawn: they were drawn from redraw-contaminated runs.
