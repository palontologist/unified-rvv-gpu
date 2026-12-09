# Accelerator MMIO ABI (v0.1)

Minimal memory-mapped control interface for a tiny-gpu/unified-RVV graphics accelerator prototype. Designed for **direct passthrough** under Xen and for simple Linux UIO/DRM-KMS prototyping.

## Design goals

- Stable, versioned register block.
- Simple MMIO control plane; buffers/commands in memory.
- One completion/error IRQ.
- Deterministic reset.
- No unsafe DMA in the minimal profile (framebuffer writes constrained to configured region).

## Register map

Base address: platform-defined (device tree / BAR / MMIO assignment). All registers are 32-bit, little-endian. Reserved bits read as 0 unless stated; writes to reserved bits should be 0.

| Offset | Name | R/W | Reset | Description |
|---:|---|---:|---:|---|
| `0x00` | `ID` | RO | `0x54475055` | Identification (`"TGPU"` ASCII, example) |
| `0x04` | `VERSION` | RO | `0x0000_0001` | ABI version. Major/minor in `[31:16]/[15:0]` if needed. |
| `0x08` | `CAPS0` | RO | impl | Capabilities: has rasterizer, texture, framebuffer, vector width, etc. |
| `0x0C` | `CAPS1` | RO | impl | Screen max/format capabilities. |
| `0x10` | `CTRL` | RW | `0x0` | Control bits. |
| `0x14` | `STATUS` | RO | `0x1` | Status bits. |
| `0x18` | `IRQ_ENABLE` | RW | `0x0` | Interrupt enable mask. |
| `0x1C` | `IRQ_STATUS` | RW1C | `0x0` | Interrupt status; write 1 to clear. |
| `0x20` | `FB_BASE` | RW | `0x0` | Framebuffer base address (byte address, 32-bit low). |
| `0x24` | `FB_STRIDE` | RW | `SCREEN_W*4` | Framebuffer stride in bytes. |
| `0x28` | `FB_CFG` | RW | impl | Format/width/height config (implementation-specific packing). |
| `0x2C` | `PIXEL_COUNT` | RO | `0x0` | Pixels written/completed for current/last job. |
| `0x30` | `V0_X` | RW | `0x0` | Vertex 0 X, signed 16.16 fixed-point. |
| `0x34` | `V0_Y` | RW | `0x0` | Vertex 0 Y, signed 16.16 fixed-point. |
| `0x38` | `V1_X` | RW | `0x0` | Vertex 1 X. |
| `0x3C` | `V1_Y` | RW | `0x0` | Vertex 1 Y. |
| `0x40` | `V2_X` | RW | `0x0` | Vertex 2 X. |
| `0x44` | `V2_Y` | RW | `0x0` | Vertex 2 Y. |
| `0x48` | `COLOR` | RW | `0xFFFF_FFFF` | RGBA8888 fragment color (minimal flat-shaded profile). |
| `0x4C` | `CMD` | WO | - | Command doorbell. |

## CTRL (`0x10`)

| Bit | Name | Description |
|---:|---|---|
| 0 | `START` | Write 1 to start a draw/command when `STATUS.BUSY==0`. Self-clearing preferred. |
| 1 | `SOFT_RESET` | Write 1 to reset accelerator state machine; clears busy/job state, not MMIO config unless documented. |
| 2 | `FB_CLEAR` | Optional: clear framebuffer region before/after job (implementation-defined). |
| 31:3 | - | Reserved. |

## STATUS (`0x14`)

| Bit | Name | Description |
|---:|---|---|
| 0 | `BUSY` | Accelerator executing a command. |
| 1 | `DONE` | Last command completed successfully (latched until next START or cleared by implementation policy). |
| 2 | `ERR` | Error occurred (invalid config, out-of-range, DMA fault). |
| 3 | `IRQ_PENDING` | Mirrors pending enabled IRQ causes. |
| 31:4 | - | Reserved. |

## IRQ_ENABLE / IRQ_STATUS (`0x18`, `0x1C`)

| Bit | Name | Description |
|---:|---|---|
| 0 | `DONE_IRQ` | Job completion. |
| 1 | `ERR_IRQ` | Job/configuration error. |
| 31:2 | - | Reserved. |

`IRQ_STATUS` bits are **write-1-to-clear** (W1C). Device raises interrupt line when `(IRQ_STATUS & IRQ_ENABLE) != 0`.

## Minimal command flow

