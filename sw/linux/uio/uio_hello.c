/* UIO hello-world for the tiny-gpu graphics accelerator.
 *
 * Runs on Linux on the SoC as an ordinary userspace process:
 *   /dev/uioN is the accelerator register block (uio_pdrv_genirq)
 *   mmap() gives the register window
 *   read() blocks until the completion interrupt
 *
 * Usage: uio_hello <uio-dev> <framebuffer-physical-addr>
 *   e.g. uio_hello /dev/uio0 0x90000000
 *
 * The framebuffer must be a physically contiguous region (CMA or
 * reserved-memory) mapped uncached, per docs/memory-model.md: the
 * accelerator is a non-coherent master.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define MAP_SIZE 0x1000

/* wrapper register block */
#define G_CTRL    0x00
#define G_AWADDR  0x04
#define G_WDATA   0x08
#define G_WSTRB   0x0C
#define G_ARADDR  0x10
#define G_STATUS  0x14
#define G_RDATA   0x18
#define G_ID      0x1C
#define G_PIX     0x20
#define G_IRQ     0x24

#define ST_WR_DONE (1u << 0)
#define ST_RD_DONE (1u << 1)
#define ST_WR_ERR  (1u << 2)
#define ST_RD_ERR  (1u << 3)

/* inner graphics_accel_axi register map */
#define I_CTRL      0x10
#define I_STATUS    0x14
#define I_IRQ_EN    0x18
#define I_IRQ_ST    0x1C
#define I_FB_BASE   0x20
#define I_FB_STRIDE 0x24
#define I_FB_CFG    0x28
#define I_START     1u

#define SCREEN 64
#define STRIDE (SCREEN * 4)
#define COLOR  0xFF336699u
#define FP(v)  ((uint32_t)((int)(v) * 65536))

static volatile uint32_t *regs;

static inline uint32_t rd(uint32_t off) { return regs[off / 4]; }
static inline void wr(uint32_t off, uint32_t v) { regs[off / 4] = v; }

static int wait_bit(uint32_t bit) {
    for (unsigned i = 0; i < 10000000u; i++)
        if (rd(G_STATUS) & bit) return 0;
    return -1;
}

static int axil_w(uint32_t addr, uint32_t data) {
    wr(G_AWADDR, addr); wr(G_WDATA, data); wr(G_WSTRB, 0xF); wr(G_CTRL, 1u);
    if (wait_bit(ST_WR_DONE)) return -1;
    return (rd(G_STATUS) & ST_WR_ERR) ? -2 : 0;
}

static int axil_r(uint32_t addr, uint32_t *out) {
    wr(G_ARADDR, addr); wr(G_CTRL, 2u);
    if (wait_bit(ST_RD_DONE)) return -1;
    if (rd(G_STATUS) & ST_RD_ERR) return -2;
    *out = rd(G_RDATA);
    return 0;
}

int main(int argc, char **argv) {
    const char *dev = (argc > 1) ? argv[1] : "/dev/uio0";
    uint32_t fb_phys = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 0) : 0x90000000u;

    int fd = open(dev, O_RDWR | O_SYNC);
    if (fd < 0) { perror(dev); return 1; }

    regs = mmap(NULL, MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (regs == MAP_FAILED) { perror("mmap"); return 1; }

    printf("uio: %s mapped, ID=0x%08x\n", dev, rd(G_ID));
    if (rd(G_ID) != 0x54475055u) { fprintf(stderr, "bad accelerator ID\n"); return 2; }

    uint32_t ver = 0;
    if (axil_r(0x04, &ver) || ver != 2u) { fprintf(stderr, "bad accelerator version %u\n", ver); return 3; }
    printf("uio: accelerator version %u\n", ver);

    /* Program a triangle draw into the shared framebuffer. */
    if (axil_w(I_FB_BASE, fb_phys) ||
        axil_w(I_FB_STRIDE, STRIDE) ||
        axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN) ||
        axil_w(0x48, COLOR) ||
        axil_w(0x30, FP(10)) || axil_w(0x34, FP(10)) ||
        axil_w(0x38, FP(30)) || axil_w(0x3C, FP(10)) ||
        axil_w(0x40, FP(10)) || axil_w(0x44, FP(30))) {
        fprintf(stderr, "register programming failed\n");
        return 4;
    }

    /* Enable the completion interrupt, then start. */
    if (axil_w(I_IRQ_EN, 1u)) { fprintf(stderr, "irq enable failed\n"); return 5; }
    if (axil_w(I_CTRL, I_START)) { fprintf(stderr, "start failed\n"); return 6; }

    /* UIO interrupt: read() blocks until the line fires. */
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    if (poll(&pfd, 1, 10000) <= 0) { fprintf(stderr, "timeout waiting for irq\n"); return 7; }
    uint32_t pending = 0;
    if (read(fd, &pending, sizeof(pending)) != sizeof(pending)) { perror("read uio"); return 8; }
    printf("uio: irq (count=%u), pin=%u, pixels=%u\n", pending, rd(G_IRQ) & 1u, rd(G_PIX));

    /* Acknowledge the accelerator cause and re-arm the UIO line. */
    if (axil_w(I_IRQ_ST, 1u)) { fprintf(stderr, "irq ack failed\n"); return 9; }
    pending = 1;
    if (write(fd, &pending, sizeof(pending)) != sizeof(pending)) { perror("write uio"); return 10; }

    if (rd(G_IRQ) & 1u) { fprintf(stderr, "irq pin did not clear\n"); return 11; }

    printf("RESULT: PASS\n");
    close(fd);
    return 0;
}
