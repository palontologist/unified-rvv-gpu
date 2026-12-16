# Target toolchain (Nix: pkgsCross.riscv64-embedded.buildPackages.gcc)
# Override: make RISCV_PREFIX=riscv64-unknown-elf
RISCV_PREFIX ?= riscv64-none-elf
CC := $(RISCV_PREFIX)-gcc

# Chipyard bare-metal test flags (RV64, lp64). Adjust -march/-mabi for your core.
ARCH ?= rv64imac
ABI  ?= lp64
CHIPYARD_TESTS ?= ../../../chipyard/tests

CFLAGS := -O2 -Wall -I$(CHIPYARD_TESTS) -march=$(ARCH) -mabi=$(ABI) -mcmodel=medany -ffreestanding

# Compile-only check (no libgloss/htif runtime needed)
compile:
	$(CC) $(CFLAGS) -c decode_kv_mmio_test.c -o /tmp/decode_kv_mmio_test.o
	@echo "OK: compiled with $(CC)"

# Self-contained link: local crt0.S + htif_min.ld (no Chipyard libgloss/toolchain needed)
link:
	$(CC) $(CFLAGS) -nostdlib -nostartfiles -T htif_min.ld crt0.S decode_kv_mmio_test.c -o decode_kv_mmio_test.riscv
	@echo "OK: linked decode_kv_mmio_test.riscv"

# Link against Chipyard's toolchain/libgloss instead (requires riscv64-unknown-elf
# and an initialized toolchains/libgloss submodule so tests/htif.ld resolves)
link-chipyard:
	$(CC) $(CFLAGS) -nostdlib -nostartfiles -specs=htif_nano.specs -T $(CHIPYARD_TESTS)/htif.ld decode_kv_mmio_test.c -o decode_kv_mmio_test.riscv
	@echo "OK: linked decode_kv_mmio_test.riscv (chipyard toolchain)"

# Perf test reads the mcycle CSR, which newer binutils place in Zicsr rather
# than folding into I. Keep the other targets on plain $(ARCH).
ARCH_PERF ?= $(ARCH)_zicsr
CFLAGS_PERF := -O2 -Wall -I$(CHIPYARD_TESTS) -march=$(ARCH_PERF) -mabi=$(ABI) -mcmodel=medany -ffreestanding

# Perf baseline: T0 control plane + T1 amortization sweep
perf-link:
	$(CC) $(CFLAGS_PERF) -nostdlib -nostartfiles -T htif_min.ld crt0.S decode_kv_perf_test.c -o decode_kv_perf_test.riscv
	@echo "OK: linked decode_kv_perf_test.riscv ($(ARCH_PERF))"

perf-run: perf-link
	$(SIM) decode_kv_perf_test.riscv

# One metric per run, reported through the htif exit code (the harness UART is
# dead - see docs/submission-perf-baseline.md). CASE 0..5 = DMA sizes,
# CASE 100..104 = T0 control plane. FIELD 0=cpu 1=accel 2=stall 3=polls 4=overhead.
CASE ?= 0
FIELD ?= 0
perf-one:
	$(CC) $(CFLAGS_PERF) -DCASE=$(CASE) -DFIELD=$(FIELD) -nostdlib -nostartfiles \
	  -T htif_min.ld crt0.S decode_kv_perf_test.c -o /tmp/decode_kv_perf_$(CASE)_$(FIELD).riscv
	$(SIM) /tmp/decode_kv_perf_$(CASE)_$(FIELD).riscv

# Full baseline: builds/runs every (CASE, FIELD) pair and prints the table.
perf-baseline:
	./run_perf_baseline.sh

# Scalar CPU baseline (no accelerator): matadd/matmul/dp4a/gemv on the Rocket
# host, best-of-3 mcycle. CASE 0..3, FIELD 0=cycles 1=checksum 2=verify.
scalar-link:
	$(CC) $(CFLAGS_PERF) -nostdlib -nostartfiles -T htif_min.ld crt0.S scalar_baseline_test.c -o scalar_baseline_test.riscv
	@echo "OK: linked scalar_baseline_test.riscv ($(ARCH_PERF))"

scalar-one:
	$(CC) $(CFLAGS_PERF) -DCASE=$(CASE) -DFIELD=$(FIELD) -nostdlib -nostartfiles \
	  -T htif_min.ld crt0.S scalar_baseline_test.c -o /tmp/scalar_baseline_$(CASE)_$(FIELD).riscv
	$(SIM) /tmp/scalar_baseline_$(CASE)_$(FIELD).riscv

scalar-baseline:
	./run_scalar_baseline.sh

