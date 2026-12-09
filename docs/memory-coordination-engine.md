# Memory coordination engine (MCE) — design note

Status: design proposal (Phase 1/2 hardware). Companion to `memory-model.md`,
`capability-matrix.md`, `mobile-soc-roadmap.md`, and the measured baselines in
`submission-perf-baseline.md` / `decode-kv-verification-results.md`.

The idea: treat memory like the **instinct layer** of the muscle-memory
architecture (found 34) treats reflexes. Many small agents (CPU vector unit,
GEMM, attention, DMA, L2/DRAM controllers) each keep their own local control
loop; one thin coordination engine senses pressure, predicts what will be needed
next, and *targets* data at the right tier at the right time. The brain does not
micromanage every request; it adjusts weights and targets while the components
stay independent.

## 1. Why this is the right next step (measured evidence)

All from cycle-accurate RTL simulation in this repo:

| Observation | Number | Implication |
| --- | --- | --- |
| One 128-bit response port ceiling | 15.95 B/cycle (1.003 cyc/beat) | width, not depth, caps bandwidth |
| Depth x latency | `cyc/beat ~= latency/depth` | queue depth converts latency into throughput |
| SoC path, single outstanding | 6.02 cyc/beat | the wrapper is the limiter, not the engine |
| Per-job control cost | ~57-78 cycles, flat | submission is cheap; data movement dominates |
| Useful batching threshold | 90% data-plane at 4 KiB | schedule by tiles, not elements |
| INT4 GEMM tile | 8 MACs/cycle | compute is tiny vs. memory today |

