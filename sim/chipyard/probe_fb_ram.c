/* Probe: CPU store/load round-trip to the uncached framebuffer RAM at
 * 0x40000000 (GraphicsUncachedRocketConfig). Exit code:
 *   0     = store/readback match on all probe words
 *   100+i = mismatch at word i (value in low bits via tag 90 when FIELD=1)
 * Build with FIELD=0 (pass/fail) or FIELD=1 (return word0 value). */
#include <stdint.h>

#ifndef FIELD
#define FIELD 0
#endif

#define FB ((volatile uint32_t *)0x40000000u)

int main(void) {
    uint32_t pat[4] = {0xDEADBEEFu, 0x12345678u, 0x00000001u, 0xFF336699u};
    for (int i = 0; i < 4; i++) FB[i] = pat[i];
    __asm__ volatile("fence" ::: "memory");
    for (int i = 0; i < 4; i++) {
        uint32_t v = FB[i];
        if (FIELD == 1) return (int)((90u << 24) | (v & 0xFFFFFFu));
        if (v != pat[i]) return 100 + i;
    }
    return 0;
}
