# Renode PythonPeripheral: graphics wrapper + accelerator block model
# for the Linux UIO run (sim/renode/graphics_fu540.repl).
#
# Models the wrapper bridge at 0x8000 (GraphicsPeripheral.scala):
#   CTRL AWADDR/WDATA/WSTRB/ARADDR serialized AXI-Lite via GO bits,
#   STATUS done/err, RDATA, ID, PIX_COUNT, IRQ mirror.
# Inner block (graphics_accel_axi) registers are accessed through the
# bridge; START rasterizes the configured triangle in Python into guest
# framebuffer memory via SystemBus writes, sets DONE, and raises PLIC
# source 10 via OnGPIO (Python peripherals have no REPL IRQ objects;
# see renode issue #510 pattern machine['sysbus.plic'].OnGPIO(n, v)).
#
# IronPython (Python 2) compatible syntax only.

ID = 0x54475055
PLIC_SRC = 10

def s32(v):
    # IronPython keeps guest-passed values as .NET UInt64: arithmetic
    # like (v - 0x100000000) or (~mask) overflows in checked .NET ops.
    # Coerce through long() (arbitrary precision) before sign math.
    v = long(v) & 0xFFFFFFFF
    return v - 4294967296 if v & 0x80000000 else v

def plic_path(machine):
    for getter in ["index", "name"]:
        try:
            if getter == "index":
                p = machine["sysbus.plic"]
            else:
                p = machine.GetPeripheralByName("plic")
            if p is not None:
                return p
        except Exception:
            pass
    return None

def set_irq(self, on):
    try:
        plic = plic_path(self.GetMachine())
        if plic is not None:
            plic.OnGPIO(PLIC_SRC, on)
    except Exception as e:
        print("GRAPHICS-MODEL IRQ-ERROR:", e)

if request.isInit:
    # 0x04 = inner VERSION (REG_VERSION=2 in graphics_accel_axi.sv);
    # uio_hello rejects the device unless axil_r(0x04) == 2.
    regs = {0x04: 2}
    wrap = {"awaddr": 0, "wdata": 0, "wstrb": 0xF, "araddr": 0,
            "status": 0, "rdata": 0, "pix": 0}
    inner = {"irq_en": 0, "irq_st": 0, "done": 0}
elif request.isRead:
    off = request.offset
    if off == 0x00:
        request.value = 0
    elif off == 0x04:
        request.value = wrap["awaddr"]
    elif off == 0x08:
        request.value = wrap["wdata"]
    elif off == 0x0C:
        request.value = wrap["wstrb"]
    elif off == 0x10:
        request.value = wrap["araddr"]
    elif off == 0x14:
        request.value = wrap["status"]
    elif off == 0x18:
        request.value = wrap["rdata"]
    elif off == 0x1C:
        request.value = ID
    elif off == 0x20:
        request.value = wrap["pix"]
    elif off == 0x24:
        request.value = 1 if (inner["irq_st"] & inner["irq_en"]) else 0
    else:
        request.value = regs.get(off, 0)
