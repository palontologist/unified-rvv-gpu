# Verification methodology

Adopted 2026-12-16, adapted from the XiangShan agile-verification practice
(Yungang Bao, "The Path to Industrial Deployment of Open-Source
High-Performance RISC-V Processor," RISC-V Summit Europe 2026): golden-model
difftest, partner/external verification, and generated module tests. What
transfers to this repo is the *discipline*, not the scale — this is
SystemVerilog + cocotb/Verilator/Renode, not Chisel objects or 128 GB builds.

## Principles

1. **Independent golden reference per module.** Every RTL block gets a
   second implementation of its semantics that does not share its author's
   assumptions: a Python/numpy model, a scalar recomputation in the test
   binary, or a memory model that records expected writes. A single directed
   expected value (`acc == 32`) is a smoke test, not verification.
2. **Randomized + directed corners.** Random stimulus (seed logged, reproducible)
   over the full input space, plus enumerated corners: saturation and rounding
   modes, page-boundary crossings, backpressure at every depth, max/min encodings.
3. **Strengthen the oracle when it lies.** The coherence episode (exit 1012 was
   a rasterizer redraw bug, not stale caches) is the local lesson: when a test
   fails, suspect the harness and the probe rule before the DUT — and make the
   probe strict (all-six-probes, not any-fresh) before believing a pass.
4. **Cross-environment reproduction for the Verified label.** Block-level
   (cocotb/Verilator), SoC-level (Chipyard), and model-level (Renode) agreement,
   as `decode_kv` already demonstrates. One environment = "RTL-tested", not Verified.
5. **One source of truth.** RTL snapshots copied between repos
   (`examples/rtl/` + tiny-gpu `src/`) and hand-mirrored Python models
   (e.g. the Renode KV address formula) drift silently. Mirrors must be checked
   against shared stimulus vectors, or generated from the same parameters.
6. **Open verification compounds.** XiangShan attributes ~1/3 of bugs found to
   partner companies and universities running its public harnesses. Keep every
   harness runnable from a clean checkout (nix recipes in `sim/*/README.md`);
   an external reproduction is a verification improvement, not support burden.
7. **Generated tests need an independent oracle.** LLM-generated stimulus
   (the XiangShan UC-agent pattern) is welcome for coverage breadth, but the
   checker must encode reviewed semantics — generated stimulus against a
   generated oracle just tests the generator.

## Current state per module

| Module | Golden / oracle today | Gap |
| --- | --- | --- |
| `gemm_tile_int4` | Directed acc checks in `sim/` (capability matrix) | Randomized INT4/Q8 golden incl. saturation/rounding corners |
| `kv_pager` | KV sweep; Renode Python mirror of the address formula | Shared SV<->Python vectors to catch mirror drift |
| `dma_engine` | 100-beat stress, depthxlatency sweep, integrity at depth 32 | Randomized addresses/strides vs golden byte model |
| `attention_decode` | Directed ATTN checks | Randomized Q/K golden vs Python model |
| `rasterizer` / graphics | cocotb memory model with CRC + write-count equality (strongest oracle in repo) | — (reference pattern for the rows above) |
| `decode_kv_top` | End-to-end PASS in Chipyard, block harness, Renode | Module-level goldens above would localize failures faster |
| RVV kernels | Spike run with in-binary scalar recomputation, multi-VLEN | Ara-vs-Spike difftest once the Ara RTL build passes |

## Adoption queue (in order)

1. cocotb golden harness for `gemm_tile_int4`: randomized packed INT4/INT8
   inputs vs numpy model, Q8 scale, VSMUL-style rounding/saturation corners.
2. `kv_pager` shared-vector check: same stimulus drives the SV block and the
   Renode Python model; addresses must match byte-for-byte.
3. Ara vs Spike difftest-style comparison (architectural results per kernel)
   once `V4096Ara2LaneRocketConfig` builds — see `docs/ara-rvv-spike.md`.
4. Coverage reporting on decode-path modules (Verilator `--coverage` or manual
   corner enumeration) attached to the `Verified` claim in the capability matrix.

Claim discipline: the **Verified** label in `docs/capability-matrix.md`
requires principles 1–4. Directed-only testing is labeled RTL-tested.
