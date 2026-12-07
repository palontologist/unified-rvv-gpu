#!/usr/bin/env python3
"""Echo-style zero-copy wired into tinygpu runtime.

On unified memory, host and device share one buffer. No redundant copy.
"""
from tinygpu.backends.sim import SimulatorDevice

def main():
    dev = SimulatorDevice()
    print("caps.unified_memory =", dev.caps().unified_memory)

    # zero-copy path (preferred)
    buf = dev.alloc(16)
    v = dev.map_buffer(buf)  # same backing store
    v[0:4] = b"ABCD"
    out = dev.copy_from_device(buf)  # returns shared backing store
    print("zero-copy same object:", out is v.obj or out == v.obj)
    print("data:", bytes(out[:4]))

    # copy path still works, but is redundant on unified memory (Echo warning case)
    dev.copy_to_device(buf, b"EFGH" + bytes(12))
    print("after copy_to_device:", bytes(buf.view()[:4]))

    # detect no-op when same mapped view is passed
    same = memoryview(out)
    dev.copy_to_device(buf, same)  # no-op
    print("same-view no-op ok:", bytes(buf.view()[:4]))

if __name__ == "__main__":
    main()
