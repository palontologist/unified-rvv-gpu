// Linux UIO hello-world for tiny-gpu/unified-rvv-gpu graphics accelerator MMIO ABI v0.1
// Build:   gcc -O2 -Wall -o linux_uio_graphics linux_uio_graphics.c
// Usage:
//   sudo ./linux_uio_graphics /dev/uio0            # real UIO device
//   ./linux_uio_graphics --sim-mmio mmio.bin       # simulated MMIO file (for dev)
//
// The program maps MMIO, programs one flat-color triangle, starts the job,
// waits for interrupt/poll completion, and prints status.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define REG_ID         0x00u
#define REG_VERSION    0x04u
#define REG_CTRL       0x10u
#define REG_STATUS     0x14u
#define REG_IRQ_EN     0x18u
#define REG_IRQ_ST     0x1Cu
#define REG_FB_BASE    0x20u
#define REG_FB_STRIDE  0x24u
#define REG_FB_CFG     0x28u
#define REG_PIX_COUNT  0x2Cu
#define REG_V0_X       0x30u
#define REG_V0_Y       0x34u
#define REG_V1_X       0x38u
#define REG_V1_Y       0x3Cu
#define REG_V2_X       0x40u
#define REG_V2_Y       0x44u
#define REG_COLOR      0x48u
#define REG_CMD        0x4Cu

#define CTRL_START     (1u << 0)
#define STATUS_BUSY    (1u << 0)
#define STATUS_DONE    (1u << 1)
#define STATUS_ERR     (1u << 2)
#define IRQ_DONE       (1u << 0)
#define IRQ_ERR        (1u << 1)

static inline uint32_t mmio_read32(volatile uint32_t *mmio, uint32_t off) {
    return mmio[off / 4];
}

static inline void mmio_write32(volatile uint32_t *mmio, uint32_t off, uint32_t v) {
    mmio[off / 4] = v;
    __sync_synchronize();
}

static uint32_t fp16_16(double v) {
    int64_t x = (int64_t)(v * 65536.0);
    return (uint32_t)x;
}

static int wait_for_done(volatile uint32_t *mmio, int fd, int use_uio_irq) {
    if (use_uio_irq) {
        uint32_t count = 0;
        // UIO interrupt read blocks until IRQ; device driver/kernel UIO must ack.
        ssize_t n = read(fd, &count, sizeof(count));
        if (n != (ssize_t)sizeof(count)) {
            perror("uio read");
            return -1;
        }
        uint32_t st = mmio_read32(mmio, REG_STATUS);
        uint32_t irq = mmio_read32(mmio, REG_IRQ_ST);
        mmio_write32(mmio, REG_IRQ_ST, irq); // W1C ack
        if (st & STATUS_ERR) return -2;
        if (st & STATUS_DONE) return 0;
        return -3;
    }

    for (int i = 0; i < 1000000; i++) {
        uint32_t st = mmio_read32(mmio, REG_STATUS);
        if (st & STATUS_ERR) {
            uint32_t irq = mmio_read32(mmio, REG_IRQ_ST);
            mmio_write32(mmio, REG_IRQ_ST, irq);
            return -2;
        }
        if (st & STATUS_DONE) {
            uint32_t irq = mmio_read32(mmio, REG_IRQ_ST);
            mmio_write32(mmio, REG_IRQ_ST, irq);
            return 0;
        }
        usleep(10);
    }
    return -1;
}

int main(int argc, char **argv) {
    const char *path = "/dev/uio0";
    int sim_mmio = 0;
    if (argc >= 2) path = argv[1];
    if (argc >= 3 && strcmp(argv[1], "--sim-mmio") == 0) {
        sim_mmio = 1;
        path = argv[2];
    }

    int fd = open(path, O_RDWR | O_SYNC);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    size_t map_size = 0x1000;
    if (sim_mmio) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size >= 0x1000) map_size = (size_t)st.st_size;
    }

    volatile uint32_t *mmio = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mmio == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return 1;
    }

    uint32_t id = mmio_read32(mmio, REG_ID);
    uint32_t ver = mmio_read32(mmio, REG_VERSION);
    printf("ID=0x%08" PRIx32 " VERSION=0x%08" PRIx32 "\n", id, ver);

    // Configure framebuffer / flat color
    mmio_write32(mmio, REG_FB_BASE, 0x00000000u);
    mmio_write32(mmio, REG_FB_STRIDE, 640u * 4u);
    mmio_write32(mmio, REG_FB_CFG, (480u << 16) | 640u);
    mmio_write32(mmio, REG_COLOR, 0xFF00FF00u); // opaque green RGBA8888

    // Triangle in 16.16 fixed-point screen space
    mmio_write32(mmio, REG_V0_X, fp16_16(10.0));
    mmio_write32(mmio, REG_V0_Y, fp16_16(10.0));
    mmio_write32(mmio, REG_V1_X, fp16_16(30.0));
    mmio_write32(mmio, REG_V1_Y, fp16_16(10.0));
    mmio_write32(mmio, REG_V2_X, fp16_16(10.0));
    mmio_write32(mmio, REG_V2_Y, fp16_16(30.0));

    // Enable DONE interrupt, clear status, start
    mmio_write32(mmio, REG_IRQ_EN, IRQ_DONE | IRQ_ERR);
    mmio_write32(mmio, REG_IRQ_ST, IRQ_DONE | IRQ_ERR);
    mmio_write32(mmio, REG_CTRL, CTRL_START);

    int rc = wait_for_done(mmio, fd, sim_mmio ? 0 : 1);
    uint32_t status = mmio_read32(mmio, REG_STATUS);
    uint32_t pixels = mmio_read32(mmio, REG_PIX_COUNT);

    if (rc == 0) {
        printf("Draw complete: STATUS=0x%08" PRIx32 " PIXEL_COUNT=%" PRIu32 "\n", status, pixels);
    } else {
        printf("Draw failed/timeout: rc=%d STATUS=0x%08" PRIx32 " PIXEL_COUNT=%" PRIu32 "\n", rc, status, pixels);
    }

    munmap((void *)mmio, map_size);
    close(fd);
    return rc == 0 ? 0 : 2;
}
