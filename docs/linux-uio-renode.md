# Linux UIO run in Renode: status and recipe (2026-12-16)

## What works

- **Demo images boot**: Renode 1.16 (nix `renode`) + Antmicro HiFive
  Unleashed demo (BBL + DTB from dl.antmicro.com) boots Linux 4.15 to a
  buildroot login in Renode (`sifive-fu540.repl`), in seconds of wall time.
- **Custom kernel pipeline**: Linux 6.12 defconfig + `CONFIG_UIO=y`,
  `CONFIG_UIO_PDRV_GENIRQ=y` built-in, `CONFIG_MODULES` off, embedded
  initramfs (spec file: `/init` = static PID-1 wrapper,
  `/uio_hello` = static `sw/linux/uio/uio_hello.c`, `/dev/console` node).
  Kernel `Image` (30 MB) + DTB built with the nix musl cross toolchain.
  DTS patches (local kernel tree): `generic-uio` node at 0x8000
  (IRQ 10 via PLIC), 16 MiB `reserved-memory` framebuffer at
  0x8F000000, legacy `riscv,clint0` node (BBL requires it), `status`
  on CPU nodes (BBL asserts it), memory node sized 256 MiB.
- **BBL firmware**: riscv-pk built with `--with-payload=Image`
  (linked at 0x80000000, payload at +0x200000). Renode `LoadELF` sets
  all hart PCs to the BBL entry — the mechanism that works (raw-binary
  + PC presets do not survive `start` on Renode's RiscV64; ELF entry
  sections at VMA 0 (OpenSBI fw_payload) load at address 0).
- **Graphics model**: `sim/renode/graphics_linux.py` — wrapper-bridge
  semantics (serialized AXI-Lite via GO bits) + inner block registers,
  rasterizes on START into guest framebuffer RAM via SystemBus writes,
  raises PLIC source 10 via the `machine['sysbus.plic'].OnGPIO` pattern
  (Renode issue #510; Python peripherals have no REPL IRQ objects).

## Blocker (precise)

Custom BBL+kernel boots into BBL, passes its DTB scans (CLINT, hart
filter), releases secondary harts, and those harts fault
(`Illegal instruction at PC=0x0` / `0x82000004`) without acknowledging;
the boot hart then spins in BBL's release/ack wait — no kernel banner
ever reaches the UART. The demo BBL+kernel pair does not have this
problem, so the difference is in the modern riscv-pk secondary-release
path interacting with Renode's CLINT/MSIP model (or our DTB's hart
description vs. the repl's five CPUs).

Next steps to unblock, in order:
1. Single-hart repl (only e51) + matching single-CPU DTB — removes the
   release/ack wait entirely; kernel boots stationarily on hart 0.
2. Or debug the release path: trace CLINT MSIP writes vs. Renode hart
   wakeup (mtvec at time of IPI; `boot_addr` hls slot vs. payload entry).

## Files

- `sim/renode/graphics_linux.py` — Python graphics peripheral (wrapper model)
- `sim/renode/graphics_fu540.repl` — FU540 + graphics @0x8000
- `sim/renode/run_linux_uio.resc` — boot script (paths to built artifacts
  under ~/.tmp/opencode/renode_linux/: bbl, dtb, fw_payload)
- `sw/linux/uio/init_main.c` — PID-1: execs `/uio_hello /dev/uio0 0x8F000000`,
  prints INIT_RESULT, powers off
- `sw/linux/uio/uio_hello.c` — client (pre-existing): UIO mmap + blocking
  IRQ read protocol per `docs/linux-driver-prototype.md` Stage 1

## Not yet done

- Guest execution of `uio_hello` against `/dev/uio0` (blocked above).
- UART command injection from Renode monitor is not available for
  SiFive_UART (`SendString`/`FeedByte` are not methods); the initramfs
  PID-1 approach sidesteps interactive input entirely and is the
  intended path once boot completes.
