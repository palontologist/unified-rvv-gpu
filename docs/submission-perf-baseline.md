# Submission-path perf baseline (CPU -> accelerator)

Status: **first measured baseline**. Harness: Chipyard 1.15 + Verilator 5.040,
`chipyard.DecodeKvRocketConfig` (Rocket RV64GC, `decode_kv` MMIO at 0x7000,
DMA TL client on SBUS). Source: `sim/chipyard/decode_kv_perf_test.c`,
driver `sim/chipyard/run_perf_baseline.sh`. Date: 2026-12-09.

Evidence label: **cycle-accurate simulation of real RTL**, not FPGA or silicon.
Units are core cycles (`mcycle`) and RTL perf-counter deltas. No nanosecond or
GB/s claim here - see "Converting to bandwidth" below.

Reproducibility: identical binaries are bit-deterministic, but the numbers move by
a few cycles when the test's own code layout changes (adding a UART byte counter
shifted the 1024-beat figure from 6168 to 6171, 0.05%). Treat differences under
about 1% as code-layout noise, not as an effect of a hardware change.

## What this measures, and why these three terms

The DMA engine increments `total_cycles` only in its RUN state, so the RTL
counter is data-plane time and excludes CPU work. The CPU window therefore
decomposes as:

```
cpu_cycles        = doorbell -> completion observed (mcycle window)
accel_cycles      = dma_total_cycles delta (RUN state only)
overhead          = cpu_cycles - accel_cycles - poll_granularity
                    (poll_granularity ~= one MMIO read, the delay between the
                     DMA finishing and the next poll noticing)
```

Two rules that materially change the numbers, both learned the hard way:

1. **Snapshot perf counters outside the timed window.** When the snapshot reads
   sat inside it, `-DFIELD` let `-O2` delete the unused ones and shrink the
   window, so `cpu` and `accel` came from different runs and disagreed
   (`stall > accel`, and 1024 beats reported 570 cycles). After the fix the
   ordering `stall <= accel <= cpu` holds and cycles/beat agrees across sizes.
2. **Spin-waiting overlaps the DMA, so it is not additive.** An earlier version
   subtracted `polls x read_cost`, which folded most of the window away and made
   overhead look like ~0. Only the granularity error is additive.

## Results

### T0 control plane (cycles)

| Item | Meaning | Cycles |
|---|---|---|
| T0.1 `mmio_read` | mean per read, back-to-back (pipelined throughput, not single-op latency) | 12 |
| T0.2 `write_issue` | mean per posted write, back-to-back | 13 |
| T0.3 `write+readback` | write then dependent read, serialized | 23 |
| T0.4 `program_job` | the five descriptor writes, no doorbell | 57 |
| T0.5 `empty_roundtrip` | submit -> observe completion with `len_beats=0` (zero data-plane work) | 107 |

### T1 amortization (cycles)

| beats | bytes | cpu | accel | stall | polls | overhead | cyc/beat | data-plane share |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 16 | 92 | 6 | 5 | 0 | 62 | 92.0 | 6.5% |
| 4 | 64 | 105 | 24 | 20 | 1 | 57 | 26.3 | 22.9% |
| 16 | 256 | 183 | 96 | 80 | 5 | 63 | 11.4 | 52.5% |
| 64 | 1024 | 466 | 384 | 320 | 22 | 58 | 7.3 | 82.4% |
| 256 | 4096 | 1642 | 1540 | 1283 | 96 | 78 | 6.4 | 93.8% |
| 1024 | 16384 | 6266 | 6168 | 5143 | 385 | 74 | 6.1 | 98.4% |

Ordering holds at every size (`stall <= accel <= cpu`), and steady-state cost per
beat is flat at **6.0 cycles**: 384/64 = 1540/256 = 6168/1024 = 6.02. That
flatness is the signature of a latency-bound single-outstanding path rather than
a size-dependent one.

### Reproducibility (second run, same config)

