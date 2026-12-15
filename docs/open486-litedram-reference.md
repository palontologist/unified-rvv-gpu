# Reference: open486 + LiteDRAM (board / DDR path)

Status: related-work and board-design reference. Sources checked
2026-12-15:

- `open486/open486_fpga` — https://github.com/open486/open486_fpga
  (Apache-2.0; NOTICE attribution required; derived ao486 parts BSD;
  LiteDRAM BSD-2-Clause)
- `open486/open486_hw` — https://github.com/open486/open486_hw
  (CERN-OHL-P v2 hardware, KiCad; Pmod VGA+USB+SD and I2S audio boards)

## What open486 is

A complete 486-class PC on a Digilent Arty A7-100T (Artix-7 XC7A100T —
the same FPGA family as this project's target board):

- **CPU:** "Core 3", an own-design 8-stage pipelined x86 core at
  90 MHz, x87 FPU on the same clock, 16 KB I + 16 KB D L1, 256 KB L2;
  optional Pentium personality (`CPU586`) for Windows 2000/XP.
- **System:** own chipset, VGA + linear SVGA (to 1024x768x16bpp) with
  2D blitter and hardware cursor, Sound Blaster 16 + OPL3, NE2000
  Ethernet, IDE/ATAPI CD on SD card, USB HID keyboard/mouse/gamepad,
  own system BIOS (Setup in SPI flash) and VGA BIOS, own Windows
  95/98/XP display drivers. Boots DOS/FreeDOS, runs Windows 95/98SE.
- **Lineage:** began as a port of ao486 (BSD, A. Osman); each part was
  replaced by an own design and checked against ao486 behaviour until
  the last original part was removed (2026-12-01). Three derived parts
  remain under BSD: VGA display pipeline, CPU memory-unit interfaces,
  8042 scan-code table.
- **Measured on-board (90 MHz):** TOPBENCH 425; Doom 45.1 fps max
  detail; Quake 1.06 timedemo 14.5 fps @ 320x200; CrystalMark Retro
  all-pass, CPU 37. Methodology in their `docs/PERFORMANCE.md`.

## What to reuse here (Tier 1 board)

### DDR3L controller — the proven path

open486 runs the Arty's DDR3L (128 MB system RAM + 16 MB video memory)
through **LiteDRAM** (Enjoy-Digital/LiteX, BSD-2) via the A7 DDR PHY:

- read-levelled by their own init (`ddr3_lite_init.v`, no soft CPU),
  attached through `ddr3_lite_app.v`;
- `ddr3_bridge.v` sits in front: L2 cache + write combining + a
  dedicated display read port, with `mem_map.v` / `avm_dma_arb.v`
  arbitrating CPU, DMA and blitter masters.

Sketch for this project (Tier 1, Milestone D1 in
`docs/display-and-vector-path.md`): adopt the same layering —
LiteDRAM controller/PHY -> bridge (cache/write-combining) -> three
master classes with distinct QoS: CPU (latency-sensitive), accelerator
DMA (throughput), display scan-out (deadline: must never underflow).
Acceptance remains D1: a CPU-written pixel appears on HDMI by scanning
the *shared* DRAM framebuffer, single copy. Licence note: LiteDRAM is
BSD-2-Clause; include its licence text and copyright notice.

### Verification methodology

open486 lockstep-tests its CPU against QEMU instruction-by-instruction
(directed + generated programs) and boots BIOS/DOS/Windows in
whole-SoC simulation. The analogous discipline here is the
expected-vs-observed tables in `paper/paper.md` Section 5 (Spike/QEMU
for the RVV host once it exists; Renode/Chipyard already in use) plus a
`PERFORMANCE.md`-style measurement protocol: state clock, config,
binary, and what is excluded for every number.

### Carrier strategy

`open486_hw` uses small Pmod extension boards (VGA+USB+SD, I2S audio;
CERN-OHL-P v2, embedded footprints, Gerbers + BOM) instead of one
monolithic carrier. Worth considering for this project's
VGA/HDMI/USB/SD eventual board: modular add-ons de-risk the FPGA
carrier and match the code-first KiCad workflow already in use.

## Contrast (why this is related work, not the same design)

open486 unifies a whole PC into one FPGA but keeps the classic
*separated* architecture: x86 CPU + chipset + VGA card, with video
memory partitioned (16 MB carved from DDR3L) from system memory. It
therefore never encounters this project's measured problem —
accelerator writes visible in DRAM but stale in a caching CPU's L1
(`docs/coherence-experiment.md`, exit 1012). Partitioning is the proven
way to avoid that cost; this project investigates the unified
single-copy alternative and measures its price (non-coherence,
~1000-cycle cold CPU readback) instead of assuming it away.

## Licence obligations if reused

- open486 code: Apache-2.0 — preserve NOTICE attribution.
- Derived ao486 parts: BSD — keep `LICENSES/ao486-BSD.txt` notices.
- LiteDRAM/LiteX/Migen: BSD-2-Clause — keep licence + copyright.
- open486_hw boards: CERN-OHL-P v2 — copyleft for hardware sources.
- This project is MIT (see `LICENSE`); mixing terms above requires
  keeping each component's notices in-tree.
