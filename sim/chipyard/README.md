# Chipyard + Verilator scaffold for `decode_kv_top` (no FPGA)

This is a **small bring-up scaffold** to run the tiny-gpu decode block inside Chipyard/Verilator as a RISC-V MMIO peripheral.

Status: scaffold files prepared (not full SoC-signoff). It reuses the real `decode_kv_top` RTL (`src/`) via a Chipyard MMIO wrapper.

## What this adds

- `DecodeKvPeripheral.scala` — TL-MMIO peripheral wrapper that blackboxes `decode_kv_top` and exposes control/status registers + a simple TL DMA client.
- `chipyard.config.DecodeKvRocketConfig.scala` — Chipyard config fragment (Rocket + decode-kv peripheral).
- `chipyard.harness.DecodeKvHarnessConfig.scala` — harness config (convenience).
- `decode_kv_mmio_test.c` — bare-metal MMIO smoke test (mirrors the Verilator harness sequence).
- `decode_kv_stress_test.c` — SoC stress test: 100× soak of the full DMA→GEMM→KV→ATTN sequence, DMA edge cases (stride, len=0, max length, page-crossing source, back-to-back descriptors) and KV/attention sweeps.

## MMIO map (base `0x7000`, scaffold)

- `0x00` ID (`0x444B5654` = `DKVT`), `0x04` VERSION, `0x08` STATUS
- DMA: `0x10 SRC`, `0x14 DST_SPAD`, `0x18 LEN_BEATS`, `0x1C STRIDE`, `0x20 CTRL(bit0=start)`, `0x28/2C/30 bytes/total/stall`
- GEMM: `0x34 WEIGHT_ADDR`, `0x38/3C ACT_LO/HI`, `0x40 SCALE_Q8`, `0x44 CMD(bit0=valid,1=clear,2=add)`, `0x48 ACC_OUT`, `0x4C OUT_VALID`
- KV pager: `0x50 PT_IDX`, `0x54 PT_PHYS`, `0x58 PT_WE`, `0x5C {token,head}`, `0x60 {valid,kv_int8,is_v}`, `0x64 K_BASE`, `0x68 V_BASE`, `0x6C ADDR`, `0x70 BYTES`
- ATTN: `0x74 START`, `0x78 CTX_LEN`, `0x7C SCALE`, `0x80 {k_i,q_i}`, `0x84 {in_valid,last_tok,last_dim}`, `0x88 SCORE`, `0x8C {done,score_valid}`
- Client v2: `0x90 DEPTH` (RW, outstanding Gets), `0x94 LATENCY` (RW, injected response cycles), `0x98` RO `{[23:16] lat, [15:8] depth, [7:0] in flight}`, `0x9C/0xA0/0xA4` RO counters for A-fires / D-fires / deliveries

**v2 status:** the tuning registers and counters work, and depth=1 is functionally
correct (`decode_kv_mmio_test` passes; 1024-beat DMA measures 7.01 cyc/beat vs
6.02 on the v1 client - the added per-ID assembly costs about a cycle). The
**depth>1 path is broken**: a 16-beat transfer at depth=8 issues all 16 requests
and receives all 32 TL beats, but `deliver` never hands anything to the DMA
(`bytes_moved=0`). Localized to the per-ID assembly / in-order delivery, not the
registers or the issue path. The block-level sweep in
`docs/submission-perf-baseline.md` stands on its own regardless.

## Install into Chipyard (1.15.0 checkout)

```bash
# from tiny-gpu repo
cp sim/chipyard/DecodeKvPeripheral.scala ../chipyard/generators/chipyard/src/main/scala/example/
cp sim/chipyard/chipyard.config.DecodeKvRocketConfig.scala ../chipyard/generators/chipyard/src/main/scala/config/DecodeKvRocketConfig.scala
cp sim/chipyard/decode_kv_mmio_test.c ../chipyard/tests/

# add to DigitalTop (one line, like GCD):
#   with chipyard.example.CanHavePeripheryDecodeKv
# in generators/chipyard/src/main/scala/DigitalTop.scala
```

`DecodeKvBlackBox` currently references RTL via absolute paths under `/home/palontologist/Downloads/dev/tiny-gpu/src/...` (edit if your checkout path differs).

## Toolchain (specific)

Default target: **`riscv64-none-elf-gcc`** (Nix `pkgsCross.riscv64-embedded.buildPackages.gcc`, GCC 14.3.0 on this machine).  
Chipyard's own toolchain uses **`riscv64-unknown-elf-*`** — override with `RISCV_PREFIX=riscv64-unknown-elf`.

```bash
# compile-check only (verified here)
cd sim/chipyard
nix shell nixpkgs#pkgsCross.riscv64-embedded.buildPackages.gcc --command   make compile CHIPYARD_TESTS=/home/palontologist/Downloads/dev/chipyard/tests

# or target Chipyard's toolchain name
make compile RISCV_PREFIX=riscv64-unknown-elf CHIPYARD_TESTS=../../chipyard/tests
```

