/* Phase 1 coherency experiment: graphics accelerator attached in Chipyard.
 *
 * The rasterizer now writes pixels through the CPU's own memory path (SBUS ->
 * L2 -> DRAM) instead of a testbench dictionary. Two variants separate the
 * addressing question from the cache question:
 *
 *   B (cold)   : CPU never touches the framebuffer, then reads it.
 *                Every read misses L1 and reaches L2/DRAM, so this must show
 *                the GPU's pixels. Proves the write path lands in memory.
 *   A (warm)   : CPU pre-fills the same addresses with a sentinel (cached
 *                stores, lines live in L1), then reads without any invalidation.
 *                If this still returns the sentinel, the CPU is reading stale
 *                data - the "no hardware coherence" gap stated in
 *                docs/memory-model.md, now demonstrated rather than assumed.
 *
 * Exit code: 100 + 10*Bmatch + Amatch, where match means the draw left pixels the
 * CPU could read back. The region is 64x64 RGBA = 4096 words = 16 KiB, which fits
 * the 32 KiB L1D, so a stale read in variant A is meaningful rather than an
 * eviction accident. UART prints a summary and, on failure, the pixel-path
 * counters.
 */
#include <stdint.h>

#include "mmio.h"

#define GFX        0x8000L          /* wrapper register block */
#define G_CTRL     0x00
#define G_AWADDR   0x04
#define G_WDATA    0x08
#define G_WSTRB    0x0C
#define G_ARADDR   0x10
#define G_STATUS   0x14
#define G_RDATA    0x18
#define G_ID       0x1C
#define G_PIX      0x20
#define G_IRQ      0x24
#define G_PIXSTATE 0x28   /* [1:0] pixel FSM state, [2] pixBusy, [3] putLegal */
#define G_CNT_REQ  0x2C   /* AXI write requests taken from the accelerator */
#define G_CNT_TLA  0x30   /* PutFullData issued on TileLink */
#define G_CNT_TLD  0x34   /* TileLink responses acknowledged */

#define ST_WR_DONE (1u << 0)
#define ST_RD_DONE (1u << 1)
#define ST_WR_ERR  (1u << 2)
#define ST_RD_ERR  (1u << 3)

/* inner graphics_accel_axi register map */
#define I_VERSION   0x04
#define I_CTRL      0x10
#define I_STATUS    0x14
#define I_IRQ_EN    0x18
#define I_IRQ_ST    0x1C
#define I_FB_BASE   0x20
#define I_FB_STRIDE 0x24
#define I_FB_CFG    0x28
#define I_PIX_COUNT 0x2C
#define I_FB_WRITES 0x50
#define I_FB_DROPPED 0x54
#define I_FB_FAULT  0x58
#define I_START     1u
#define I_DONE      2u
#define I_ERR       4u

