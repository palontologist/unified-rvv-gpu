/* IRQ delivery test for the graphics accelerator in the Chipyard SoC.
 *
 * Sequence (each stage encoded in the exit code):
 *   0x10        wrapper ID mismatch
 *   0x2X        draw failed at sub-step X
 *   0x31/0x32   IRQ_ENABLE write / IRQ_STATUS clear failed
 *   0x33        irq pin did not assert after IRQ_ENABLE
 *   0x34        no PLIC pending source
 *   0x35        no trap delivered
 *   0x36        claimed source mismatch
 *   0x37        irq pin did not clear after W1C
 *   0x100|src   PASS: src is the PLIC source, trap taken, claimed, cleared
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
#define G_PIX      0x20
#define G_IRQ      0x24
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
#define I_DONE      2u

/* PLIC (SiFive layout, from the generated device tree) */
#define PLIC_BASE   0x0c000000u
#define PLIC_PRIO(n) (PLIC_BASE + 4u * (n))
#define PLIC_PENDING (PLIC_BASE + 0x1000u)
#define PLIC_ENABLE0 (PLIC_BASE + 0x2000u)   /* context 0 = hart0 M-mode */
#define PLIC_THRESH0 (PLIC_BASE + 0x200000u)
#define PLIC_CLAIM0  (PLIC_BASE + 0x200004u)

/* SimUART markers (same setup as decode_kv_perf_test.c): stage letters
 * localize a hang/assertion to a phase; drain before exit so TX completes. */
#define UART        0x10020000u
static unsigned tx_chars;
static void uart_putc_(char c) {
    while (*(volatile uint32_t *)(UART + 0x00) & 0x80000000u) ;
    *(volatile uint32_t *)(UART + 0x00) = (uint8_t)c;
    tx_chars++;
}
static void uart_stage(char c) { uart_putc_(c); }
static void uart_drain(void) {
    uint64_t v;
    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    uint64_t deadline = v + (uint64_t)tx_chars * 10ull * 4345ull + 20000ull;
    tx_chars = 0;
    for (;;) { __asm__ volatile("csrr %0, mcycle" : "=r"(v)); if (v >= deadline) break; }
}

static volatile uint32_t trap_count;
static volatile uint32_t claimed;
static volatile uint32_t trap_cause;

void __attribute__((interrupt("machine"), aligned(4))) trap_handler(void) {
    /* RV64 mcause is 64-bit: interrupt bit is bit63, code in low bits.
     * Reading into uint32_t truncates 0x800000000000000B to 0x0B and the
     * MEI check never matches (found 2026-12-15: handler re-trapped
     * forever without claiming). Use uint64_t. */
    uint64_t cause;
    __asm__ volatile("csrr %0, mcause" : "=r"(cause));
    trap_cause = (uint32_t)cause;
    if (cause == 0x800000000000000BULL) { /* machine external interrupt */
        uint32_t c = *(volatile uint32_t *)PLIC_CLAIM0;
        claimed = c;
        trap_count++;
        uart_putc_('T');
        /* Disarm so a stuck cause cannot re-trap: no MMIO in trap context. */
        *(volatile uint32_t *)PLIC_ENABLE0 = 0u;
        *(volatile uint32_t *)PLIC_CLAIM0 = c; /* complete */
    }
}

static inline uint32_t rd(uint32_t off) { return reg_read32(GFX + off); }
static inline void wr(uint32_t off, uint32_t v) { reg_write32(GFX + off, v); }

