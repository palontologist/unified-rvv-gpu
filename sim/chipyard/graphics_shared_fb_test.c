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

static int draw(void) {
    if (axil_w(I_FB_BASE, (uint32_t)(uintptr_t)FB)) return 1;
    if (axil_w(I_FB_STRIDE, STRIDE)) return 2;
    if (axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN)) return 3;
    if (axil_w(I_FB_WRITES, 0)) return 4;      /* no-op write, exercises path */
    if (axil_w(0x48, COLOR)) return 5;         /* COLOR */
    if (axil_w(0x30, FP(10))) return 6;
    if (axil_w(0x34, FP(10))) return 7;
    if (axil_w(0x38, FP(30))) return 8;
    if (axil_w(0x3C, FP(10))) return 9;
    if (axil_w(0x40, FP(10))) return 10;
    if (axil_w(0x44, FP(30))) return 11;
    /* Arm the completion interrupt before starting: the wrapper mirrors the pin,
     * so the wait loop below costs one MMIO read per poll instead of a bridge
     * transaction. W1C first so a latch from a previous draw can't read as done. */
    if (axil_w(I_IRQ_ST, 1u)) return 18;
    if (axil_w(I_IRQ_EN, 1u)) return 19;
    if (axil_w(I_CTRL, I_START)) return 12;

    /* Wait on the accelerator's irq pin as mirrored by the wrapper register: one
     * cheap MMIO read per poll. Polling I_STATUS instead meant a full bridge
     * transaction (several MMIO accesses plus its own wait loop) every iteration,
     * which is what made this test cost tens of millions of cycles. */
    unsigned saw_irq = 0;
    for (volatile int i = 0; i < 2000; i++) {
        if (rd(G_IRQ) & 1u) { saw_irq = 1; break; }
    }
    if (!saw_irq) return 16;          /* completion never signalled */

    uint32_t st;
    if (axil_r(I_STATUS, &st)) return 13;
    if (st & I_ERR) return 14;
    if (!(st & I_DONE)) return 15;

    /* clear the latched IRQ so the next draw can signal again */
    if (axil_w(I_IRQ_ST, 1u)) return 17;
    return 0;
}

/* Single pass, integer only. The previous version scanned twice and ran a
 * bit-by-bit CRC32 over 16 KiB (~2.6M cycles) plus a ~1.7M-cycle UART drain for
 * the summary - so a *successful* run timed out and looked identical to a hang. */
static void scan(unsigned *ncolor, unsigned *nsent, uint32_t *mix) {
    unsigned c = 0, s = 0;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < WORDS; i++) {
        uint32_t v = FB[i];
        if (mix) h = (h ^ v) * 16777619u;
        if (v == COLOR) c++;
        else if (v == SENTINEL) s++;
    }
    *ncolor = c;
    *nsent = s;
    *mix = h;
}

static int state_of(unsigned ncol, unsigned nsent) {
    if (ncol == 0 && nsent == WORDS) return 2;   /* nothing visible */
    if (ncol == 0) return 3;                     /* neither colour nor sentinel */
    return 1;                                    /* pixels visible */
}

int main(void) {
    uart_init();
    if (rd(G_ID) != 0x54475055u) { puts_("NOBRIDGE\n"); return 91; }

    uint32_t iv = 0;
    if (axil_r(I_VERSION, &iv) || iv != 2u) { puts_("BADVER\n"); return 92; }

    puts_("S\n");

    /* --- Variant B: cold read. CPU never touched these addresses. --- */
    int rb = draw();
    if (rb) {
        /* No UART here: printing would need a ~1.7M-cycle drain to flush and the
         * exit code carries the diagnosis for free.
         *   200+step  : a bridge transaction failed (step 1-3 geometry, 5 colour,
         *               6-11 vertices, 12 START, 13 poll fail, 14 bus error)
         *   300+mask  : the draw started but DONE never came. mask bit2 = pixel
         *               requests were accepted, bit1 = TileLink issued, bit0 =
         *               TileLink responded. */
        if (rb == 15) {
            unsigned m = (rd(G_CNT_REQ) > 0) * 4 + (rd(G_CNT_TLA) > 0) * 2 +
                         (rd(G_CNT_TLD) > 0);
            return 300 + m;
        }
        return 200 + rb;
    }
    unsigned bcol, bsen; uint32_t bmix = 0;
#ifdef VERBOSE
    scan(&bcol, &bsen, &bmix);
#else
    scan(&bcol, &bsen, (uint32_t *)0);
#endif
    int bstate = state_of(bcol, bsen);

    /* --- Variant A: CPU dirties L1 with a sentinel, GPU renders, CPU re-reads. --- */
    for (unsigned i = 0; i < WORDS; i++) FB[i] = SENTINEL;
    __asm__ volatile("fence" ::: "memory");
    int ra = draw();
    if (ra) return 400 + ra;                 /* second draw failed at bridge step */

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
