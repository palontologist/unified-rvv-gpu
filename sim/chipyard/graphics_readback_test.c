/* MMIO readback-window test: CPU reads framebuffer pixels through the
 * graphics wrapper instead of direct loads.
 *
 * Sequence:
 *   1. configure(COLOR) + draw; direct CPU probe must see COLOR (sanity).
 *   2. CPU stores SENTINEL to the 6 probe pixels; fence.
 *   3. configure(COLOR2) + draw again (device content now COLOR2).
 *   4. Direct CPU probe: stale SENTINEL expected on non-coherent hosts
 *      (state 2; state 1 if the host happens to be coherent here).
 *   5. MMIO readback of the same 6 pixels through the wrapper window:
 *      must see COLOR2 regardless of CPU cache state.
 *   6. MMIO readback of 3 outside-triangle pixels: must NOT be COLOR2.
 *
 * Exit code: 6000 + direct_state*100 + mmio_state*10 + outside_bad
 *   direct_state: 1 = fresh, 2 = stale sentinel, 3 = unexpected
 *   mmio_state:   1 = all 6 COLOR2, 2 = none, 3 = partial
 *   outside_bad:  1 if any outside pixel reads COLOR2
 * Pass criterion: mmio_state == 1 and outside_bad == 0 (direct may be 2).
 * On GraphicsRocketConfig (DRAM) expected: 6210. On the MBUS uncached
 * config the direct state may also be 1 (6110) — mmio_state is the claim.
 *
 * Build with -DFB_ADDR=0x40000000u for the uncached-window config;
 * default FB is DRAM at 0x80100000u.
 */
#include <stdint.h>

#include "mmio.h"

#define GFX        0x8000L
#define G_CTRL     0x00
#define G_AWADDR   0x04
#define G_WDATA    0x08
#define G_WSTRB    0x0C
#define G_ARADDR   0x10
#define G_STATUS   0x14
#define G_RDATA    0x18
#define G_ID       0x1C
#define G_IRQ      0x24
#define G_RB_ADDR  0x38
#define G_RB_CTRL  0x3C
#define G_RB_STAT  0x40
#define G_RB_DATA  0x44
#define ST_WR_DONE (1u << 0)
#define ST_RD_DONE (1u << 1)
#define ST_WR_ERR  (1u << 2)
#define ST_RD_ERR  (1u << 3)

#define I_CTRL      0x10
#define I_STATUS    0x14
#define I_IRQ_EN    0x18
#define I_IRQ_ST    0x1C
#define I_FB_BASE   0x20
#define I_FB_STRIDE 0x24
#define I_FB_CFG    0x28
#define I_START     1u

static inline uint32_t rd(uint32_t off) { return reg_read32(GFX + off); }
static inline void wr(uint32_t off, uint32_t v) { reg_write32(GFX + off, v); }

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

#define SCREEN   64
#define STRIDE   (SCREEN * 4)
#ifndef FB_ADDR
#define FB_ADDR  0x80100000u
#endif
#define FB       ((volatile uint32_t *)FB_ADDR)
#define SENTINEL 0xDEADBEEFu
#define COLOR    0xFF336699u
#define COLOR2   0xAABBCCDDu
#define FP(v)    ((uint32_t)((int)(v) * 65536))

static int configure(uint32_t color) {
    if (axil_w(I_FB_BASE, (uint32_t)(uintptr_t)FB)) return 1;
    if (axil_w(I_FB_STRIDE, STRIDE)) return 2;
    if (axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN)) return 3;
    if (axil_w(0x48, color)) return 5;
    if (axil_w(0x30, FP(10))) return 6;
    if (axil_w(0x34, FP(10))) return 7;
    if (axil_w(0x38, FP(30))) return 8;
    if (axil_w(0x3C, FP(10))) return 9;
    if (axil_w(0x40, FP(10))) return 10;
    if (axil_w(0x44, FP(30))) return 11;
    return 0;
}