static int wait_bit(uint32_t bit) {
    /* Tiny budget, same lesson as graphics_shared_fb_test.c: a completed
     * bridge transaction shows within a few polls; a large budget turns
     * every failure into tens of minutes of wall time at ~48 us-sim/s. */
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

static int axil_r(uint32_t addr, uint32_t *out) {
    wr(G_ARADDR, addr);
    wr(G_CTRL, 2u);
    if (wait_bit(ST_RD_DONE)) return -1;
    if (rd(G_STATUS) & ST_RD_ERR) return -2;
    *out = rd(G_RDATA);
    return 0;
}

#define SCREEN 64
#define STRIDE (SCREEN * 4)
#define FB     ((volatile uint32_t *)0x80100000u)
#define COLOR  0xFF336699u
#define FP(v)  ((uint32_t)((int)(v) * 65536))

/* Same draw sequence as graphics_shared_fb_test.c (verified working). */
static int draw(void) {
    if (axil_w(I_FB_BASE, (uint32_t)(uintptr_t)FB)) return 1;
    if (axil_w(I_FB_STRIDE, STRIDE)) return 2;
    if (axil_w(I_FB_CFG, (SCREEN << 16) | SCREEN)) return 3;
    if (axil_w(0x48, COLOR)) return 4;
    if (axil_w(0x30, FP(10))) return 5;
    if (axil_w(0x34, FP(10))) return 6;
    if (axil_w(0x38, FP(30))) return 7;
    if (axil_w(0x3C, FP(10))) return 8;
    if (axil_w(0x40, FP(10))) return 9;
    if (axil_w(0x44, FP(30))) return 10;
    /* Clear any stale latch, arm the completion IRQ, start, then poll the
     * mirrored irq pin (one MMIO read per poll) instead of serialized
     * bridge reads of I_STATUS — the shared_fb pattern. The pin stays
     * asserted (DONE latched) until the W1C in main step 5. */
    if (axil_w(I_IRQ_ST, 1)) return 14;
    if (axil_w(I_IRQ_EN, 1)) return 15;
    if (axil_w(I_CTRL, I_START)) return 11;

    for (volatile int i = 0; i < 600; i++)
        if (rd(G_IRQ) & 1u) return 0;
    return 16;                    /* completion never signalled */
}

int main(void) {
    *(volatile uint32_t *)(UART + 0x18) = 4344u;   /* div 115200 at 500 MHz SoC / 100 MHz adapter */
    *(volatile uint32_t *)(UART + 0x08) = 1u;      /* txen */
    if (rd(G_ID) != 0x54475055u) return 0x10;

    /* 1. Draw first, on the verified path. */
    uart_stage('A');
    int dr = draw();
    uart_stage('B');
    if (dr) { uart_drain(); return 0x20 | dr; }

    /* 2. Enable the accelerator IRQ; the pin should assert (DONE is latched). */
    if (axil_w(I_IRQ_EN, 1)) return 0x31;
    uint32_t pin = rd(G_IRQ) & 1u;
    uart_stage('C');
    if (!pin) { uart_drain(); return 0x33; }

    /* 3. The line should now be pending in the PLIC. */
    uint32_t pend = *(volatile uint32_t *)PLIC_PENDING;
    int src = 0;
    for (int i = 1; i < 32; i++) if (pend & (1u << i)) { src = i; break; }
    uart_stage('D');
    if (!src) { uart_drain(); return 0x34; }

    /* 4. Enable it and take a real trap. */
    __asm__ volatile("csrw mtvec, %0" :: "r"((uintptr_t)&trap_handler));
    __asm__ volatile("csrs mie, %0" :: "r"(1u << 11));    /* MEIE */
    *(volatile uint32_t *)PLIC_PRIO(src) = 1u;
    *(volatile uint32_t *)PLIC_ENABLE0 = 1u << src;
    *(volatile uint32_t *)PLIC_THRESH0 = 0u;
    __asm__ volatile("csrs mstatus, %0" :: "r"(1u << 3)); /* MIE */
    uart_stage('F');

    for (volatile int i = 0; i < 200000 && !trap_count; i++) ;
    __asm__ volatile("csrc mstatus, %0" :: "r"(1u << 3));

    uart_stage('E');
    if (!trap_count) { uart_drain(); return 0x35; }
    if (claimed != (uint32_t)src) { uart_drain(); return 0x36; }

    /* 5. W1C the accelerator cause from thread context; the pin must drop. */
    if (axil_w(I_IRQ_ST, 1)) return 0x32;
    if (rd(G_IRQ) & 1u) { uart_drain(); return 0x37; }

    uart_stage('P');
    uart_drain();
    return 0x100 | src;
}