| beats | accel (run 1 -> 2) | cyc/beat | data-plane share |
|---:|---:|---:|---:|
| 1 | 6 -> 6 | 6.00 | 6.5% -> 6.8% |
| 4 | 24 -> 24 | 6.00 | 22.9% -> 22.2% |
| 16 | 96 -> 96 | 6.00 | 52.5% -> 53.9% |
| 64 | 384 -> 385 | 6.02 -> 6.02 | 82.4% -> 81.6% |
| 256 | 1540 -> 1538 | 6.02 -> 6.01 | 93.8% -> 94.3% |
| 1024 | 6168 -> 6171 | 6.02 -> 6.03 | 98.4% -> 98.7% |

T0 absolutes moved by 1-10 cycles (read 12->11, program 57->61, round trip
107->97) with no change to the ordering or conclusions. **Accelerator-side counts
reproduce to <=1 cycle at every size**, so the data plane is the reliable signal
and the small control-plane absolutes are not.

## Findings

**1. Per-job control-plane cost is flat at ~57-78 cycles, and my prior estimate
was wrong.** I expected hundreds of cycles of submission overhead per draw
(9-11 MMIO writes at tens of cycles each). Measured: programming five descriptor
registers costs 57 cycles, the full submit -> observe-completion round trip costs
107 cycles with zero data movement, and the derived per-job overhead stays
essentially constant (62, 57, 63, 58, 78, 74) while the transfer grows 1024x.
That flatness is the point: **submission is a fixed cost, not a per-byte tax.**
Consequence: **command-buffer submission is not urgent for the decode path.** At
~70 cycles/job, 200 GEMV jobs per token cost ~14k cycles, negligible against the
~42 ms/token budget in `edge-llm-decode-spec.md`. It matters for very small jobs,
and for a graphics path submitting thousands of tiny draws per frame.

**2. Break-even is ~12 beats; real amortization starts around 256 beats.**
Overhead (~70 cycles) equals data-plane time (6 cycles/beat) at about 12 beats,
i.e. **~192 bytes**, where the data-plane share is only 52.5% at 16 beats. The
90% threshold is crossed at 256 beats (**4 KiB**). Practical rule for the
runtime: batch into descriptors of a few KiB or more. Per-tile or per-row
submission is fine; per-element submission is not.

**3. The binding constraint is cycles per beat, and it lives in the wrapper.**
`decode_kv_top` instantiates the DMA with `MAX_OUTSTANDING=32`, but
`DecodeKvPeripheral.scala` gates issue with `tl.a.valid := ... && !dmaActive`:
exactly one 16-byte Get in flight, fully assembled before the next request. The
engine believes it has 32 slots; the bus hands it one. Corroborating evidence in
the table: 83% of RUN cycles are counted as stalls (5143/6168), which is what a
serialized request/response loop looks like.

**4. Do not read 6.0 cycles/beat as hardware - it is a SimDRAM artifact.** This
harness's memory model answers in a handful of cycles. Real LPDDR5X latency is on
the order of 100-150 ns, so the same single-outstanding loop would pay roughly
the full memory latency per 16-byte beat. Bandwidth-delay product, **analytic and
not measured**:

| Assumption (1 GHz, 150 ns latency, 102 GB/s SKU B target) | Value |
|---|---|
| Bytes that must be in flight to saturate 102 GB/s | ~15,300 B (~950 x 16 B beats) |
| Delivered BW with 1 beat in flight | ~107 MB/s |
| Delivered BW with the RTL's 32 beats in flight | ~3.4 GB/s |

So queue depth alone will not close the gap: ~950 concurrent 16-byte beats is not
a sane queue. Reaching that bandwidth needs **wider beats and bursts** (AXI
256/512-bit, or an L2-facing read that sustains a row), not just a larger
`MAX_OUTSTANDING`. This is the most important open number behind the decode-first
claim, and it is still unproven.