1. Driver reads `ID`/`VERSION`/`CAPS*`.
2. Driver configures `FB_BASE`, `FB_STRIDE`, `FB_CFG`, `COLOR`.
3. Driver writes `V0_X..V2_Y`.
4. Driver clears `IRQ_STATUS` and sets `IRQ_ENABLE`.
5. Driver writes `CTRL.START` (or `CMD` doorbell).
6. Device sets `STATUS.BUSY`; on completion sets `STATUS.DONE`, `IRQ_STATUS.DONE_IRQ`, clears `BUSY`.
7. Driver handles IRQ or polls `STATUS.DONE`, reads `PIXEL_COUNT`, clears W1C bits.

## Reset semantics

- **Hard reset**: all registers return to reset values; internal FSMs idle; no in-flight DMA.
- **SOFT_RESET**: aborts/clears current job, sets `BUSY=0`, `DONE=0`, `ERR` as implementation-defined; configuration registers may remain intact.

For Xen passthrough, hard reset on VM assignment/release is required.

## DMA / memory safety

Minimal v0.1 profile:
- Prefer **MMIO-only control + device-local framebuffer** or constrained framebuffer window.
- If DMA is used, device must only access `[FB_BASE, FB_BASE + stride*height)` and any command buffers explicitly validated.
- Passthrough requires IOMMU-constrained DMA; never allow unrestricted device DMA.

## Linux UIO mapping

- UIO maps MMIO region 0: register block.
- Optional region 1: framebuffer/window memory (for simulation or device-local memory).
- Interrupt: single IRQ, acknowledged by clearing `IRQ_STATUS` W1C bits after handling.

Example userspace flow:

```c
volatile uint32_t *mmio = mmap(...);
mmio[REG(0x30)] = v0x; mmio[REG(0x34)] = v0y;
mmio[REG(0x38)] = v1x; mmio[REG(0x3C)] = v1y;
mmio[REG(0x40)] = v2x; mmio[REG(0x44)] = v2y;
mmio[REG(0x48)] = rgba;
mmio[REG(0x1C)] = 1;      // clear DONE
mmio[REG(0x10)] = 1;      // START
// poll STATUS or wait for UIO interrupt
```

## Chipyard bridge registers (wrapper at `0x8000`)

In Chipyard the accelerator is reached through `GraphicsPeripheral.scala`, which
serializes AXI4-Lite into MMIO because the block is a blackbox. These offsets are
the **wrapper's** register file, distinct from the accelerator map above:

| Offset | Name | R/W | Description |
|---:|---|---:|---|
| `0x00` | `CTRL` | WO | `[0]` write-transaction go, `[1]` read-transaction go (self-clearing) |
| `0x04` | `AWADDR` | RW | address for the wrapped block's AXI-Lite slave |
| `0x08` | `WDATA` | RW | write data |
| `0x0C` | `WSTRB` | RW | write strobes, reset `0xF` |
| `0x10` | `ARADDR` | RW | read address |
| `0x14` | `STATUS` | RO | `[0]` write done, `[1]` read done, `[2]` write bus error, `[3]` read bus error |
| `0x18` | `RDATA` | RO | captured read data |
| `0x1C` | `BRIDGE_ID` | RO | `0x54475055` ("TGPU"); proves the register node is live |
| `0x20` | `PIXELS` | RO | `pixels_written` passthrough from the accelerator |
| `0x24` | `IRQ` | RO | the accelerator's `irq` output level |

To read accelerator register `0x14` (`STATUS`), for example: write `ARADDR=0x14`,
write `CTRL=2`, poll the wrapper's `STATUS` until bit 1, then read `RDATA`.

One transaction in flight; `fence` between programming and polling. The
accelerator's own pixel writes go out a TL client coupled to **SBUS**, so they
traverse L2 like CPU misses - which is the point of the integration, see
`docs/coherence-experiment.md`.

The `IRQ` register exposes the pin level so interrupt delivery can at least be
observed; nothing yet routes it to the PLIC.

**Note on bridge cost:** this path is serialized - one transaction in flight,
several wrapper MMIO accesses each - but it is adequate for control. Measured: a
bridge ID read, a version read, ten configuration writes and a full 682-pixel
draw completed in ~7 s of wall time (~5k cycles for the draw). An earlier draft
of `docs/coherence-experiment.md` blamed that experiment's long runtimes on the
bridge at "thousands of cycles per access"; that was wrong. The cost was the
CPU's own cold memory accesses, because this core is built with `nMSHRs = 0`.
Native TL, as `decode_kv` uses at ~57-78 cycles per job, is still the better
pattern for anything high-rate.

## Compatibility notes

- v0.1 is intentionally simple (single triangle/flat color). Future versions can add command buffers, texture descriptors, vector kernels, and DMA queues.
- Unknown `VERSION` major should be rejected by drivers. Minor versions should be backward-compatible.