/* D1 proof: display scanout reads the SAME shared framebuffer memory the
 * CPU and graphics accelerator write (single copy, no second framebuffer
 * model). The scanout peripheral (0x9000) sequential-Gets rows from FB
 * base+stride and accumulates count+checksum; the test compares those
 * against CPU direct-read sums over identical addresses.
 *
 *   Phase 1: CPU writes pattern row (64 words), scanout reads it back.
 *            Proves CPU-written pixels appear in the scanout stream.
 *   Phase 2: graphics draws the triangle, scanout reads the 21x21 bbox;
 *            checksum must equal the CPU direct-read sum over the bbox.
 *
 * Exit codes: 0 = PASS (clean finish). Nonzero encodes the failing stage:
 *   910 bad graphics ID, 920+rc configure, 930+rc draw,
 *   940 scanout1 timeout/err, 941 scanout1 count, 942 scanout1 checksum,
 *   950 scanout2 timeout/err, 951 scanout2 count, 952 scanout2 checksum.
 * Build with -DFB_ADDR=0x40000000u for the uncached-window config.
 */
#include <stdint.h>

#include "mmio.h"

#define GFX        0x8000L
#define G_CTRL     0x00
#define G_AWADDR   0x04
#define G_WDATA    0x08
#define G_WSTRB    0x0C
#define G_STATUS   0x14
#define G_ID       0x1C
#define G_IRQ      0x24
#define ST_WR_DONE (1u << 0)
#define ST_WR_ERR  (1u << 2)

#define I_CTRL      0x10
#define I_IRQ_EN    0x18
#define I_IRQ_ST    0x1C
#define I_FB_BASE   0x20
#define I_FB_STRIDE 0x24
#define I_FB_CFG    0x28
#define I_START     1u

#define SCAN       0x9000u
#define S_CTRL     0x00
#define S_BASE     0x04
#define S_STRIDE   0x08
#define S_WIDTH    0x0C
#define S_HEIGHT   0x10
#define S_STATUS   0x14
#define S_COUNT    0x18
#define S_CSUM     0x1C
#define S_LAST     0x20

static inline uint32_t rd(uint32_t off) { return reg_read32(GFX + off); }
static inline void wr(uint32_t off, uint32_t v) { reg_write32(GFX + off, v); }
static inline uint32_t srd(uint32_t off) { return reg_read32(SCAN + off); }
static inline void swr(uint32_t off, uint32_t v) { reg_write32(SCAN + off, v); }

static int wait_bit(uint32_t bit) {
    for (volatile int i = 0; i < 40; i++)
        if (rd(G_STATUS) & bit) return 0;
    return -1;
}

static int axil_w(uint32_t addr, uint32_t data) {
    wr(G_AWADDR, addr); wr(G_WDATA, data); wr(G_WSTRB, 0xF);
    wr(G_CTRL, 1u);
    if (wait_bit(ST_WR_DONE)) return -1;
    return (rd(G_STATUS) & ST_WR_ERR) ? -2 : 0;
}

static int start_and_wait(void) {
    if (axil_w(I_IRQ_ST, 1u)) return 18;
    if (axil_w(I_IRQ_EN, 1u)) return 19;
    if (axil_w(I_CTRL, I_START)) return 12;
    for (volatile int i = 0; i < 600; i++)
        if (rd(G_IRQ) & 1u) return 0;
    return 16;
}

#define SCREEN   64
#define STRIDE   (SCREEN * 4)
#ifndef FB_ADDR
#define FB_ADDR  0x80100000u
#endif
#define FB       ((volatile uint32_t *)FB_ADDR)
#define COLOR    0xFF336699u
#define FP(v)    ((uint32_t)((int)(v) * 65536))

static int configure(void) {
    if (axil_w(I_FB_BASE, (uint32_t)(uintptr_t)FB)) return 1;
    if (axil_w(I_FB_STRIDE, STRIDE)) return 2;
    if (axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN)) return 3;
    if (axil_w(0x48, COLOR)) return 5;
    if (axil_w(0x30, FP(10))) return 6;
    if (axil_w(0x34, FP(10))) return 7;
    if (axil_w(0x38, FP(30))) return 8;
    if (axil_w(0x3C, FP(10))) return 9;
    if (axil_w(0x40, FP(10))) return 10;
    if (axil_w(0x44, FP(30))) return 11;
    return 0;
}

/* Run one scanout; on success returns 0 and fills count/csum. */
static int scanout(uint32_t base, uint32_t stride, uint32_t w, uint32_t h,
                   uint32_t *count, uint32_t *csum) {
    swr(S_CTRL, 2u);                 /* CLEAR previous results */
    swr(S_BASE, base);
    swr(S_STRIDE, stride);
    swr(S_WIDTH, w);
    swr(S_HEIGHT, h);
    __asm__ volatile("fence" ::: "memory");
    swr(S_CTRL, 1u);                 /* GO */
    for (volatile int i = 0; i < 200000; i++) {
        uint32_t st = srd(S_STATUS);
        if (st & 2u) return -2;      /* error */
        if (st & 1u) {               /* done */
            *count = srd(S_COUNT);
            *csum = srd(S_CSUM);
            return 0;
        }
    }
    return -1;
}

static uint32_t cpu_sum(uint32_t base, uint32_t stride, uint32_t w, uint32_t h) {
    volatile uint32_t *b = (volatile uint32_t *)(uintptr_t)base;
    uint32_t s = 0;
    for (uint32_t r = 0; r < h; r++)
        for (uint32_t c = 0; c < w; c++)
            s += b[r * (stride / 4u) + c];
    return s;
}

int main(void) {
    if (rd(G_ID) != 0x54475055u) return 910;

    /* Phase 1: CPU-written row appears in the scanout stream. */
    uint32_t expect1 = 0;
    for (uint32_t i = 0; i < 64; i++) { FB[i] = 0x1000u + i; expect1 += 0x1000u + i; }
    __asm__ volatile("fence" ::: "memory");
    uint32_t cnt = 0, cs = 0;
    int rc = scanout(FB_ADDR, STRIDE, 64, 1, &cnt, &cs);
    if (rc) return 940 - rc;
    if (cnt != 64) return 941;
    if (cs != expect1) return 942;

    /* Phase 2: graphics-drawn triangle appears, checksum == direct reads. */
    rc = configure();
    if (rc) return 920 + rc;
    rc = start_and_wait();
    if (rc) return 930 + rc;
    for (volatile int i = 0; i < 300000; i++) ;   /* settle (see readback test) */

    const uint32_t bbox = FB_ADDR + 10u * STRIDE + 10u * 4u;
    uint32_t expect2 = cpu_sum(bbox, STRIDE, 21, 21);
    rc = scanout(bbox, STRIDE, 21, 21, &cnt, &cs);
    if (rc) return 950 - rc;
    if (cnt != 441) return 951;
    if (cs != expect2) return 952;

    return 0;
}
