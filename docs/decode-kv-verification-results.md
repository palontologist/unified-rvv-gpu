# decode_kv verification results (emulated boards)

Date: 2026-12-09. Sources and harnesses live in the tiny-gpu repo
(`src/decode_kv_top.sv`, `sim/chipyard`, `sim/verilator`, `sim/renode`);
`examples/rtl/` in this repo carries the RTL reference snapshot.

## Summary

| Target | Test | Result |
| --- | --- | --- |
| Chipyard + Verilator SoC (`DecodeKvRocketConfig`, Rocket RV64GC + decode_kv MMIO @ 0x7000) | MMIO smoke test | PASS |
| Chipyard + Verilator SoC | stress: 100x soak, DMA edge cases, KV/ATTN sweeps | PASS |
| Verilator block harness (`decode_kv_top`) | functional + outstanding stress | PASS |
| Renode 1.16.0 (`riscv_virt`, RV32) | tiny-gpu MMIO ABI | PASS |
| Renode 1.16.0 (StarFive JH7100, RV64 U74) | tiny-gpu MMIO ABI | PASS |
| Renode 1.16.0 (`riscv_virt`, RV32) | decode_kv MMIO ABI model | PASS |

## Chipyard + Verilator SoC

Run: build `CONFIG=chipyard.DecodeKvRocketConfig` in
`chipyard/sims/verilator`, then
`./simulator-chipyard.harness-chipyard.DecodeKvRocketConfig <test>.riscv`.

- Smoke test (`sim/chipyard/decode_kv_mmio_test.c`): DMA 128 B,
  GEMM acc = 32, KV addr 0x1000 / 8 B, attention score 8. `$finish`, exit 0.
- Stress test (`sim/chipyard/decode_kv_stress_test.c`), exit 0 at 809 us:
  - 100x soak of the full DMA -> GEMM -> KV -> ATTN sequence (checks the
    cumulative DMA byte counter and scratchpad contents probed through the
    GEMM each iteration);
  - DMA edge cases: stride = 2, `len_beats = 0`, max length (4096 beats =
    64 KiB, whole scratchpad), source crossing a 2 MiB page boundary,
    back-to-back descriptors with `buf_sel` toggling;
  - KV sweep: pages 0-3, heads 0/2/7, K/V, INT8 vs FP16 element size;
  - attention sweep: ctx_len 1/2/4, scale 256/128, negative q*k, latched
    status persistence and clearing on restart.

## Verilator block harness

`sim/verilator/tb_decode_kv_top.cpp` (expected output in
`sim/verilator/README.md`):

```text
DMA:   bytes=128 total_cycles=16 stall_cycles=8 util=50.00%
GEMM:  acc=32 (expect 32)
KV:    addr=0x00001010 bytes=8 (expect 0x00001010, 8)
ATTN:  score=8 seen_done=1 (expect 8, 1)
STRESS: reqs=100 rsps=100 max_inflight=32 bytes=1728 probe=8 (expect 100, 100, 32, 1728, 8)
B2B:   done=1 bytes=1744 (expect 1, 1744; buf_sel toggled)
RESULT: PASS
```

The stress phase uses a 40-stage response pipeline so `MAX_OUTSTANDING`
(32) is the limiter: exactly 100 requests/responses are issued for a
100-beat descriptor (no over-issue) and in-flight peaks at exactly 32.

## Renode board models

- `sim/renode/run_test.sh` (riscv_virt, RV32): PASS.
- `sim/renode/run_jh7100_test.sh` (JH7100, RV64 U74): PASS. The script
  previously built an RV32 ELF while the `.resc` loaded an RV64 one; fixed.
- `sim/renode/run_decode_kv_test.sh` (decode_kv PythonPeripheral model,
  `sim/renode/decode_kv_accel.py`): PASS
  (DMA 128 B, GEMM 32, KV 0x1000/8 B, attention 8). The model mirrors the
  `DecodeKvPeripheral` register map: DMA reads real guest memory into a
  modeled scratchpad, INT4 GEMM tile with Q8 scale, paged KV address
  generator and streaming attention decode.

## RTL note found during bring-up

`dma_engine` must present `mem_req_valid` and `mem_req_addr` from the same
beat: with a registered address and combinational valid, the first request
fires with a stale address (0) and every later beat is shifted by one.
Fixed in `examples/rtl/dma_engine.sv` (synced from tiny-gpu): both are
combinational (`can_issue` / `issue_addr`) and outstanding tracking uses
the actual request fire.