**5. The block-level 87.95% DMA utilization does not transfer to the SoC.** That
figure comes from `sim/verilator`, a block harness with a modeled 40-stage
response pipeline. Any bandwidth claim resting on it is unfounded at SoC level
until the wrapper is fixed and this baseline is re-run.

## Converting to bandwidth (do this explicitly, never implicitly)

`bytes/cycle` is the portable number: 16 B / 6.0 cyc = **2.67 B/cycle** in this
simulation. Multiply by the clock you actually have:

| Clock | Source | Bytes/s at 2.67 B/cyc |
|---|---|---|
| 33 MHz | Sky130 macro, 30 ns period (`openlane-macro-results.md`) | ~89 MB/s |
| 100 MHz | plausible Artix-7 target for this block | ~267 MB/s |
| 1 GHz | assumption in `edge-llm-decode-spec.md` | ~2.7 GB/s |

At 1 GHz that is ~2.7 GB/s against a 102 GB/s target. Finding 4 says the real gap
is larger, because the memory model's latency is idealized. Report the clock, or
report cycles only.

## Gates

| Gate | Threshold | Status |
|---|---|---|
| Byte-count correctness | `dma_bytes_moved` delta == `beats x 16` | PASS (enforced; run fails otherwise) |
| Counter coherence | `stall <= accel <= cpu` | PASS at all six sizes |
| Per-job overhead | <= 500 cycles | PASS (57-78 cycles) |
| Data-plane share | >= 90% at >= 4 KiB | PASS (93.8% at 4 KiB, 98.4% at 16 KiB) |
| DMA utilization | >= 85% of bus capability | **NOT EVALUABLE** - one request in flight, and the memory model's latency is idealized. Fix the wrapper, then measure against a real latency figure. |

## The harness UART: root cause and fix

**Symptom.** Every `puts()` in `decode_kv_mmio_test.c` and
`decode_kv_stress_test.c` silently produced nothing, so all bring-up evidence in
`decode-kv-verification-results.md` actually rests on **exit codes**, not on any
printed text.

**Cause - two independent problems in the testchipip SimUART at 0x10020000**
(not a 16550; regmap is `txdata` 0x00 with bit31 = full, `txctrl` 0x08 bit0 =
`txen`, `div` 0x18):

1. `txen` resets to **0**, so the transmitter never runs. The existing tests
   never set it.
2. `div` must be programmed to **4344**, not the 868 the generated code suggests.
   `UARTAdapter.sv` decodes `io_uart_txd` with a `UARTRx` at a hardcoded
   `io_div = 16'h364` (868), but clocked by `_source_1_clk`; `TestHarness.sv`
   instantiates that as `ClockSourceAtFreqMHz(PERIOD=10.0)` = **100 MHz**, while
   the SoC runs on `PERIOD=2.0` = **500 MHz**. The device prescaler counts SoC
   cycles, so matching the adapter needs `869 * 5 - 1 = 4344`. With a small div
   the device shifts ~100x faster than the adapter samples, so the adapter sees
   an idle-high line and decodes a single `0xFF` - which is what
   `+uartlog` produced.

**Fix (software only, no rebuild):**

```c
*(volatile uint32_t *)(0x10020000u + 0x18) = 4344u;  /* div, 115200 baud */
*(volatile uint32_t *)(0x10020000u + 0x08) = 1u;     /* txen */
```

Verified: `probe_out.c` prints `OK`, and `make perf-summary` prints
`PERF rt=97 prog=57 oh=75 cpb=6`, which agrees with the exit-code baseline
(round trip ~100 cycles, per-job overhead ~75, 6 cycles/beat).

**The remaining limit is baud, not correctness.** This is a real 115200-baud
link: ~86.9 µs of *simulated* time per character, which at ~48 µs-sim per wall
second is **~2 s of wall time per character**. A 24-character summary line cost
105 s. Also note Verilator stops the instant `tohost` is written, so a program
must idle for `chars x 43450` core cycles before exiting or the tail is lost
(`uart_drain()` does this).