static int start_and_wait(void) {
    if (axil_w(I_IRQ_ST, 1u)) return 18;
    if (axil_w(I_IRQ_EN, 1u)) return 19;
    if (axil_w(I_CTRL, I_START)) return 12;
    for (volatile int i = 0; i < 600; i++)
        if (rd(G_IRQ) & 1u) return 0;
    return 16;
}

static const unsigned IN[6]  = { 12*64+12, 20*64+15, 14*64+20, 11*64+11,
                                 12*64+20, 25*64+12 };
static const unsigned OUT[3] = { 55*64+55, 60*64+10, 5*64+5 };

/* Direct CPU-load probe: returns a 6-bit mask (bit i = probe i reads
 * `color` via a plain load). */
static unsigned probe_direct_mask(uint32_t color) {
    unsigned mask = 0;
    for (unsigned i = 0; i < 6; i++)
        if (FB[IN[i]] == color) mask |= 1u << i;
    return mask;
}
static int probe_direct(int prefilled, uint32_t color) {
    unsigned fresh = 0, stale = 0;
    for (unsigned i = 0; i < 6; i++) {
        uint32_t v = FB[IN[i]];
        if (v == color) fresh++;
        else if (prefilled && v == SENTINEL) stale++;
    }
    for (unsigned i = 0; i < 3; i++)
        if (FB[OUT[i]] == color) return 3;
    if (fresh == 6) return 1;
    if (prefilled && stale == 6) return 2;
    return 3;
}

/* One MMIO-window readback. Returns 0 on success. */
static int mmio_readback(uint32_t byte_addr, uint32_t *out) {
    wr(G_RB_ADDR, byte_addr);
    wr(G_RB_CTRL, 1u);
    for (volatile int i = 0; i < 10000; i++) {
        uint32_t st = rd(G_RB_STAT);
        if (st & 1u) {                       /* done */
            if (st & 2u) return -2;          /* error */
            *out = rd(G_RB_DATA);
            return 0;
        }
    }
    return -1;
}

int main(void) {
    if (rd(G_ID) != 0x54475055u) return 910;

    int rc = configure(COLOR);
    if (rc) return 920 + rc;
    rc = start_and_wait();
    if (rc) return 930 + rc;
    /* Settle: the block DONE/IRQ can fire while pixel writes are still
     * draining (measured: pin at 441 of 661 writes). A draw takes
     * ~10-20k cycles; spin ~1.5M cycles so probes never race the raster. */
    for (volatile int i = 0; i < 300000; i++) ;
    int sane = probe_direct(0, COLOR);
    if (sane != 1) return 940 + sane;        /* first draw not visible at all */

    for (unsigned i = 0; i < 6; i++) FB[IN[i]] = SENTINEL;
    __asm__ volatile("fence" ::: "memory");

    rc = configure(COLOR2);
    if (rc) return 950 + rc;
    rc = start_and_wait();
    if (rc) return 960 + rc;
    for (volatile int i = 0; i < 300000; i++) ;   /* settle, as above */

    int dstate = probe_direct(1, COLOR2);
    unsigned dmask = probe_direct_mask(COLOR2);

    unsigned fresh2 = 0, bad_out = 0, mmask = 0;
    for (unsigned i = 0; i < 6; i++) {
        uint32_t v = 0;
        if (mmio_readback((uint32_t)(uintptr_t)&FB[IN[i]], &v)) return 970;
        if (v == COLOR2) { fresh2++; mmask |= 1u << i; }
    }
    for (unsigned i = 0; i < 3; i++) {
        uint32_t v = 0;
        if (mmio_readback((uint32_t)(uintptr_t)&FB[OUT[i]], &v)) return 971;
        if (v == COLOR2) bad_out = 1;
    }
    int mstate = (fresh2 == 6) ? 1 : (fresh2 == 0 ? 2 : 3);
    (void)dstate; (void)mstate;
    /* exit = 10000 + mmask*100 + dmask*10 + outside_bad
     * Pass: mmask == 63 (0b111111) and outside_bad == 0. */
    return 10000 + (int)mmask * 100 + (int)dmask * 10 + (int)bad_out;
}
