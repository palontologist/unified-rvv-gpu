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

## RTL path (Ara in Chipyard): blocked on Verilator/Ara interaction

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

Remaining blocker: **Verilator internal error** in
`ara/hardware/src/lane/simd_mul.sv` (`V3DfgSynthesize.cpp:929:
Different default drivers`, around the `vxsat` union whole-struct assign
plus per-member generate assigns). The DFG synthesis pass chokes on the
union driving pattern; no waiver flag exists. Options: patch
`simd_mul.sv` locally to drive `vxsat_o` per-member (and verify no
further internal errors downstream), or build with a newer Verilator.
This is a toolchain/RTL interaction in the Ara submodule, not in
tiny-gpu/unified code — no unified-rvv-gpu RTL was changed for it.

## Verdict

- Functional RVV host path: **proven** (Spike, multi-VLEN, scalar-verified).
- Ara RTL in Chipyard: integration is real and close (config exists,
  elaboration completes), but the simulator build is blocked at
  Verilator DFG synthesis on `simd_mul.sv`. Next step if pursued:
  local patch to the union drive pattern + rebuild; expect further
  Ara-specific issues (VLEN=4096 register file area/timing on
  XC7A100T is also an open question for the FPGA target).
- NOEL-V (Gaisler, Arty A7 eval bitstreams) remains the scalar-host
  alternative for the board track; it has no vector extension, so it
  does not close the RVV gap — see `docs/open486-litedram-reference.md`.