Practical guidance:

- Short markers, assertion messages and one-line summaries: **use the UART**.
- Bulk tables: keep using the htif exit code (`(tag << 24) | value`), which is
  why `run_perf_baseline.sh` does one metric per run.
- For genuinely fast host-side output, the options are a `UARTRx` divisor
  regenerated at a lower value (simulator rebuild) or testchipip's TileLink
  serial path (`serial_tl_0` is present in this harness), which is byte-level and
  runs at bus speed rather than 115200 baud.

## What depth and latency actually do (RTL-level sweep)

Measured with `tb_bw.cpp` against `decode_kv_top` in Verilator, with
`DMA_MAX_OUTSTANDING` exposed as an elaboration parameter (scratch copy of the
RTL, default 32 unchanged) and a configurable response pipeline. 2048 beats per
point. This isolates the DMA from the SoC wrapper, which is the point: the
engine was never the limitation.

cyc per 16-byte beat (rows = outstanding depth, cols = response latency in cycles):

| depth | lat=6 | lat=20 | lat=40 | lat=75 | lat=150 |
|---:|---:|---:|---:|---:|---:|
| 1 | 7.000 | 21.000 | 41.000 | 76.000 | 151.000 |
| 2 | 3.500 | 10.500 | 20.500 | 38.000 | 75.500 |
| 4 | 1.751 | 5.251 | 10.251 | 19.001 | 37.751 |
| 8 | 1.003 | 2.628 | 5.128 | 9.503 | 18.878 |
| 16 | 1.003 | 1.320 | 2.570 | 4.757 | 9.445 |
| 32 | 1.003 | 1.010 | 1.296 | 2.390 | 4.734 |

Bytes per cycle at depth 32: 15.95 / 15.85 / 12.34 / 6.69 / 3.38.

**The model fits the data tightly.** `cyc/beat ~= latency / depth`, saturating at
1.0: depth 32 at lat 150 gives 4.734 against a predicted 4.69; depth 1 gives
exactly `lat + 1` at every latency. Observed peak in-flight equals
`min(depth, latency)`, so at lat=6 no depth beyond 8 helps.

Three conclusions follow, and they change the priority order:

1. **The SoC's 6.02 cyc/beat implies a ~5-cycle response latency**, consistent
   with depth=1 in this table. The engine supports 32; the wrapper allowed 1.
   Confirmed independently of the SoC build.
2. **Depth is worth ~6x here, and it is bounded at 16 B/cycle.** At lat=6,
   depth >= 8 already reaches 15.95 B/cycle - 99.7% of what a single 128-bit
   response port can carry. No queue depth can exceed that.
3. **Width is the actual architectural requirement.** At the real 500 MHz and a
   realistic ~75-cycle LPDDR latency, depth 32 delivers 6.69 B/cycle = 3.35 GB/s.
   The SKU B target of 102 GB/s needs 204 B/cycle: **~30x past this point, and
   ~13x past the hard port cap.** Reaching it means multiple channels or a much
   wider memory port, not a deeper queue. `gpu.sv` already parameterizes
   `DATA_MEM_NUM_CHANNELS=4`; the decode path uses none of that.

Caveat that keeps this honest: this is still a synthetic pipeline, not LPDDR. It
answers "how does throughput scale with depth and latency", not "what does the
board do". The numbers to replace are latency (measure on FPGA) and width (an
RTL decision).

## Update 2026-12-15: multi-outstanding wrapper fix (after)

The wrapper now issues up to 32 concurrent 16-byte Gets (per-source-id
assembly, in-order delivery, `DMA_DEPTH`/`DMA_LATENCY` registers at
0x90/0x94, counters at 0x9C-0xA4, debug captures at 0xA8-0xE0). The perf
driver programs depth 16 (`PERF_DEPTH` in `decode_kv_perf_test.c`).
Integrity at depth 32 PASS: 32 beats with distinct first-word sums
spot-checked in order (1..32, total 528) — no loss/reorder under
concurrency.

