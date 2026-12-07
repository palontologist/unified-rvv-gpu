from __future__ import annotations

from typing import Any, Sequence

from ..buffer import Buffer
from ..device import Device, DeviceCaps
from ..kernel import Kernel


class SimulatorDevice(Device):
    """Simulator backend stub.

    Intended to drive the RTL simulation (Icarus Verilog + cocotb tests in /test)
    or a future fast functional ISA simulator. Currently a placeholder that records
    operations for bring-up.
    """

    def __init__(self, rtl_root: str | None = None):
        self.rtl_root = rtl_root
        self._next_handle = 1
        self._mem: dict[int, bytearray] = {}

    def caps(self) -> DeviceCaps:
        # TODO: read from RTL params or sim config
        return DeviceCaps(
            name="tiny-gpu-sim",
            num_cores=2,
            threads_per_block=4,
            vector_width_bits=128,
            supported_dtypes=["i32", "i8", "i4"],
            unified_memory=True,
            has_custom_int4_dp4a=True,
            has_vector_simd=True,
        )

    def alloc(self, size_bytes: int, dtype: str = "i32") -> Buffer:
        h = self._next_handle; self._next_handle += 1
        mem = bytearray(size_bytes)
        self._mem[h] = mem
        # Unified memory / Echo-style: host and device share one backing store.
        return Buffer(device=self, size_bytes=size_bytes, dtype=dtype, handle=h, host_view=memoryview(mem))

    def free(self, buf: Buffer) -> None:
        if buf.alias_of is not None:
            return
        if buf.handle in self._mem:
            del self._mem[buf.handle]

    def copy_to_device(self, buf: Buffer, host_data: Any) -> None:
        """Copy bytes into buffer. No-op if host_data is the same mapped view."""
        view = self._mem.get(buf.handle)
        if view is None:
            raise KeyError(f"unknown buffer handle {buf.handle!r}")
        if isinstance(host_data, memoryview):
            if host_data.obj is view:
                return  # Echo-style zero-copy: same backing store
            host_data = host_data.tobytes()
        if isinstance(host_data, (bytes, bytearray)):
            view[:len(host_data)] = host_data
            return
        # fallback: accept list of ints
        view[:] = bytearray(host_data)

    def copy_from_device(self, buf: Buffer) -> bytearray:
        """Return data. For unified memory, returns the shared backing store (zero-copy)."""
        view = self._mem.get(buf.handle)
        if view is None:
            raise KeyError(f"unknown buffer handle {buf.handle!r}")
        return view  # shared view; caller can bytes() if they want a copy

    def compile(self, name: str, source: Any) -> Kernel:
        # source: list of 32-bit instruction words (RV32IM/custom) or asm text
        return Kernel(name=name, binary=source, metadata={"format": "rv32_words"})

    def launch(self, kernel: Kernel, grid: Sequence[int], args: Sequence[Any]) -> Any:
        # TODO: invoke iverilog/cocotb run or functional sim with program+data
        raise NotImplementedError("sim launch: integrate with test harness / iverilog")

    def sync(self, handle: Any = None) -> None:
        return None
