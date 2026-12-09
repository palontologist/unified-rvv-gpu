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

## Cost of the serialized bridge (measured, not estimated)

The bridge works - variant B and the version read succeed - but it is slow in a
way that matters for driver design, not just for this test.

Observed: with poll budgets already cut to 40 (completion) and 200 (draw), the
full two-variant run needs roughly 8M cycles, which at this simulator's ~48 us of
simulated time per wall second is about 30 minutes of wall clock. The cost is not
the loops; it is that **one accelerator register access is about 4 wrapper MMIO
transactions plus up to 40 status polls**, and the test performs on the order of
a thousand of them.

Consequences worth writing down:

- A driver must not tunnel control through a register-serialized bridge. Real
  integration should put the block's AXI4-Lite slave natively on the bus (Chipyard
  `AXI4ToTL`, or a TL-native register map like `decode_kv` already uses, whose
  measured per-job overhead was ~57-78 cycles against this bridge's thousands).
- The ~13k-cycles-per-transaction figure makes any "many small MMIO draws" plan
  (per-triangle submission) untenable, and is a stronger argument for command
  buffers than the data-plane numbers were.
- Test design must assume MMIO is expensive: bound polls tightly, fail fast, and
  encode results in the exit code rather than UART (a 40-character UART line costs
  ~1.7M cycles to drain at 115200 baud).

## Results

Pending.
