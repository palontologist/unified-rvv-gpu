/* Scalar CPU baseline for the ALU kernels (no accelerator touched).
 *
 * Runs on the Chipyard/Verilator DecodeKvRocketConfig (Rocket RV64GC) and
 * times plain scalar C implementations of the four kernels the accelerators
 * accelerate, so accelerator cycle counts can be compared against a CPU
 * baseline on the same harness, same core, same cycle counter:
 *
 *   CASE 0  matadd   i32   C[i] = A[i] + B[i],              N = 1024
 *   CASE 1  matmul   i32   C[m][n] = sum_k A[m][k]*B[k][n], 32x32x32
 *   CASE 2  dp4a     INT4  C[i] = dot8(pack(A[i]), pack(B[i])) signed nibbles
 *   CASE 3  gemv     INT4xINT8  Y[m] = sum_k W[m][k]*X[k],  M=64, K=256
 *
 * Methodology (mirrors decode_kv_perf_test.c):
 *  - Inputs are filled by a deterministic LCG *outside* every timed window,
 *    so the compiler cannot constant-fold the kernels.
 *  - Timing is mcycle around the kernel only, best-of-3 reps (min = least
 *    contended run).
 *  - Verification is untimed and independent in loop order/structure: the
 *    expected outputs are recomputed from the inputs and compared element
 *    by element; a uint32 checksum of the outputs is also reported.
 *  - Results travel in the htif exit code as (TAG << 24) | value, one
 *    metric per run, because the harness SimUART path is not usable for
 *    tables. FIELD selects the metric:
 *        FIELD 0 = cycles (best of 3)        tag 10+CASE
 *        FIELD 1 = output checksum (low 24)  tag 20+CASE
 *        FIELD 2 = first mismatch index+1    tag 30+CASE   (0 = pass)
 *    A verification failure on FIELD 0/1 runs exits 850+CASE instead.
 *
 * This is a scalar RV64 (rv64imac, -O2, lp64) baseline: no vector extension,
 * no accelerator. It is the denominator for any future speedup claim.
 */
#include <stdint.h>

#define N_ADD   1024
#define MM      32
#define N_DP    1024
#define GEMV_M  64
#define GEMV_K  256
#define GEMV_WPRD (GEMV_K / 8)          /* packed INT4 words per row */

static int32_t  A[2048];
static int32_t  B[2048];
static int32_t  C[2048];
static int32_t  E[2048];                /* expected outputs (verification) */
static int8_t   Xv[GEMV_K];

static inline uint64_t cyc(void) {
    uint64_t v;
    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    return v;
}

/* Deterministic fill: values in [-50, 50] keep i32 products/sums exact. */
static uint32_t lcg_state;
static uint32_t lcg_next(void) {
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return lcg_state >> 8;
}
static void fill_inputs(void) {
    lcg_state = 0x12345678u;
    for (int i = 0; i < 2048; i++) A[i] = (int32_t)(lcg_next() % 101u) - 50;
    for (int i = 0; i < 2048; i++) B[i] = (int32_t)(lcg_next() % 101u) - 50;
    for (int k = 0; k < GEMV_K; k++) Xv[k] = (int8_t)((k % 7) - 3);
    __asm__ volatile("fence" ::: "memory");
}

static inline int32_t sext4(uint32_t nib) {
    nib &= 0xFu;
    return (nib & 0x8u) ? (int32_t)nib - 16 : (int32_t)nib;
}

/* ---- scalar kernels (timed) ---- */

__attribute__((noinline)) static void k_matadd(void) {
    for (int i = 0; i < N_ADD; i++) C[i] = A[i] + B[i];
}

__attribute__((noinline)) static void k_matmul(void) {
    for (int m = 0; m < MM; m++)
        for (int n = 0; n < MM; n++) {
            int32_t acc = 0;
            for (int k = 0; k < MM; k++)
                acc += A[m * MM + k] * B[k * MM + n];
            C[m * MM + n] = acc;
        }
}

__attribute__((noinline)) static void k_dp4a(void) {
    /* A/B here hold packed words: 8 signed INT4 nibbles each. */
    for (int i = 0; i < N_DP; i++) {
        uint32_t a = (uint32_t)A[i], b = (uint32_t)B[i];
        int32_t acc = 0;
        for (int j = 0; j < 8; j++)
            acc += sext4(a >> (4 * j)) * sext4(b >> (4 * j));
        C[i] = acc;
    }
}

