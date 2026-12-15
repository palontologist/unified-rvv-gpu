/* Cacheability timing probe: 1000 reads of one address, mcycle delta.
 * FIELD 0 = FB window 0x40000000 (TLTestRAM, UNCACHED regionType)
 * FIELD 1 = DRAM 0x80100000 (cacheable control)
 * FIELD 2 = MMIO graphics ID reg 0x801C (uncacheable control)
 * FIELD 3 = same as FIELD but returns read checksum instead of cycles.
 * Exit: return value itself for cycles (small), or packed tag90 for sum. */
#include <stdint.h>

#ifndef FIELD
#define FIELD 0
#endif

static inline uint64_t cyc(void) {
    uint64_t v;
    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    return v;
}

int main(void) {
    volatile uint32_t *p;
    switch (FIELD) {
    case 1: p = (volatile uint32_t *)0x80100000u; break;
    case 2: p = (volatile uint32_t *)0x801Cu; break;
    default: p = (volatile uint32_t *)0x40000000u; break;
    }
    *p = *p;                       /* warm: allocate if cacheable */
    __asm__ volatile("fence" ::: "memory");
    if (FIELD == 4) {
        /* Invalidate the FB line in L2, then time reads again: if latency
         * jumps toward MMIO (~14k), the line was L2-resident. */
        *(volatile uint64_t *)0x2010280u = (uint64_t)(uintptr_t)p;
        for (volatile int i = 0; i < 100000; i++) ;
    }
    uint32_t acc = 0;
    uint64_t a = cyc();
    for (int i = 0; i < 1000; i++) acc += *p;
    uint64_t b = cyc();
    __asm__ volatile("" :: "r"(acc) : "memory");
    if (FIELD == 3) return (int)((90u << 24) | (acc & 0xFFFFFFu));
    return (int)(b - a);
}
