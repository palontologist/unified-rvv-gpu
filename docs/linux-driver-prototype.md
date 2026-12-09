# Linux driver prototype plan (v0.1)

Phase 0 deliverable. Defines the kernel/userspace boundary for the accelerator
and the shortest path to running the `tinygpu` runtime on Linux. Companion to
`accelerator-mmio-abi.md` and `memory-model.md`.

## Goal and non-goals

- **Goal**: userspace submits commands to the accelerator, waits for
  completion, and shares buffers without a copy, on a Linux dev board.
- **Non-goals**: production DRM driver, Mesa integration, power management,
  virtualization (Xen passthrough is a later option - see `xen-integration.md`).

## Two stages

### Stage 1 - UIO (fastest bring-up)

Kernel side is generic (`uio_pdrv_genirq` or a ~100-line custom UIO driver):

- exposes the MMIO register block as a `mmap` region;
- forwards the completion IRQ;
- no buffer management in the kernel.

Userspace owns the protocol:

```c
fd = open("/dev/uio0", O_RDWR | O_SYNC);
regs = mmap(NULL, REG_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
/* buffers: dma-buf/udmabuf, CMA reserve, or /dev/mem for bring-up */
submit(cmd);                 /* write command descriptor + MMIO doorbell */
read(fd, &irq_count, 4);      /* blocks until IRQ re-armed */
```

Pros: no kernel driver to write, easy debugging. Cons: no buffer lifecycle,
no fencing, no access control.

### Stage 2 - DRM/KMS render node (graphics path)

Once the display path exists:

- a render node (`/dev/dri/renderD*`) with GEM objects for buffers;
- dumb buffers for scanout, atomic modesetting for the HDMI path;
- a small `ioctl` set: `GEM_CREATE`, `GEM_MMAP`, `SUBMIT`, `WAIT`;

Keep UIO for compute/vector work; use DRM only for the display/graphics path.

## Kernel/userspace boundary

| Concern | Kernel | Userspace |
| --- | --- | --- |
| MMIO register block | maps to process | read/write |
| Interrupt | acknowledge + rearm | poll/read |
| Buffer allocation | dma-buf / CMA / GEM | request + map |
| DMA address translation | IOMMU if present | assumes physical/IOVA |
| Command validation | minimal (range checks) | full protocol |
| Power | later | - |

## Device tree sketch

```dts
accelerator@7000 {
    compatible = "tinygpu,decode-kv";      /* or "tinygpu,graphics-accel" */
    reg = <0x7000 0x1000>;
    interrupts = <...>;
    memory-region = <&shared_dma>;
};
```

## tinygpu runtime mapping

`tinygpu/device.py` is the software contract:

- `Device.open()` -> open UIO/DRM node, mmap registers;
- `Buffer.alloc()` -> dma-buf/CMA allocation, map into the process;
- `Kernel.compile()` -> build a command buffer (host-side);
- `Kernel.launch()` -> write descriptor + doorbell, wait on IRQ/status;
- `Device.sync()` -> wait for completion and invalidate shared buffers.

The simulator backend (`tinygpu/backends/sim.py`) can implement the same
interface against the Renode/Verilator models before any board exists.

## Testing plan

1. Renode board model (`sim/renode`, decode_kv PythonPeripheral) - protocol
   bring-up with no kernel.
2. Chipyard/Verilator SoC (`sim/chipyard`) - real RTL, MMIO + DMA.
3. Linux + UIO on the FPGA board - when the carrier board is routed and the
   FPGA design has a CPU (see `mobile-soc-roadmap.md` Phase 1/2).

## Open decisions

- UIO-only vs render node for the first graphics demo.
- dma-buf vs CMA vs udmabuf for shared buffers.
- Coherency policy at the driver boundary (see `memory-model.md`).
- Whether the accelerator gets its own IOMMU domain.
