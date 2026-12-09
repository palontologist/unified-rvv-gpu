# UIO hello-world userspace client.
# The binary runs on the RISC-V Linux target; this Makefile is for a host
# compile check (same C, no target-specific code).
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

uio_hello: uio_hello.c
	$(CC) $(CFLAGS) -o $@ $<

# Cross build for the SoC (RISC-V Linux, needs a riscv64 linux toolchain):
#   make CC=riscv64-unknown-linux-gnu-gcc uio_hello
check: uio_hello
	@echo "host compile OK"

clean:
	rm -f uio_hello
