from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Optional


@dataclass
class Buffer:
    """Device buffer handle.

    On unified-memory backends (Echo-style), `host_view` is the same backing
    store as device memory: prefer `view()/map()` for zero-copy access instead
    of `copy_to_device/copy_from_device`.
    """
    device: Any
    size_bytes: int
    dtype: str = "i32"
    handle: Optional[Any] = None  # backend-specific (address/id/object)
    host_view: Optional[memoryview] = None  # unified-memory zero-copy view
    alias_of: Optional["Buffer"] = None
    _owner: bool = field(default=True, repr=False)

    def view(self) -> memoryview:
        """Return a zero-copy host view (unified memory)."""
        if self.host_view is None:
            raise RuntimeError("buffer has no zero-copy view; allocate on unified_memory device or use copies")
        return self.host_view

    def map(self) -> memoryview:
        """Alias for view() (explicit zero-copy map)."""
        return self.view()

    def __repr__(self) -> str:
        shared = self.host_view is not None
        return f"Buffer(dtype={self.dtype}, size={self.size_bytes}, handle={self.handle!r}, shared={shared})"
