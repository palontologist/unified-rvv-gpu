# RVV host spike: Spike functional + Ara RTL attempt (2026-12-16)

## Functional path (Spike): PASS at multiple VLENs

`sim/chipyard/rvv_spike_test.c` — self-checking RVV 1.0 kernels
(`vadd.i32` N=1000; `vmul`+`vredsum` dot product N=1000) verified against
scalar recomputation in the same binary. Built with
`-march=rv64gcv_zvl128b_zicsr`, run bare-metal via htif (same
`crt0.S`/`htif_min.ld` as the Chipyard tests):

```bash
riscv64-none-elf-gcc -O2 -march=rv64gcv_zvl128b_zicsr -mabi=lp64 \
  -mcmodel=medany -ffreestanding -nostdlib -nostartfiles \
  -T htif_min.ld crt0.S rvv_spike_test.c -o rvv_test.riscv
spike --isa=rv64gcv_zvl1024b rvv_test.riscv   # VLEN 512
```

Results (same ELF): PASS at VLEN 64 (default `rv64gcv`), 256
(`rv64gcv_zvl512b`), and 512 (`rv64gcv_zvl1024b`) for vadd; dot passes at
512. This spike build has no `--varch` option; VLEN is selected via the
ISA string's `zvlNNNNb` extension (effective VLEN = N/2 here). Two
bring-up notes: vector code must set `mstatus.VS=Initial` first or it
traps illegal-instruction into `mtvec=0` (fetch-fault loop on Spike);
and GCC's `vredsum_vs` intrinsic takes (source vector, scalar-carrying
vector) — order matters.

This validates the software side of the RVV-host direction: one binary,
strip-mined, correct across VLENs from 64 to 512 bits.

## RTL path (Ara in Chipyard): builds and runs RVV (2026-12-16)

Chipyard ships Ara configs (`generators/ara/chipyard/AraConfigs.scala`:
`V4096Ara2LaneRocketConfig`, VLEN=4096/2 lanes, and 8192/4-lane variants).
Getting it to build required, in order:

1. `git submodule update --init generators/ara` **and recursive**
   (nested pulp `ara` repo + toolchain submodules).
2. `make checkout` in `generators/ara/ara/hardware` (Bender deps:
   axi, common_cells, apb, cva6, fpnew, ...).
3. Build with `USE_ARA=1` (adds `EXT_FILELISTS`/`EXT_INCDIRS` from
   `generators/ara/chipyard.mk`); without it, `axi/typedef.svh` is missing.
4. Exclude `hardware/deps/tech_cells_generic/src/deprecated/pad_functional.sv`
   from the generated `.ara.f` (pads are not instantiated by the Chipyard
   blackbox; its `pmos` gate primitives are a hard Verilator error).
5. Add `-Wno-ENUMVALUE` (Ara lane RTL uses implicit enum conversions
   that Verilator 5.040 rejects by default).

Remaining blocker at the time: **Verilator internal error** in
`ara/hardware/src/lane/simd_mul.sv` (`V3DfgSynthesize.cpp:929:
Different default drivers`). Reproduced standalone (2026-12-16): each
`simd_mul` element-width instance (EW64/32/16/8 at the lane pipeline
depths) passes `--cc` alone, but a wrapper instantiating all four —
the `vmfpu` lane context — hits the internal error at the declaration
of `r` (`simd_mul.sv:148`, the rounding-bits vector). `r` is assigned
per-bit inside rounding-mode case arms and whole-vector in one arm,
and is unassigned when `op != VSMUL` (its only use is the VSMUL
rounding path), so an implicit latch/default driver coexists with the
explicit case drivers; the DFG synthesis pass chokes merging them in
the multi-instance graph. (An earlier hypothesis blaming the `vxsat`
packed-union driving does not match the reproduced error location.)
Fix, tested on the 4-instance wrapper: give `r` a single explicit
default (`r = '0;`) at the top of each `p_mul` `always_comb` block —
wrapper `--cc` then passes, and the latch disappears. The patch is
saved in-repo as `sim/chipyard/ara-local-fixes.patch` (with the
`pad_functional.sv` filelist exclusion above) for application inside
the Chipyard tree. This is a toolchain/RTL interaction in the Ara
submodule, not in tiny-gpu/unified code.

### Build and run results (2026-12-16)

- **Build: PASS** with the patch applied (`BUILD_EXIT:0`, binary
  `simulator-chipyard.harness-chipyard.V4096Ara2LaneRocketConfig`, 30 MB).
  The earlier `tc_sram.sv` patch error in `make apply-patches` is
  non-fatal (leading `-` in the recipe).
- **vadd (CASE 0): PASS** on the Ara RTL (exit 0): loads, vadd, stores
  correct at VLEN=4096, VLMAX(e32m1)=128.
- **dot (CASE 1): FAIL** (exit 851 = 850+CASE, mismatch). Control: the
  same ELF passes on Spike at every supported VLEN (512-2048 effective;
  Spike cannot emulate 4096). So this is Ara-side, not yet localized.
- **dot2 (CASE 2, vector-accumulate then one final reduction): FAIL**
  (exit 852).
- **Isolation (each unit alone):** CASE 3 (vmul elementwise, store and
  check): **PASS**. CASE 4 (vadd-accumulate + single vredsum): **PASS**.
  CASE 5 (vmacc accumulate only, store and check): **PASS**.
- Narrowing (10 cases, all also checked on Spike where possible): plain
  `vmul`, `vmacc`, `vredsum` of ALU sums, load->reduce, large-magnitude
  load->reduce, and store->fence->load all PASS individually. FAIL:
  `vmul`+chained `vredsum` (dot), `vmacc`+`vredsum` (dot2),
  store-reload-reduce of the `vmacc` accumulator (CASE 6), and finally
  CASE 10 - `vredsum` of the exact memory contents vs their scalar sum -
  so the reduction itself disagrees with element-wise scalar arithmetic
  on this data, even though each element is individually correct
  (CASE 5) and reduction of other data passes (CASE 4, 8).
- Working conclusion for the upstream report: a reproducible Ara RTL
  defect at VLEN=4096 in the reduction of multiplier-accumulated data
  (ELF `/tmp/rvv_case2.riscv`, `-DCASE=2`; PASS on Spike up to 2048
  effective VLEN, FAIL on Ara). The reduction is a multi-cycle SLDU/ALU
  sequence (`sldu.sv:862`, `lane_sequencer.sv:306-330`), a plausible
  site for a pipelined-writeback dependency bug. Needs waveforms or
  upstream debugging; not further bisectable black-box.
- `vlenb` reporting (FIELD=1) can confirm VLEN=4096 independently.
- Spike notes for reproducibility: Spike needs `dtc` on PATH, and this
  Spike build supports at most `zvl4096b` (VLEN > 4096b is rejected).

## Verdict

- Functional RVV host path: **proven** (Spike, multi-VLEN, scalar-verified).
- Ara RTL in Chipyard: **builds and executes RVV**. vadd is verified on
  RTL; the multiply/reduction path has an open, localized investigation
  (above). VLEN=4096 register file area/timing on XC7A100T remains an
  open question for the FPGA target.
- When the Ara build passes: difftest-style comparison against Spike
  (same ELFs, compare architectural results per kernel — vector
  registers/memory via a readout or checksum surface), XiangShan-style,
  instead of only in-binary scalar self-checks. See
  `docs/verification-methodology.md` adoption queue.
- NOEL-V (Gaisler, Arty A7 eval bitstreams) remains the scalar-host
  alternative for the board track; it has no vector extension, so it
  does not close the RVV gap — see `docs/open486-litedram-reference.md`.
