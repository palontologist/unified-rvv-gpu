# Xen Integration Notes for a Unified RVV / tiny-gpu Accelerator

This document outlines how a **tiny-gpu / unified-RVV accelerator** could integrate with a **type-1 hypervisor like Xen on RISC-V**. It is a design/integration note, not a claim that Xen support exists today.

## Scope

- **Current reality:** `tiny-gpu` is an RTL GPU prototype (RV32IM + custom/vector extensions, ROB, L1 cache, graphics pipeline). `unified-rvv-gpu` captures the unified CPU/GPU RVV architecture and runtime scaffold.
- **Goal:** define the minimum device/runtime contract needed to experiment with the accelerator under Xen on RISC-V, first in QEMU, then on FPGA/real hardware.

## Why Xen-on-RISC-V matters

Xen is a **type-1 (bare-metal)** hypervisor. On RISC-V, it relies on the **Hypervisor Extension (H)** and runs in **HS-mode**, while guests run in **VS/VU-mode**. Key H-extension mechanisms include:

- **Two-stage address translation:** VS-stage (guest VA→GPA) + G-stage (GPA→HPA) via `hgatp`.
- **Trap/CSR virtualization:** `hstatus`, `hedeleg`, `hideleg`, `hgatp`, and virtual supervisor state.
- **Interrupt virtualization:** delivery through platform interrupt controllers (AIA/IMSIC/APLIC or legacy PLIC, platform-dependent).
- **SBI interface:** guests expect SBI services from firmware; Xen/dom0/platform layers must provide/virtualize the expected behavior.

For an accelerator, Xen integration is mostly a **device virtualization / assignment** problem, not running Xen inside the GPU.

## Integration models

| Model | Description | Pros | Cons / requirements |
|---|---|---|---|
| **Emulated device** | Xen, QEMU, or a dom0 service emulates the accelerator MMIO interface | Easy to develop; no special hardware; good for driver/runtime bring-up | Lower fidelity/perf; must keep emulation aligned with RTL/device ABI |
| **Passthrough device** | Guest gets direct access to accelerator MMIO/DMA/IRQs | Near-native performance; useful for FPGA silicon validation | Requires strong isolation: IOMMU, IRQ routing/injection, device reset/flr semantics, stable ABI |
| **Paravirtual/front-back** | Guest uses a lightweight PV driver; backend mediates access | Flexible sharing and scheduling | More software complexity; not the first bring-up path |

**Recommended path (Xen RISC-V community feedback):** for a simple custom MMIO accelerator (no full GPU stack), prefer **direct passthrough** first. Keep the device passthrough-friendly: a stable MMIO ABI, a single assignable IRQ, clear reset semantics, and no unsafe DMA (or IOMMU-constrained DMA). Use emulation only as a fallback when passthrough is impractical for early driver/runtime iteration.

## Minimal accelerator device contract

The runtime scaffold in `tinygpu/device.py` already suggests the software-facing operations: `caps`, `alloc/free`, `copy_to_device`, `copy_from_device`, `compile`, `launch`, `sync`. A Xen-friendly hardware/device contract should make these explicit.

### 1. MMIO register block

Define a small, versioned MMIO region (example layout, to be finalized):

| Offset | Name | Access | Purpose |
|---:|---|---|---|
| `0x00` | `ID` | RO | Device/vendor/architecture ID |
| `0x04` | `VERSION` | RO | MMIO ABI version |
| `0x08` | `CAPS0` | RO | Cores, threads/block, vector width, feature bits |
| `0x10` | `CTRL` | RW | Start/reset/interrupt-enable bits |
| `0x14` | `STATUS` | RO/W1C | Busy/done/error/irq status |
| `0x18` | `CMD_PTR_LO/HI` | RW | Command buffer / descriptor pointer |
| `0x20` | `ARG0..N` | RW | Kernel args / buffer descriptors (or use command buffer) |
| `0x80` | `DOORBELL` | WO | Notify device of new work |

Design rules:
- All registers must be documented, little-endian, and stable across emulation and passthrough.
- Avoid hidden side effects on reads.
- Provide a hard **reset** semantic.

### 2. Memory / DMA model

Current `tiny-gpu` uses separate data/program memory controllers and per-thread L1 caches. For Xen integration, clarify:

- **Device memory type:** dedicated SRAM/DDR region, or system memory DMA.
- **Addressing:** device-local physical addresses vs guest physical addresses vs IOVA.
- **Copy model:** explicit `copy_to_device`/`copy_from_device`, or unified/shared memory.
- **Cache/coherency:** who owns coherency? Non-coherent DMA requires explicit flush/invalidate rules.

For **passthrough**, the hypervisor/platform must ensure DMA is isolated:

- **IOMMU required** for safe DMA from a guest-assigned device.
- Device DMA must be translated/restricted to the guest's allowed memory (no arbitrary host/other-guest memory access).
- G-stage (`hgatp`) handles CPU guest physical mappings; device DMA isolation is an IOMMU/platform concern.

### 3. Interrupts

Define one clear completion/error interrupt:

- `STATUS.DONE` / `STATUS.ERROR` latched until acknowledged.
- `CTRL.IRQ_EN` gates interrupt emission.
- Interrupt acknowledged via W1C status or explicit ACK register.

Xen/RISC-V platform considerations:

- **PLIC:** legacy/platform interrupt controller path; simpler but older.
- **AIA (IMSIC/APLIC):** modern RISC-V interrupt architecture; preferred on newer server-class platforms.
- For passthrough, Xen must route physical device interrupts to the assigned guest (or handle via dom0/backend).
- For emulation, the virtual device model injects interrupts through Xen's virtual interrupt path.