#define UART_TX (*(volatile uint32_t *)0x10020000u)
static unsigned tx;
static void uart_init(void) {
    *(volatile uint32_t *)0x10020018 = 4344u;
    *(volatile uint32_t *)0x10020008 = 1u;
}
static void putc_(char c) {
    while (*(volatile uint32_t *)0x10020000u & 0x80000000u) ;
    *(volatile uint32_t *)0x10020000u = (uint8_t)c;
    tx++;
}
static void puts_(const char *s) { while (*s) putc_(*s++); }
static void putu_(uint32_t v) {
    char b[12]; int n = 0;
    do { b[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    while (n) putc_(b[--n]);
}
static void puthex_(uint32_t v) {
    static const char h[] = "0123456789abcdef";
    for (int i = 28; i >= 0; i -= 4) putc_(h[(v >> i) & 0xF]);
}

static inline uint32_t rd(uint32_t off) { return reg_read32(GFX + off); }
static inline void wr(uint32_t off, uint32_t v) { reg_write32(GFX + off, v); }

static int wait_bit(uint32_t bit) {
    /* Deliberately tiny. A completed bridge transaction shows up within a few
     * polls; a large budget turns every failure into millions of wasted cycles,
     * and at ~48 us of sim per wall second that costs tens of minutes per run. */
    for (volatile int i = 0; i < 40; i++)
        if (rd(G_STATUS) & bit) return 0;
    return -1;
}

/* Program one register of the wrapped accelerator (AXI4-Lite over the bridge). */
static int axil_w(uint32_t addr, uint32_t data) {
    wr(G_AWADDR, addr); wr(G_WDATA, data); wr(G_WSTRB, 0xF);
    wr(G_CTRL, 1u);
    if (wait_bit(ST_WR_DONE)) return -1;
    return (rd(G_STATUS) & ST_WR_ERR) ? -2 : 0;
}

static int axil_r(uint32_t addr, uint32_t *out) {
    wr(G_ARADDR, addr);
    wr(G_CTRL, 2u);
    if (wait_bit(ST_RD_DONE)) return -1;
    if (rd(G_STATUS) & ST_RD_ERR) return -2;
    *out = rd(G_RDATA);
    return 0;
}

#define SCREEN   64
#define STRIDE   (SCREEN * 4)
#define FB       ((volatile uint32_t *)0x80100000u)   /* 16 KiB */
#define WORDS    (SCREEN * SCREEN)
#define SENTINEL 0xDEADBEEFu
#define COLOR    0xFF336699u
#define FP(v)    ((uint32_t)((int)(v) * 65536))

/* Called when a draw stalls: shows exactly how far the pixel path got.
 * req=0 means the bridge never accepted an AXI request (putLegal/state);
 * req>0, a=0 means TileLink refused to issue; a>0, d=0 means no response. */
static void dump_pixstate(void) {
    puts_("  st"); putu_(rd(G_PIXSTATE));
    puts_(" req"); putu_(rd(G_CNT_REQ));
    puts_(" a"); putu_(rd(G_CNT_TLA));
    puts_(" d"); putu_(rd(G_CNT_TLD));
    puts_(" px"); putu_(rd(G_PIX));
    puts_("\n");
}

/* Program once; the second draw only needs to re-arm and start. Reprogramming
 * all 14 registers per draw was most of the transaction count. */
static int configure(void) {
    if (axil_w(I_FB_BASE, (uint32_t)(uintptr_t)FB)) return 1;
    if (axil_w(I_FB_STRIDE, STRIDE)) return 2;
    if (axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN)) return 3;
    if (axil_w(0x48, COLOR)) return 5;                 /* COLOR */
    if (axil_w(0x30, FP(10))) return 6;                /* V0_X */
    if (axil_w(0x34, FP(10))) return 7;
    if (axil_w(0x38, FP(30))) return 8;
    if (axil_w(0x3C, FP(10))) return 9;
    if (axil_w(0x40, FP(10))) return 10;
    if (axil_w(0x44, FP(30))) return 11;
    return 0;
}

static int start_and_wait(void) {
    /* W1C first so a latch from a previous draw can't read as done, then arm the
     * completion interrupt. The wrapper mirrors the irq pin, so waiting costs one
     * MMIO read per poll instead of a serialized bridge transaction. */
    if (axil_w(I_IRQ_ST, 1u)) return 18;
    if (axil_w(I_IRQ_EN, 1u)) return 19;
    if (axil_w(I_CTRL, I_START)) return 12;

    for (volatile int i = 0; i < 600; i++)
        if (rd(G_IRQ) & 1u) return 0;
    return 16;                    /* completion never signalled */
}

__attribute__((unused)) static int draw(void) {
    int r = configure();
    if (r) return r;
    return start_and_wait();
}

/* The triangle spans rows 10..30, so only rows 8..32 need to be examined or
 * dirtied: 1600 words = 6.4 KiB, still inside the 32 KiB L1D, so a stale read in
 * variant A remains meaningful while touching 2.5x less memory. */
#define WIN_LO   (8 * SCREEN)
#define WIN_WORDS (25 * SCREEN)

static void scan(unsigned *ncolor, unsigned *nsent, uint32_t *mix) {
    unsigned c = 0, s = 0;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < WIN_WORDS; i++) {
        uint32_t v = FB[WIN_LO + i];
        if (mix) h = (h ^ v) * 16777619u;
        if (v == COLOR) c++;
        else if (v == SENTINEL) s++;
    }
    *ncolor = c;
    *nsent = s;
    *mix = h;
}

