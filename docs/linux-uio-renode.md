# Linux UIO run in Renode: status and recipe (2026-12-16)

## What works

- **Demo images boot**: Renode 1.16 (nix `renode`) + Antmicro HiFive
  Unleashed demo (BBL + DTB from dl.antmicro.com) boots Linux 4.15 to a
  buildroot login in Renode (`sifive-fu540.repl`), in seconds of wall time.
- **Custom kernel pipeline**: Linux 6.12 defconfig + `CONFIG_UIO=y`,
  `CONFIG_UIO_PDRV_GENIRQ=y`, `CONFIG_RISCV_SBI_V01=y` (Timer fix 4 below)
  built-in, `CONFIG_MODULES` off, embedded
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

## Resolution: Linux UIO run PASSES (2026-12-16)

The 5-hart boot wedged in BBL secondary-hart release. The single-hart
variant (below) boots Linux 6.12 all the way to userspace: PID-1 execs
`/uio_hello /dev/uio0 0x8F000000`, which maps the device, programs a
triangle through the wrapper bridge, STARTs the model rasterizer
(210 pixels into the reserved framebuffer), takes the PLIC interrupt
on the blocking UIO read, acks, verifies the pin cleared, and prints
`RESULT: PASS` (PID-1 reports `INIT_RESULT exit=0`). Verified with
the committed `sim/renode/run_linux_uio.resc` unchanged.

Getting there required six fixes, each found by bisecting a silent
or wedged boot (all in the local kernel tree / repl / model, recipe
here so they can be reproduced):

1. **DTB hart description (BBL hart filter)**: stock DTSI has cpu0
   `status = "disabled"`, no `mmu-type`; BBL masked hart0 and it
   spun in `boot_other_hart` (`wfi`/`div zero,zero,zero` at
   BBL+0x312). Set cpu0 `status = "okay"`, `mmu-type = "riscv,sv39"`.
   For the 1-CPU DTB, cpu1–4 nodes plus their `cpu-map` core1–4 and
   PLIC/CLINT `interrupts-extended` references must go (dtc
   `phandle_references`).
2. **Renode priv version**: `PrivilegedArchitecture.Priv1_13` does
   not exist in Renode 1.16 (valid: `Priv1_09`..`Priv1_12`) — the CPU
   silently failed to construct. The 1-hart repl uses `Priv1_12`.
3. **Console naming**: `earlycon=sbi` can never work under BBL
   (riscv-pk is legacy SBI, not SBI); plain `earlycon` drives the
   SiFive UART from the DTB. The UART registers as `ttySIF0`, not
   `ttyS0` — with the wrong name PID-1 gets no stdio (kernel logs
   still flow via bootconsole, which made this misleading).
4. **Legacy SBI timer**: with `CONFIG_RISCV_SBI_V01` unset (defconfig
   default), `sbi_set_timer()` compiles to a warn-only stub, the
   kernel never gets a tick, and boot wedges in `arch_cpu_idle`
   pre-initcall. `CONFIG_RISCV_SBI_V01=y` makes set_timer/IPI/rfence
   use legacy ecalls BBL implements. (The MMIO ACLINT alternative,
   `CONFIG_CLINT_TIMER`, exists but its clockevent rating 100 loses
   to timer-riscv's 400 — the stub would still win. Not used.)
5. **PLIC S-context for hart0**: the 1-hart repl originally wired
   only hart0's M-context (`0 -> e51@11`, contexts=1). The S-mode
   kernel never received UART THRE interrupts, so userspace TX
   stalled in the tty buffer while printk (polling) worked. Fix:
   contexts=2 with `1 -> e51@9`, and DTB PLIC
   `interrupts-extended = <&cpu0_intc 0xffffffff>, <&cpu0_intc 9>`
   (stock FU540 DTB lists only the M entry since e51 is M-only
   hardware; Renode's RiscV64 e51 has S-mode).
6. **Userspace plumbing**: embedded-initramfs boot skips
   `prepare_namespace()`, so devtmpfs is never mounted and
   `/dev/uio0` does not exist; PID-1 (`init_main.c`) now mounts
   devtmpfs on /dev itself. Model fixes in `graphics_linux.py`:
   preset inner VERSION=2, assign `inner["irq_en"]` on IRQ_EN writes
   (was checked but never set — IRQ never fired), and IronPython
   type hygiene (`long()` coercion + positive masks instead of `~`;
   `int()` + `WriteDoubleWord` for bus writes — bytearray/BigInteger
   args overflow .NET conversion and crash emulation).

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

- (Done) Guest execution of `uio_hello` against `/dev/uio0`: PASS,
  see Resolution above.
- UART command injection from Renode monitor is not available for
  SiFive_UART (`SendString`/`FeedByte` are not methods); the initramfs
  PID-1 approach sidesteps interactive input entirely and is the
  intended path once boot completes.