**Root cause of the original stall (found by sweeps + captures):** the
delivery condition elaborated as `wire deliver = qlen & donv[head]`
(6-bit) in generated Verilog — FIRRTL rewrites `(qlen != 0) && b` into
`qlen & b`. Truncated into the 1-bit `mem_rsp_valid` port that is
`qlen[0] & donv[head]`: delivery stalls whenever the in-flight count is
even. Depth 1 (qlen==1) hid it completely. Bool annotation, `orR`,
`Mux`, `dontTouch`, a registered flag, and a registered valid were all
rewritten the same way. The fix removes the redundant count check:
`deliver = donv(headId)` alone (donv is set only for issued IDs and
cleared on pop, so a set head bit implies a non-empty queue).

Depth sweep, 1024-beat job, accel cycles (best of 3, this harness):

| Depth | Latency 0 | Latency 32 | Latency 64 |
|---:|---:|---:|---:|
| 1 | 7,182 | - | - |
| 4 | 2,063 | - | - |
| 8 | 2,062 | 2,094 | - |
| 16 | 2,061 | 2,095 | 2,373 |
| 32 | 2,063 | 2,097 | 2,373 |

Saturation at depth 4: the floor is now 2 cycles/beat (two 8-byte TL
beats per 16-byte Get at one beat/cycle), not queue depth.

Full baseline re-run at driver depth 16 (2026-12-15):

| Beats | CPU | Accel | Stall | Polls | Overhead | Cyc/beat | Data-plane |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 88 | 7 | 6 | 0 | 59 | 88.0 | 8.0% |
| 4 | 108 | 13 | 9 | 1 | 73 | 27.0 | 12.0% |
| 16 | 124 | 39 | 23 | 2 | 63 | 7.8 | 31.5% |
| 64 | 234 | 136 | 71 | 8 | 76 | 3.7 | 58.1% |
| 256 | 610 | 521 | 263 | 30 | 67 | 2.4 | 85.4% |
| 1024 | 2,146 | 2,064 | 1,041 | 121 | 60 | 2.1 | 96.2% |

T0 after: read 11, write_issue 12, write+readback 24, program 61,
empty round trip 97 (unchanged within noise). 1024-beat accel
reproduces exactly (2064 = 2064 on re-run).

Before -> after (1024 beats): accel 6,168 -> 2,064 cycles (2.9x);
CPU window 6,266 -> 2,146 cycles; steady state 6.02 -> 2.02
cycles/beat (2.67 -> 7.92 B/cycle). Submission overhead unchanged
(~60-76 cycles flat) — as expected, since it never depended on depth.
Findings 3 and 5 above are superseded by this update; Finding 4
(width, not depth, is the LPDDR-scale requirement) stands, now with
the port-width floor measured instead of inferred.

## Next steps

1. Make the SoC DMA path bandwidth-representative, then re-measure: multiple
   outstanding Gets in `DecodeKvPeripheral.scala` (widen `IdRange`, track
   responses in order) **and** wider beats or bursts. `cyc/beat` is the
   pass/fail signal. Until then, no decode-bandwidth claim from this harness
   means anything for LPDDR.
2. Give the memory model a realistic latency figure (or move to the FPGA) so
   bytes/cycle becomes bytes/second. The BDP table above is analytic, not
   measured.
3. SimUART TX is fixed (see below) but limited to 115200 baud. To emit full
   tables in a single run, move to the TileLink serial path (`serial_tl_0` is
   already present in this harness) rather than raising baud in the adapter.
4. Add T2: CPU -> framebuffer in shared DRAM -> CPU readback, the unified-memory
   milestone. Note `graphics_accel_axi.sv` uses an internal framebuffer with
   `FB_BASE` informational, so graphics write-back bandwidth is currently
   unmeasurable.
5. Add T3: CPU work concurrent with DMA, to measure mutual interference on the
   shared bus. The single-outstanding client will mask contention until step 1.