## Where the source of truth lives

Three copies of the peripheral exist, and confusing them has already produced a
wrong claim in these docs, so:

- **RTL under test: `tiny-gpu/src`.** The build tree's `DecodeKvBlackBox` loads
  its `addPath` files from there. `unified-rvv-gpu/examples/rtl` is a snapshot;
  the six DMA files (`decode_kv_top`, `dma_engine`, `scratchpad`,
  `gemm_tile_int4`, `kv_pager`, `attention_decode`) were verified byte-identical
  to `tiny-gpu/src` on 2026-12-09.
- **Chisel wrapper: the build tree copy** at
  `chipyard/generators/chipyard/src/main/scala/example/DecodeKvPeripheral.scala`
  is what actually elaborates. Edit that, then mirror it into
  `tiny-gpu/sim/chipyard/` and `unified-rvv-gpu/sim/chipyard/`.
- Before 2026-12-09 both repo mirrors were stale relative to the build tree:
  neither had the `attn_done_latch` registers, yet `decode_kv_stress_test.c`
  checks "latched status persistence and clearing on restart". That means
  tiny-gpu's checked-in test and its checked-in peripheral disagreed, and its own
  `make run` would not reproduce the PASS recorded in
  `docs/decode-kv-verification-results.md`. The verification itself was valid -
  it ran against the build-tree wrapper and tiny-gpu RTL - but it was not
  reproducible from either repo alone. Both mirrors now carry the v2 wrapper.

## Build environment (this machine)

`make CONFIG=chipyard.DecodeKvRocketConfig` alone fails here. Three separate
causes, all worth knowing before you spend 20 minutes on a build:

1. **Java 21 breaks the toolchain.** sbt 1.8.2 / Scala 2.12.17 dies during
   project loading with `bad constant pool index: 0` and then
   `NoClassDefFoundError: sbt.internal.parser.SbtParser$`. Use JDK 17.
2. **Missing elaboration/build tools.** Chisel needs `dtc` for the device tree
   (`Failed to run dtc; is it in your path?`), the flow needs `firtool` from
   `circt` (`Error: firtool not found in PATH`), and Verilator must be on PATH.

Working invocation, from `chipyard/sims/verilator` (note the **pinned circt**):

```bash
nix shell github:NixOS/nixpkgs/nixos-24.05#circt nixpkgs#jdk17 \
        nixpkgs#verilator nixpkgs#dtc nixpkgs#gnumake nixpkgs#python3 \
        nixpkgs#gnused nixpkgs#util-linux \
  --command make CONFIG=chipyard.DecodeKvRocketConfig
```

3. **firtool must be ~1.75, not current.** Chisel 6.x emits printf-encoded
   verification operations. Current nixpkgs `circt` (firtool 1.138) rejects them
   outright and the build dies in `common.mk:228`:

   ```
   generators/rocket-chip/src/main/scala/tilelink/Xbar.scala:74:9: error:
     module contains 21 printf-encoded verification operation(s), which are no longer supported.
   ```

   firtool 1.75 (nixos-24.05) accepts the same design with warnings only. Verified
   directly against the generated `.fir` rather than by guessing versions:

   ```bash
   $F175 --format=fir <config>.fir -o /dev/null   # warning: deprecated
   $F138 --format=fir <config>.fir -o /dev/null   # error: no longer supported
   ```

   `variables.mk` sets `FIRTOOL_BIN ?= firtool`, so PATH ordering selects it;
   there is no `nixpkgs#firtool` attribute - the binary comes from `circt`.

Elaboration also prints `Harness binder clock is 100.0` while `SimDRAM` gets
`CLOCK_HZ(500000000)` - the two-clock split that the SimUART `div=4344` value
depends on (see the output-channel section).

## Build + run (Chipyard Verilator)

Build the SoC simulator (one-time, from chipyard):
```bash
cd ../chipyard/sims/verilator
make CONFIG=chipyard.DecodeKvRocketConfig
```

Build the bare-metal test. The self-contained path needs only the RISC-V
cross-compiler (Nix: `pkgsCross.riscv64-embedded.buildPackages.gcc`) and uses
the local `crt0.S` + `htif_min.ld` (no libgloss/htif specs needed):
```bash
nix shell nixpkgs#pkgsCross.riscv64-embedded.buildPackages.gcc --command make link
```

Or link against Chipyard's toolchain/libgloss instead (requires
`riscv64-unknown-elf-gcc` and the initialized `toolchains/libgloss` submodule,
so `tests/htif.ld` resolves):
```bash
make link-chipyard RISCV_PREFIX=riscv64-unknown-elf
```

