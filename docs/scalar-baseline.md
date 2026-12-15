# Scalar CPU baseline (same harness as the accelerator numbers)

Status: **measured**. Harness: Chipyard + Verilator,
`chipyard.DecodeKvRocketConfig` (Rocket RV64GC), `mcycle` timing.
Source: `sim/chipyard/scalar_baseline_test.c`, driver
`sim/chipyard/run_scalar_baseline.sh`. Date: 2026-12-15.
Flags: `-O2 -march=rv64imac_zicsr -mabi=lp64`. No accelerator is touched;
this is the scalar denominator for future speedup claims.

## Kernels

| Case | Kernel | Definition | Work |
|---:|---|---|---|
| 0 | matadd i32 | `C[i] = A[i] + B[i]` | N=1024 elements |
| 1 | matmul i32 | `C[m][n] = sum_k A[m][k]*B[k][n]` | 32x32x32 = 32,768 MACs |
| 2 | dp4a int4 | signed-nibble dot product of packed words, 8 MACs/pair | 1024 pairs = 8,192 MACs |
| 3 | gemv int4xint8 | `Y[m] = sum_k W[m][k]*X[k]`, W packed INT4 | 64x256 = 16,384 MACs |

Inputs: deterministic LCG fill in [-50, 50] outside every timed window;
GEMV activations `X[k] = (k mod 7) - 3`. Timing: best-of-3 reps after one
warm-up rep, `mcycle` around the kernel only. Verification is untimed
and independent in loop order (matadd reverse traversal, matmul ikj vs
timed ijk, dp4a/gemv reverse-nibble recomputation); checksums are
reported modulo 2^24.

## Results (cycles, best of 3)

| Kernel | Cycles | Cycles/op | Checksum (low 24) | Verification |
|---|---:|---:|---:|---|
| matadd i32 (N=1024) | 8,216 | 8.02 /elem | 16,775,310 | PASS |
| matmul i32 (32^3) | 376,727 | 11.50 /MAC | 395,671 | PASS |
| dp4a int4 (1024x8) | 168,997 | 20.63 /MAC | 1,972 | PASS |
| gemv int4xint8 (64x256) | 309,808 | 18.91 /MAC | 16,777,123 | PASS |

Reproduce:

```bash
make -C sim/chipyard scalar-baseline   # needs riscv64-none-elf-gcc + spike libs on the simulator path
# or one metric: make -C sim/chipyard scalar-one CASE=2 FIELD=0
```

## How to use these numbers (and how not to)

- These are the **scalar CPU costs** of the same math the accelerators
  implement. The INT4 kernels are expensive scalarly (19–21 cycles/MAC,
  dominated by nibble unpack/sign-extension in scalar code) — that gap
  is the motivation for the GEMM/DP4A tiles; it is not by itself an
  end-to-end speedup claim.
- Accelerator-side comparators measured so far are *not* same-kernel
  end-to-end times: DMA submission overhead (~57–108 cycles/job,
  `docs/submission-perf-baseline.md`) and the GEMM tile's peak
  8 MACs/cycle (`docs/decode-kv-verification-results.md`, compute-only,
  excluding DMA). A defensible speedup requires the accelerator to run
  the identical kernel definitions above through the full
  program+DMA+compute+readback path.
- Cycle counts are Rocket-on-Verilator at `-O2`; they carry across
  environments as cycles, not as seconds or joules.