### 4. Command / kernel launch ABI

Keep the first ABI simple:

1. Guest/runtime allocates buffers.
2. Copies input data / kernel image.
3. Writes descriptor (kernel entry, grid, args, buffer addresses).
4. Rings doorbell.
5. Waits for interrupt or polls `STATUS.DONE`.
6. Copies results / reads status.

This maps directly to `tinygpu.Device`: `alloc -> copy_to_device -> compile -> launch -> sync -> copy_from_device`.

## Xen-specific RISC-V concerns

### Privilege and modes

| Component | RISC-V mode | Notes |
|---|---|---|
| Xen hypervisor | HS-mode | Manages VMs, G-stage mappings, trap/interrupt virtualization |
| Guest kernel | VS-mode | Sees virtualized supervisor environment |
| Guest userspace/runtime | VU-mode | Submits accelerator work through driver/runtime |
| Firmware/OpenSBI | M-mode | Platform init / SBI provider |

The accelerator driver normally runs in guest VS-mode (or userspace via UIO-like interface in VU-mode with kernel mediation). It does **not** require the accelerator itself to implement H-extension.

### Two-stage translation (p2m)

- Guest uses GPA in descriptors/MMIO mappings.
- Xen configures G-stage mappings so guest GPA resolves to correct HPA.
- For passthrough MMIO, Xen maps the device MMIO window into the guest p2m.
- For device DMA, IOMMU tables must be consistent with the guest's permitted memory view.

### SBI / firmware expectations

Guests expect standard SBI services. An accelerator does not usually need custom SBI calls, but platform firmware should expose device discovery (DT/ACPI equivalent) and the hypervisor must preserve/virtualize expected boot behavior. Keep device discovery simple: device tree node with MMIO base, IRQ, and compatible string.

### Dom0less vs dom0

- **Dom0less:** good for static demos. Xen starts guest(s) at boot with preconfigured device mappings.
- **Classic dom0:** better for development; dom0 can own the device, provide backend/emulation, or manage passthrough assignment.

For early bring-up, prefer **direct passthrough** with a static **dom0less** assignment for a simple demo. If passthrough is not yet possible, fall back to a QEMU-emulated device.

## Direct-passthrough-first path

1. **Spec a passthrough-friendly ABI:** finalize MMIO registers, descriptor format, interrupt, and reset semantics. Keep it small and deterministic.
2. **Make the device safe to assign:** avoid unsafe DMA initially (or plan IOMMU-constrained DMA), expose one clean IRQ, and implement a full device reset/flush on assignment.
3. **Expose discovery/assignment metadata:** provide a device-tree node (MMIO base, IRQ, compatible string) and identify what Xen must map into guest p2m.
4. **Passthrough under Xen:** assign the MMIO region and IRQ to a guest (dom0less or dom0-managed). Validate guest driver probe, MMIO reads/writes, doorbell/launch, and interrupt delivery.
5. **Harden for real DMA:** add IOMMU-compatible DMA, bounds checking, error reporting, and robust reset/teardown semantics.
6. **Move from QEMU/FPGA to real silicon:** validate on QEMU first where useful, then FPGA carrier, then server-class RISC-V platforms with H, AIA/IMSIC+APLIC (or PLIC where applicable), and IOMMU. Use emulation only as a fallback for driver bring-up when passthrough is blocked.

## Platform extensions to care about

These are not all required by the accelerator RTL, but matter for a server-class RISC-V Xen platform hosting it:

| Extension / feature | Why it matters |
|---|---|
| **H** | Required for Xen virtualization |
| **AIA / IMSIC / APLIC** | Modern interrupt virtualization/delivery |
| **PLIC** | Legacy interrupt controller; may still appear on simpler platforms |
| **IOMMU** | Required for safe device DMA passthrough |
| **Sstc** | Supervisor timer compare; useful platform feature for guests/hypervisors |
| **Svpbmt** | Memory type attributes; useful for MMIO/device memory behavior |
| **Zbb** | General bit-manipulation performance; useful for hypervisor/guest code |

## Security and isolation checklist

- [ ] Stable, documented MMIO ABI with versioning.
- [ ] Device reset clears all state and in-flight DMA.
- [ ] No DMA outside guest-authorized memory when passed through.
- [ ] Interrupts are maskable, ackable, and non-spurious by default.
- [ ] Error state is readable without causing side effects.
- [ ] Command descriptors are bounds-checked/validated.
- [ ] Firmware/device-tree discovery is explicit and minimal.

## Suggested next steps in this repo

1. Add `docs/accelerator-mmio-abi.md` with concrete register/descriptor layouts, reset behavior, and IRQ semantics.
2. Define a passthrough-ready minimal device profile: MMIO-only or IOMMU-constrained DMA, single IRQ, deterministic reset.
3. Create a tiny guest-driver prototype (Linux UIO or simple bare-metal) that probes the device, rings the doorbell, and handles completion IRQs.
4. Document Xen passthrough wiring: device-tree node, MMIO/IRQ assignment, dom0less static assignment example, and guest p2m expectations.
5. Track IOMMU/DMA/reset requirements as FPGA bring-up gates; keep a QEMU-emulated device only as a fallback path.

## Related files

- `docs/unified-cpu-gpu-rvv.md` — unified architecture vision
- `tinygpu/device.py` — runtime device abstraction
- `tinygpu/backends/sim.py` — simulator backend stub
- Companion RTL repo: `tiny-gpu` (Verilog implementation, graphics pipeline, FPGA carrier artifacts)