Run it:
```bash
make run    # or: ../../../chipyard/sims/verilator/simulator-chipyard.harness-chipyard.DecodeKvRocketConfig decode_kv_mmio_test.riscv
```

## Perf baseline (submission path)

`decode_kv_perf_test.c` measures the CPU->accelerator submission path in two
tiers: T0 control-plane micro-costs (MMIO read/write, programming a descriptor,
empty-job round trip) and T1 amortization (the same DMA at 1..1024 beats). All
numbers are **core cycles from `mcycle`** plus the RTL's own
`dma_total_cycles`/`dma_stall_cycles` deltas, so they are portable across
Verilator, FPGA and the Sky130 macro. See `docs/submission-perf-baseline.md`.

```bash
# one metric per run (see the output-channel note below)
nix shell nixpkgs#pkgsCross.riscv64-embedded.buildPackages.gcc --command \
  bash -lc './run_perf_baseline.sh'

# or a single case: CASE 0..5 = sizes[1,4,16,64,256,1024], FIELD 0=cpu 1=accel 2=stall 3=polls 4=overhead
make perf-one CASE=5 FIELD=1
```

`make perf-run` builds the whole sweep and prints it to the UART, which is
currently silent on this harness - use `run_perf_baseline.sh` for numbers.

## Output channel: SimUART needs txen + div=4344

The harness UART is testchipip **SimUART**, not a 16550 (regmap: `txdata` at 0x00
with bit31 = full, `txctrl` at 0x08 bit0 = `txen`, `div` at 0x18). Two things
silently kill TX, and the existing tests hit both:

1. `txen` resets to **0** - the transmitter never runs unless software sets it.
2. `div` must be **4344**. `UARTAdapter.sv` decodes `io_uart_txd` at a hardcoded
   `io_div = 16'h364` (868) but on `_source_1_clk` = **100 MHz**
   (`ClockSourceAtFreqMHz(PERIOD=10.0)`), while the SoC runs at **500 MHz**
   (`PERIOD=2.0`). The device counts SoC cycles, so the match is `869*5 - 1`.
   With a small div the adapter only ever sees the idle-high line and emits a
   single `0xFF`.

```c
*(volatile uint32_t *)(0x10020000u + 0x18) = 4344u;  /* div */
*(volatile uint32_t *)(0x10020000u + 0x08) = 1u;     /* txen */
```

Verified by `probe_out.c` (prints `OK`) and `make perf-summary`
(prints `PERF rt=97 prog=57 oh=75 cpb=6`).

**Consequence for old tests:** the `puts()` progress text in
`decode_kv_mmio_test.c` and `decode_kv_stress_test.c` never appeared, so the
evidence in `docs/decode-kv-verification-results.md` is **exit codes only**, not
the quoted strings.

**Throughput limit:** this is a real 115200-baud link - ~87 µs of sim time per
character, about **2 s of wall time per character**. Use it for markers and
one-line summaries; bulk tables come back through the htif exit code as
`(tag << 24) | value`, which is why `run_perf_baseline.sh` runs one metric per
simulator invocation.

## Graphics-in-SoC (coherency experiment)

```bash
cp sim/chipyard/GraphicsPeripheral.scala \
   <chipyard>/generators/chipyard/src/main/scala/example/
cp sim/chipyard/chipyard.config.GraphicsRocketConfig.scala \
   <chipyard>/generators/chipyard/src/main/scala/config/GraphicsRocketConfig.scala
# add ONE line to generators/chipyard/src/main/scala/DigitalTop.scala:
#   with chipyard.example.CanHavePeripheryGraphics
make -C <chipyard>/sims/verilator CONFIG=chipyard.GraphicsRocketConfig
make gfx-run
```

`GraphicsBlackBox` loads `graphics_accel_axi.sv`, `rasterizer.sv` and
`framebuffer_if.sv` from `tiny-gpu/src` (override with the `tinygpu.rtl` system
property). See `docs/coherence-experiment.md`.

## Caveats (important)

- **Scaffold, not signoff**: DMA TL client assumes 128-bit TL beat and simple single-outstanding behavior; for real bus widths you must adapt beat packing/width conversion.
- **SoC DMA throughput is latency-bound**: the TL client keeps one 16-byte Get in flight, while the block harness overrides `MAX_OUTSTANDING` to 32. Expect far lower utilization here than the block-level 87.95%, and raise `MAX_OUTSTANDING` in `DecodeKvTL` before judging decode bandwidth.
- `mem_rsp_rdata` wiring assumes full 128-bit `tl.d.bits.data` visibility; confirm against your Chipyard/TL params.
- No interrupts/queueing; polling MMIO only.
- Verilog blackbox paths are absolute (easy to make portable with a resource/copy step).
- This validates CPU+MMIO+RTL integration path; it is still simulation, not silicon/FPGA measurement.