elif request.isWrite:
    off = request.offset
    val = long(request.value) & 0xFFFFFFFF
    if off == 0x04:
        wrap["awaddr"] = val
    elif off == 0x08:
        wrap["wdata"] = val
    elif off == 0x0C:
        wrap["wstrb"] = val
    elif off == 0x10:
        wrap["araddr"] = val
    elif off == 0x00:
        # CTRL: bit0 = write GO, bit1 = read GO (serialized AXI-Lite)
        if val & 1:
            wrap["status"] = wrap["status"] & 0xFFFFFFFE
            a = wrap["awaddr"]
            d = wrap["wdata"]
            w = wrap["wstrb"]
            old = long(regs.get(a, 0))
            d = long(d)
            for i in range(4):
                if w & (1 << i):
                    old = (old & (0xFFFFFFFF ^ (0xFF << (8 * i)))) | (d & (0xFF << (8 * i)))
            regs[a] = long(old) & 0xFFFFFFFF
            # inner-block side effects
            if a == 0x10:      # inner CTRL
                if old & 2:    # SOFT_RESET
                    inner["done"] = 0
                    inner["irq_st"] = 0
                    wrap["pix"] = 0
                    set_irq(self, False)
                if old & 1:    # START: rasterize now (synchronous model)
                    fb_base = regs.get(0x20, 0)
                    stride = regs.get(0x24, 0)
                    cfg = regs.get(0x28, 0)
                    fb_w = cfg & 0xFFFF
                    fb_h = (cfg >> 16) & 0xFFFF
                    color = regs.get(0x48, 0)
                    print("GRAPHICS-MODEL START fb=0x%x stride=%d cfg=0x%x color=0x%x" % (fb_base, stride, cfg, color))
                    vx = [s32(regs.get(0x30, 0)), s32(regs.get(0x38, 0)), s32(regs.get(0x40, 0))]
                    vy = [s32(regs.get(0x34, 0)), s32(regs.get(0x3C, 0)), s32(regs.get(0x44, 0))]
                    def edge(ax, ay, bx, by, px, py):
                        return (bx - ax) * (py - ay) - (by - ay) * (px - ax)
                    x0 = max(0, min(vx) >> 16)
                    y0 = max(0, min(vy) >> 16)
                    x1 = min(63, max(vx) >> 16)
                    y1 = min(63, max(vy) >> 16)
                    cnt = 0
                    bus = self.GetMachine().SystemBus
                    for yy in range(y0, y1 + 1):
                        for xx in range(x0, x1 + 1):
                            if xx >= fb_w or yy >= fb_h:
                                continue
                            px = (xx << 16) + 0x8000
                            py = (yy << 16) + 0x8000
                            w0 = edge(vx[1], vy[1], vx[2], vy[2], px, py)
                            w1 = edge(vx[2], vy[2], vx[0], vy[0], px, py)
                            w2 = edge(vx[0], vy[0], vx[1], vy[1], px, py)
                            if w0 >= 0 and w1 >= 0 and w2 >= 0:
                                addr = (fb_base + yy * stride + xx * 4) & 0xFFFFFFFF
                                # .NET bus overloads reject IronPython
                                # bytearray/BigInteger args; use sized
                                # int writes (WriteDoubleWord, else per-byte).
                                try:
                                    bus.WriteDoubleWord(int(addr), int(color) & 0xFFFFFFFF)
                                except Exception as e:
                                    try:
                                        for b in range(4):
                                            bus.WriteByte(int(addr) + b,
                                                          (int(color) >> (8 * b)) & 0xFF)
                                    except Exception as e2:
                                        print("GRAPHICS-MODEL pixel write exc: %s / %s" % (e, e2,))
                                cnt += 1
                    print("GRAPHICS-MODEL rasterized %d pixels" % cnt)
                    wrap["pix"] = (wrap["pix"] + cnt) & 0xFFFFFFFF
                    inner["done"] = 1
                    inner["irq_st"] |= 1
                    if inner["irq_st"] & inner["irq_en"]:
                        set_irq(self, True)
            elif a == 0x1C:    # inner IRQ_ST W1C
                inner["irq_st"] = inner["irq_st"] & (0xFFFFFFFF ^ long(regs[a]))
                regs[a] = inner["irq_st"]
                if (inner["irq_st"] & inner["irq_en"]) == 0:
                    set_irq(self, False)
            elif a == 0x18:    # inner IRQ_EN
                inner["irq_en"] = old
                if (inner["irq_st"] & inner["irq_en"]) != 0:
                    set_irq(self, True)
            wrap["status"] = wrap["status"] | 1   # WR_DONE
        if val & 2:
            wrap["status"] = wrap["status"] & 0xFFFFFFFD
            wrap["rdata"] = regs.get(wrap["araddr"], 0)
            # inner STATUS (0x14) is dynamic
            if wrap["araddr"] == 0x14:
                st = 0
                if inner["done"]:
                    st |= 2
                if inner["irq_st"] & inner["irq_en"]:
                    st |= 8
                wrap["rdata"] = st
            if wrap["araddr"] == 0x2C:
                wrap["rdata"] = wrap["pix"]
            wrap["status"] = wrap["status"] | 2   # RD_DONE
    elif off == 0x1C:
        pass   # ID is read-only in the wrapper map
    else:
        regs[off] = val
