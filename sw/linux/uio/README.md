# Linux UIO hello-world

First Linux userspace path to the accelerator, following
`docs/linux-driver-prototype.md` (UIO first, DRM/KMS later). No custom kernel
module: the generic `uio_pdrv_genirq` driver binds the device tree node.

## Files

- `uio_hello.c` - userspace client: maps the register block, programs a
  triangle draw into a shared framebuffer, starts it, waits for the completion
  interrupt, acknowledges it and re-arms the UIO line.
- `uio_hello.dts` - device tree overlay: `generic-uio` node at `0x8000` plus a
  reserved 16 MiB framebuffer region.
- `Makefile` - host compile check; cross build with a RISC-V Linux toolchain.

## Kernel setup

```
CONFIG_UIO=y
CONFIG_UIO_PDRV_GENIRQ=y
```

Kernel cmdline: `uio_pdrv_genirq.of_id=generic-uio`.

## Interrupt protocol (UIO)

1. `read(fd, &count, 4)` blocks until the device interrupts (`count` = total).
2. Handle the device (W1C the accelerator cause).
3. `write(fd, &one, 4)` unmasks the line for the next interrupt.

## Buffer sharing

The accelerator is a **non-coherent master** (measured: `docs/coherence-experiment.md`).
The framebuffer and any DMA buffer must be:

- physically contiguous (reserved-memory or CMA), and
- mapped uncached/write-combining by userspace, or invalidated before CPU reads.

A driver that spin-reads an in-memory completion flag will hang: the CPU can
keep a stale cached copy.

## Status

- Host compile checked (`make check`); the device-tree overlay parses with
  `dtc` if available.
- Not yet run on Linux: there is no Linux-capable emulated board in this
  checkout yet. Next step is booting Linux on the Chipyard/Renode platform and
  binding the UIO node.