static int state_of(unsigned ncol, unsigned nsent) {
    if (ncol == 0 && nsent == WIN_WORDS) return 2;   /* nothing visible */
    if (ncol == 0) return 3;                        /* neither colour nor sentinel */
    return 1;                                       /* pixels visible */
}

/* Stage limiter: run with -DSTAGE=n to stop after stage n. Each run prints
 * "$finish at NNNus; walltime X s", so consecutive stages give a measured cost
 * per phase instead of another guess about where the cycles go. */
#ifndef STAGE
#define STAGE 99
#endif

int main(void) {
    uart_init();
    if (rd(G_ID) != 0x54475055u) { puts_("NOBRIDGE\n"); return 91; }

    uint32_t iv = 0;
    if (axil_r(I_VERSION, &iv) || iv != 2u) { puts_("BADVER\n"); return 92; }
    if (STAGE <= 1) return 711;

    puts_("S\n");

    int rc = configure();
    if (rc) return 200 + rc;
    if (STAGE <= 2) return 712;

    /* --- Variant B: cold read. CPU never touched these addresses. --- */
    int rb = start_and_wait();
    if (rb) {
        /* Exit code carries the diagnosis; printing would need a ~1.7M-cycle
         * UART drain.  200+step = bridge transaction failed (1-3 geometry,
         * 5 colour, 6-11 vertices, 12 START, 18/19 IRQ arm)
         *  300+mask = started but no completion; bit2 pixel requests accepted,
         *              bit1 TileLink issued, bit0 TileLink responded.
         *  500+mask  = irq fired but the accelerator wrote no pixels. */
        unsigned m = (rd(G_CNT_REQ) > 0) * 4 + (rd(G_CNT_TLA) > 0) * 2 +
                     (rd(G_CNT_TLD) > 0);
        if (rb == 16) return (rd(G_PIX) > 0) ? 300 + m : 500 + m;
        return 200 + rb;
    }
    if (STAGE <= 3) return 713;
    unsigned bcol, bsen; uint32_t bmix = 0;
#ifdef VERBOSE
    scan(&bcol, &bsen, &bmix);
#else
    scan(&bcol, &bsen, (uint32_t *)0);
#endif
    int bstate = state_of(bcol, bsen);
    if (STAGE <= 4) return 714;

    /* --- Variant A: CPU dirties L1 with a sentinel, GPU renders, CPU re-reads. --- */
    for (unsigned i = 0; i < WIN_WORDS; i++) FB[WIN_LO + i] = SENTINEL;
    __asm__ volatile("fence" ::: "memory");
    if (STAGE <= 5) return 715;
    int ra = start_and_wait();     /* registers already programmed */
    if (ra) return 400 + ra;                 /* second draw failed at bridge step */
    if (STAGE <= 6) return 716;

    unsigned acol, asen; uint32_t amix = 0;
#ifdef VERBOSE
    scan(&acol, &asen, &amix);
#else
    scan(&acol, &asen, (uint32_t *)0);
#endif
    int astate = state_of(acol, asen);

#ifdef VERBOSE
    uint32_t pix = rd(G_PIX);
    dump_pixstate();
    puts_("B"); putu_(bcol); puts_(" "); putu_(bsen);
    puts_(" A"); putu_(acol); puts_(" "); putu_(asen);
    puts_(" P"); putu_(pix);
    puts_(" H"); puthex_(bmix); puts_(" "); puthex_(amix);
    puts_("\n");
    for (volatile int i = 0; i < (int)(tx * 43450u + 20000u); i++) ;
#endif

    /* exit = 1000 + 10*bstate + astate
     *   state 1 = pixels visible to the CPU
     *   state 2 = the whole region reads back as the sentinel / nothing drawn
     *   state 3 = neither (unexpected content)
     * So 1011 means both variants saw fresh pixels, and 1012 means variant A
     * returned its own stale L1 lines - measured non-coherence. */
    return 1000 + bstate * 10 + astate;
}