# RVV functional spike (Spike simulator; also runs on the Ara Verilator
# config once it builds — see docs/ara-rvv-spike.md). CASE 0=vadd 1=dot,
# FIELD 1 reports vlenb as the plain exit code.
SPIKE ?= spike
rvv-spike-link:
	$(CC) -O2 -Wall -march=rv64gcv_zvl128b_zicsr -mabi=lp64 -mcmodel=medany -ffreestanding -nostdlib -nostartfiles -T htif_min.ld crt0.S rvv_spike_test.c -o /tmp/rvv_spike_test.riscv
	$(CC) -O2 -Wall -march=rv64gcv_zvl128b_zicsr -mabi=lp64 -mcmodel=medany -ffreestanding -nostdlib -nostartfiles -DCASE=1 -T htif_min.ld crt0.S rvv_spike_test.c -o /tmp/rvv_spike_dot.riscv

rvv-spike-run: rvv-spike-link
	$(SPIKE) --isa=rv64gcv_zvl1024b /tmp/rvv_spike_test.riscv
	$(SPIKE) --isa=rv64gcv_zvl1024b /tmp/rvv_spike_dot.riscv

# One-line summary over the now-fixed SimUART (~105 s wall: 115200 baud costs
# roughly 2 s of wall time per character).
perf-summary:
	$(CC) $(CFLAGS_PERF) -DSUMMARY -nostdlib -nostartfiles \
	  -T htif_min.ld crt0.S decode_kv_perf_test.c -o /tmp/decode_kv_perf_summary.riscv
	$(SIM) /tmp/decode_kv_perf_summary.riscv

# Graphics-in-SoC coherency experiment (needs CONFIG=chipyard.GraphicsRocketConfig)
GFX_SIM ?= ../../../chipyard/sims/verilator/simulator-chipyard.harness-chipyard.GraphicsRocketConfig
gfx-link:
	$(CC) $(CFLAGS) -nostdlib -nostartfiles -T htif_min.ld crt0.S graphics_shared_fb_test.c -o graphics_shared_fb_test.riscv
	@echo "OK: linked graphics_shared_fb_test.riscv"

gfx-run: gfx-link
	$(GFX_SIM) graphics_shared_fb_test.riscv

gfx-irq-link:
	$(CC) $(CFLAGS) -march=rv64imac_zicsr -nostdlib -nostartfiles -T htif_min.ld crt0.S graphics_irq_test.c -o graphics_irq_test.riscv
	@echo "OK: linked graphics_irq_test.riscv"

gfx-irq-run: gfx-irq-link
	$(GFX_SIM) graphics_irq_test.riscv

# Uncached-window variant (needs CONFIG=chipyard.GraphicsUncachedRocketConfig):
# framebuffer in TLTestRAM at 0x40000000, expect exit 1011 (both variants fresh)
GFXU_SIM ?= ../../../chipyard/sims/verilator/simulator-chipyard.harness-chipyard.GraphicsUncachedRocketConfig
gfxu-link:
	$(CC) $(CFLAGS) -DFB_ADDR=0x40000000u -nostdlib -nostartfiles -T htif_min.ld crt0.S graphics_shared_fb_test.c -o graphics_shared_fb_uncached.riscv
	@echo "OK: linked graphics_shared_fb_uncached.riscv"

gfxu-run: gfxu-link
	$(GFXU_SIM) graphics_shared_fb_uncached.riscv

# D1 scanout proof: scanout peripheral reads the shared framebuffer
# (DRAM config, and uncached config with -DFB_ADDR=0x40000000u)
gfx-scan-link:
	$(CC) $(CFLAGS) -nostdlib -nostartfiles -T htif_min.ld crt0.S graphics_scanout_test.c -o graphics_scanout_test.riscv
	@echo "OK: linked graphics_scanout_test.riscv"

gfx-scan-run: gfx-scan-link
	$(GFX_SIM) graphics_scanout_test.riscv

gfx-scanu-link:
	$(CC) $(CFLAGS) -DFB_ADDR=0x40000000u -nostdlib -nostartfiles -T htif_min.ld crt0.S graphics_scanout_test.c -o graphics_scanout_uncached.riscv
	@echo "OK: linked graphics_scanout_uncached.riscv"

gfx-scanu-run: gfx-scanu-link
	$(GFXU_SIM) graphics_scanout_uncached.riscv

# Run on the built Chipyard Verilator simulator
SIM ?= ../../../chipyard/sims/verilator/simulator-chipyard.harness-chipyard.DecodeKvRocketConfig
run: decode_kv_mmio_test.riscv
	$(SIM) decode_kv_mmio_test.riscv

clean:
	rm -f decode_kv_mmio_test.riscv decode_kv_perf_test.riscv /tmp/decode_kv_mmio_test.o