So: **memory is the constraint, compute is ahead** (as the user's framing says).
The gap is not arithmetic, it is *when and where bytes arrive*.

## 2. Three-layer structure (mapped from the muscle-memory project)

```
                 ┌─────────────────────────────────────────────┐
                 │        INSTINCT / POLICY  (MCE core)        │
                 │  small tables, bounded latency, no LLM      │
                 │  predict -> choose target -> set weights    │
                 └───────┬───────────────┬───────────────┬─────┘
                         │ targets       │ budgets       │ priorities
        ┌────────────────v──┐   ┌────────v───────┐   ┌───v──────────────┐
        │ CPU vector agent │   │ Accel agent    │   │ Memory agent     │
        │ (own loop)       │   │ (GEMM/ATTN/DMA)│   │ (L2/MC, own loop)│
        └────────┬─────────┘   └────────┬───────┘   └───┬──────────────┘
                 │ sensors              │ sensors        │ sensors
        ┌────────v────────────────��─────v────────────────v──────────────┐
        │ SENSES: PMU ring (stall, occupancy, queue, miss, latency EWMA, │
        │         temperature/power) - one record per agent per window   │
        └────────────────────────────────────────────────────────────────┘
                 │ actions (deterministic, gated)
        ┌────────v───────────────────────────────────────────────────────┐
        │ ACTUATION: DMA descriptor enqueue, cache hints, QoS priority,  │
        │            residency hints, throttle - all with bounds/timeouts│
        └────────────────────────────────────────────────────────────────┘
```

This mirrors found 34: **senses → instinct → actuation**, with the safety
harness kept between the policy and the hardware (no speculative action without
bounds).

## 3. The two components: memory and compute

```
 compute (ahead)                        memory (behind)
 ───────────────                        ────────────────
 wide RVV lanes    ── requests ──►   L1 ─► L2 slice ─► DRAM/LPDDR
 fixed-function    ◄── data ────    (MSHRs)  (banks)   (channels)
 raster/tex/ROP
 GEMM/attention
        ▲                                 ▲
        └────── sensors / targets ────────┘
                    MCE
```

Each agent keeps its own pipeline and its own local scheduling. The MCE only
sets **targets** (what to fetch next, where to place it, how urgent it is) and
**weights** (priority per agent, prefetch distance, residency class).

## 4. Data structures (small, physical, inspectable)

1. **Residency table** ("weights in different places"): one entry per buffer /
   tensor tile: `{id, home_tier, copies[SPAD|L2|DRAM], last_use, reuse_count,
   cost_model}`. Like a page table for data. Readable over MMIO for debug.
2. **Stream descriptors**: `{base, stride, length, tile, consumer}` per active
   stream (CPU load stream, KV page walk, weight tile chain).
3. **Sensor ring**: per agent, per window: `{stall_cycles, outstanding_avg,
   port_util, latency_ewma, queue_occ, thermal}`.
4. **Policy table**: a few dozen entries `(condition) -> (action, magnitude)`.
   Deterministic and bounded, e.g.
   `if latency_ewma > T and spad_free >= tile: prefetch next descriptor`.
5. **Action log**: ring of `{cycle, agent, action, outcome}` for replay/debug.

## 5. Prediction: "knowing where memory is required at which points"

The advantage over a generic CPU prefetcher is that we *know the algorithm*:

- **KV decode**: the next token's pages are in the page table; the next head's
  offset is arithmetic. The MCE can walk ahead of the attention unit and have
  the next K/V tiles in SPAD before `kv_req` arrives.
- **Weight tiles**: the command chain is explicit; prefetch descriptor N+1
  while N runs (double buffering already exists via `desc_buf_sel`).
- **GEMM tiles**: weight row order is known from the kernel.
- **CPU streams**: stride/delta prefetchers for ordinary arrays (research:
  stride, delta [Berti/Hyperion], temporal [Triage/Triangel], ML-based).

```
 time ─────────────────────────────────────────────────────────►
 ATTENTION  [tok t, head h] [tok t, head h+1] ...
 KV WALK          [t,h+1 pages]           (runs ahead)
 DMA/SPAD           [prefetch h+1]  [consume h+1] ...
```

Prediction errors are safe: a wrong prefetch only costs bandwidth, never
correctness (data is validated by the consumer).

## 6. Actuation with safety gates

Borrowed from the muscle-memory safety harness: the policy never touches the
bus directly.

- prefetch depth clamped to `[0, MAX_DEPTH]`;
- DMA queue bounded (descriptor ring of 2-4);
- per-agent bandwidth budget and deadline (QoS), not static partitioning;
- every speculative action has a TTL and is cancelled on consumer change;
- debug counters for hits/misses/wasted prefetches.

## 7. QoS across independent agents

Research basis: SQUASH and FLASH (deadline/progress-aware scheduling between
CPUs and accelerators), CHIMERA-style shared-L2 QoS. Practical v0:

- two traffic classes: **latency-sensitive** (CPU scalar/vector loads) and
  **throughput** (DMA, GEMM streaming);
- accelerator priority rises only when its *progress* vs deadline says it is
  behind (not always-high);
- the CPU keeps a guaranteed share so it never starves;
- weights adjustable from software (MMIO) and from the MCE policy.

## 8. Build ladder (each step is testable in this repo)

| Step | Change | Test |
| --- | --- | --- |
| M0 | Sensor registers in the peripheral: EWMA latency, occupancy, wasted-prefetch counters, residency readback | extend `sim/chipyard/decode_kv_stress_test.c` |
| M1 | Descriptor ring (2-4 entries) so the CPU can post ahead while busy; `desc_ready` no longer blocks on idle | block harness: measure back-to-back job latency |
| M2 | Explicit residency hints in descriptors (tier + prefetch flag); residency table readback | Renode model + SoC test |
| M3 | Instinct policy table: prefetch next KV page / weight tile driven by M0 sensors | block harness with latency sweep (`tb_bw.cpp`), show overlap gain |
| M4 | QoS arbiter weights between CPU and accelerator | multi-agent tb / Chipyard config with competing traffic |
| M5 | Board measurement with real LPDDR latency | FPGA + perf counters |

M1 and M3 are the highest value per effort: they turn known-ahead information
into hidden latency without touching the CPU pipeline.

## 9. Metrics

- data-plane share per job (already measured: 98% at 1 KiB);
- stall share of RUN cycles (was 83% single-outstanding);
- bytes/cycle per port and per agent;
- prefetch accuracy / wasted bandwidth;
- tail latency per agent and deadline misses (QoS);
- energy proxy: bytes moved per useful byte.

## 10. Risks / open questions

- Policy overfitting to the three decode kernels; keep the policy table small
  and per-workload replaceable.
- Prefetch traffic can steal bandwidth from the CPU (measure both).
- Coherency: prefetching into a cache that the CPU may modify needs the
  `memory-model.md` rules.
- Where does the MCE physically live: per-tile controller vs. one per SoC?
  Start distributed (one per L2 slice + a small global arbiter).

## 11. Predictive placement and on-demand delivery (memory lanes)

The "sensor says it is heating up here, bring the buffer" loop is the core
mechanism. It decomposes into four bounded stages, each with prior art:

```
 observe            predict             place              deliver
 ───────            ───────             ─────              ───────
 per-lane PMU   →   access model    →   residency/alloc →  burst / priority
 counters           (stride, delta,     table, lifetime-    to the lane that
 (pending, occ,     Markov, learned)    aware spad alloc    needs it
 latency EWMA)
```

**Memory lanes.** Partition the memory system into independent lanes (channels
/ banks / spad segments), each with its own request queue, credits and hotness
counters. Every agent (CPU vector unit, GEMM, attention, DMA) talks to lanes
through the coordinator. Components keep their own control loops; the
coordinator only steers requests and allocations between lanes. This is the
hardware version of "each component has its own independence, one brain".

**Prediction.** Access sequences in this design are highly regular, so
start simple and earn the right to learn:
- L1 deterministic: descriptor lookahead + double buffering (already in the
  decode path: `desc_buf_sel`, done pulse).
- L2 per-stream predictors: stride/delta/Markov on KV page walks, weight tile
  chains and CPU streams; a confidence counter gates the prefetch.
- L3 learned: only when measured traces justify it. Research points: Pythia
  (RL-based prefetching framework), TransforMAP (transformer memory access
  prediction), Drishyam, "Learning Memory Access Patterns" (Hashemi et al.).
  These cost area and power; a small table-driven predictor is usually enough.

**Placement.** A residency table plus a lifetime-aware allocator:
- TelaMalloc (on-chip memory allocation for production ML accelerators),
- OnSRAM (inter-node scratchpad management),
- SeaCache (adaptive caching for sparse accelerators).

**Delivery.** Memory-side staging buffers and per-lane QoS credits: when a lane
is saturated, requests queue there instead of stalling the whole fabric; when
a consumer is about to need data, the burst is scheduled ahead of it.

**Bounding.** Every speculative action has a TTL, a byte budget and a cancel
condition; correctness never depends on a prediction being right. Track
`wasted_bandwidth / useful_bandwidth` as the first-class metric.

**What to build first (ties into the M0-M5 ladder):** M0 sensors per lane, then
M1 descriptor ring, then the L2 predictor. Learned placement is L3 - a later,
measurable step, not the starting point.
