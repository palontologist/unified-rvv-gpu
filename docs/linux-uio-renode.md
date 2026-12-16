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

### Single-hart variant (2026-12-16, attempted)

Built `sim/renode/sifive-fu540-1hart.repl` (stock FU540 minus
u54_1..4; CLINT `numberOfTargets: 1`, PLIC `numberOfContexts: 1`,
hart0 M-context only, matching stock wiring) and a matching 1-CPU
DTB. The DTB needed, beyond the patches above: cpu1–4 nodes stripped
(including `cpu-map` core1–4 entries and PLIC/CLINT
`interrupts-extended` references — dtc `phandle_references` errors
otherwise) and cpu0 promoted: the stock DTSI has
`status = "disabled"` and no `mmu-type`, so BBL's hart filter masked
hart0 and it spun in `boot_other_hart` (`wfi` + `div zero,zero,zero`
at BBL+0x312). Setting cpu0 `status = "okay"` +
`mmu-type = "riscv,sv39"` unmasked it.

Two Renode gotchas found on the way:
- `PrivilegedArchitecture.Priv1_13` does not exist in Renode 1.16
  (valid: `Priv1_09`..`Priv1_12`, `PrivUnratified`) — the CPU failed
  to construct at all. The 1-hart repl uses `Priv1_12`.
- `earlycon=sbi` can never work under BBL (riscv-pk is not SBI); use
  plain `earlycon`, which drives the SiFive UART directly from the
  DTB node. The committed `run_linux_uio.resc` bootargs use
  `console=ttyS0,115200 earlycon loglevel=8 ignore_loglevel ...`.

Result: the 6.12 kernel now prints its banner and runs early init
(`earlycon: sifive0 at MMIO 0x10010000`, through to ~0.0038 s virtual:
sched_clock, delay calibration, mount-cache), then idle-waits in
`arch_cpu_idle` before initcalls run — no `/init`, no UIO probe yet.
The log shows `Timer extension is not available in SBI v0.1` ×3:
BBL's legacy SBI has no TIME extension, so the kernel's timer path
likely never gets a tick. Next debug steps:
1. Give the kernel a CLINT/ACLINT timer it can drive directly
   (check which timer driver 6.12 picks under BBL: `aclint` node in
   the DTB vs. SBI), or switch firmware to OpenSBI `fw_payload`
   loaded via a correctly-linked ELF (OpenSBI's default VMA-0 link
   is the blocker there).
2. Sample PC repeatedly with `start` (not `resume` — not a Renode
   command) to confirm the wedge site once the timer fires.

## Files

- `sim/renode/graphics_linux.py` — Python graphics peripheral (wrapper model)
- `sim/renode/sifive-fu540-1hart.repl` — 1-hart FU540 (e51 only)
- `sim/renode/graphics_fu540.repl` — 1-hart FU540 + graphics @0x8000
  (run from repo root: the `using` path resolves relative to cwd;
  the Python model filename is absolute — Renode resolves it against
  its install dir, not cwd)
- `sim/renode/run_linux_uio.resc` — boot script (paths to built artifacts
  under ~/.tmp/opencode/renode_linux/: bbl, dtb)
- `sw/linux/uio/init_main.c` — PID-1: execs `/uio_hello /dev/uio0 0x8F000000`,
  prints INIT_RESULT, powers off
- `sw/linux/uio/uio_hello.c` — client (pre-existing): UIO mmap + blocking
  IRQ read protocol per `docs/linux-driver-prototype.md` Stage 1

## Not yet done

- Guest execution of `uio_hello` against `/dev/uio0` (blocked above:
  kernel idle-waits pre-initcall, likely no timer tick under legacy
  BBL SBI).
- UART command injection from Renode monitor is not available for
  SiFive_UART (`SendString`/`FeedByte` are not methods); the initramfs
  PID-1 approach sidesteps interactive input entirely and is the
  intended path once boot completes.