__attribute__((noinline)) static void k_gemv(void) {
    /* A holds packed INT4 weights, GEMV_WPRD words per row. */
    for (int m = 0; m < GEMV_M; m++) {
        int32_t acc = 0;
        for (int w = 0; w < GEMV_WPRD; w++) {
            uint32_t word = (uint32_t)A[m * GEMV_WPRD + w];
            for (int j = 0; j < 8; j++)
                acc += sext4(word >> (4 * j)) * (int32_t)Xv[w * 8 + j];
        }
        C[m] = acc;
    }
}

/* ---- untimed verification (independent loop order where it matters) ---- */

static uint32_t checksum_of(const int32_t *v, int n) {
    uint32_t s = 0;
    for (int i = 0; i < n; i++) s += (uint32_t)v[i];
    return s;
}

/* Returns first mismatch index, or -1 when outputs match expected. */
static int verify(int kase) {
    switch (kase) {
    case 0:
        for (int i = N_ADD - 1; i >= 0; i--)    /* reverse traversal */
            if (C[i] != A[i] + B[i]) return i;
        return -1;
    case 1:
        for (int i = 0; i < MM * MM; i++) E[i] = 0;
        for (int m = 0; m < MM; m++)            /* ikj order (timed: ijk) */
            for (int k = 0; k < MM; k++) {
                int32_t aik = A[m * MM + k];
                for (int n = 0; n < MM; n++)
                    E[m * MM + n] += aik * B[k * MM + n];
            }
        for (int i = 0; i < MM * MM; i++)
            if (C[i] != E[i]) return i;
        return -1;
    case 2:
        for (int i = 0; i < N_DP; i++) {
            uint32_t a = (uint32_t)A[i], b = (uint32_t)B[i];
            int32_t acc = 0;
            for (int j = 7; j >= 0; j--) {      /* reverse nibble order */
                int32_t av = (int32_t)((a >> (4 * j)) & 0xFu);
                int32_t bv = (int32_t)((b >> (4 * j)) & 0xFu);
                if (av & 8) av -= 16;
                if (bv & 8) bv -= 16;
                acc += av * bv;
            }
            if (C[i] != acc) return i;
        }
        return -1;
    default:
        for (int m = 0; m < GEMV_M; m++) {
            int32_t acc = 0;
            for (int k = 0; k < GEMV_K; k++) {
                uint32_t word = (uint32_t)A[m * GEMV_WPRD + (k >> 3)];
                int32_t wv = (int32_t)((word >> (4 * (k & 7))) & 0xFu);
                if (wv & 8) wv -= 16;
                acc += wv * (int32_t)Xv[k];
            }
            if (C[m] != acc) return m;
        }
        return -1;
    }
}

static int out_len(int kase) {
    switch (kase) {
    case 0: return N_ADD;
    case 1: return MM * MM;
    case 2: return N_DP;
    default: return GEMV_M;
    }
}

static void run_kernel(int kase) {
    switch (kase) {
    case 0: k_matadd(); break;
    case 1: k_matmul(); break;
    case 2: k_dp4a();   break;
    default: k_gemv();  break;
    }
}

#ifndef CASE
#define CASE 0
#endif
#ifndef FIELD
#define FIELD 0
#endif

#define MAXVAL 0x00FFFFFFu
static uint32_t pack(uint32_t tag, uint64_t value) {
    if (value > MAXVAL) value = MAXVAL;   /* clamped: driver flags it */
    return (tag << 24) | (uint32_t)value;
}

int main(void) {
    fill_inputs();

    /* Best-of-3 timed reps. Warm-up rep first: caches/TLB settle outside
     * the window that counts. */
    run_kernel(CASE);
    uint64_t best = ~0ull;
    for (int r = 0; r < 3; r++) {
        uint64_t a = cyc();
        run_kernel(CASE);
        uint64_t b = cyc();
        if (b - a < best) best = b - a;
    }

    /* Untimed verification after timing. Computing (and sinking) the
     * checksum unconditionally keeps the timed kernel loads/stores live
     * even in FIELD 0 builds, so -O2 cannot delete the work. */
    int bad = verify(CASE);
    uint32_t sum = checksum_of(C, out_len(CASE));
    __asm__ volatile("" :: "r"(sum), "r"(best) : "memory");

    if (FIELD == 2)
        return (int)pack(30u + CASE, bad < 0 ? 0u : (uint64_t)(bad + 1));
    if (bad >= 0)
        return 850 + CASE;                /* plain failure code, not packed */
    if (FIELD == 1)
        /* Checksum field wraps at 24 bits (not clamped): comparable across
         * implementations as long as all report sum & 0xFFFFFF. */
        return (int)((20u + CASE) << 24 | (sum & MAXVAL));
    return (int)pack(10u + CASE, best);
}
