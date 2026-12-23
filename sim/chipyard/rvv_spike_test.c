/* RVV functional spike: standard RVV 1.0 kernels verified against scalar.
 *
 * Runs bare-metal on any RV64GCV host: Spike (--isa=rv64gcv) for functional
 * verification, and the Ara/Rocket Verilator config (VLEN=4096) for RTL.
 * The same ELF must pass at multiple VLENs (vector-length agnostic):
 * strip-mining via vsetvl keeps the code VLEN-independent; compile with
 * -march=rv64gcv_zvl128b (minimum VLEN 128b) and run anywhere >= that.
 *
 * Kernels:
 *   CASE 0  vadd.i32   C[i] = A[i] + B[i],            N=1000
 *   CASE 1  vmul+redsum.i32  sum_i A[i]*B[i],         N=1000
 * Expected values are computed scalarly in the same binary (untimed),
 * so this is a self-checking functional test, not just a smoke run.
 *
 * Exit codes (htif via crt0.S):
 *   FIELD 0 (default): 0 = PASS
 *   FIELD 1: packed (90<<24) | (vlenb & 0xFFFFFF)  -- report VLEN in bytes
 *   850+CASE = mismatch, 910 = vector config fault (illegal instr trap
 *              would surface as a spike/verilator trap instead)
 */
#include <stdint.h>
#include <riscv_vector.h>

#define N 1000

#ifndef CASE
#define CASE 0
#endif
#ifndef FIELD
#define FIELD 0
#endif

static int32_t A[N];
static int32_t B[N];
static int32_t C[N];

static uint32_t lcg_state;
static uint32_t lcg_next(void) {
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return lcg_state >> 8;
}

static void fill_inputs(void) {
    lcg_state = 0x2545F491u;
    for (int i = 0; i < N; i++) A[i] = (int32_t)(lcg_next() % 201u) - 100;
    for (int i = 0; i < N; i++) B[i] = (int32_t)(lcg_next() % 201u) - 100;
    __asm__ volatile("fence" ::: "memory");
}

static void k_vadd(void) {
    for (size_t vl, i = 0; i < N; i += vl) {
        vl = __riscv_vsetvl_e32m1(N - i);
        vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
        vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
        vint32m1_t vc = __riscv_vadd_vv_i32m1(va, vb, vl);
        __riscv_vse32_v_i32m1(&C[i], vc, vl);
    }
}

static int32_t k_vdot(void) {
    vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, 1);
    for (size_t vl, i = 0; i < N; i += vl) {
        vl = __riscv_vsetvl_e32m1(N - i);
        vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
        vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
        vint32m1_t prod = __riscv_vmul_vv_i32m1(va, vb, vl);
        /* _vs intrinsic: (source vector, scalar-carrying vector, vl);
         * result element 0 = scalar + sum(source). Order matters. */
        acc = __riscv_vredsum_vs_i32m1_i32m1(prod, acc, vl);
    }
    return __riscv_vmv_x_s_i32m1_i32(acc);
}

int main(void) {
    /* Vector unit enable: mstatus.VS = Initial (bits 10:9 = 01). Without
     * this, vector instructions trap illegal-instruction at reset state
     * (observed on Spike: mtvec=0 fetch-fault loop). */
    __asm__ volatile("csrs mstatus, %0" :: "r"(1UL << 9));
    fill_inputs();

    if (FIELD == 1) {
        uint64_t vlenb;
        __asm__ volatile("csrr %0, vlenb" : "=r"(vlenb));
        return (int)vlenb;   /* plain: spike prints tohost=(ret<<1)|1 */
    }

    if (CASE == 0) {
        k_vadd();
        for (int i = 0; i < N; i++)
            if (C[i] != A[i] + B[i]) return 850 + CASE;
        return 0;
    } else if (CASE == 10) {
        /* Is the reduction itself wrong on this data? Compare vredsum(C)
         * against the scalar sum of the same memory contents. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, vmax);
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
            acc = __riscv_vmacc_vv_i32m1_tu(acc, va, vb, vl);
        }
        __riscv_vse32_v_i32m1(&C[0], acc, vmax);
        __asm__ volatile("fence" ::: "memory");
        int64_t s = 0;
        for (size_t e = 0; e < vmax; e++) s += C[e];
        vint32m1_t acc2 = __riscv_vle32_v_i32m1(&C[0], vmax);
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(acc2, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        if (got != (int32_t)s) return 850 + CASE;
        return 0;
    } else if (CASE == 9) {
        /* Store->load consistency: vector store a pattern, fence, vector
         * load it back. If this fails, the reduction cases were reading
         * stale data after a vector store, not a reduction bug. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t va = __riscv_vmv_v_x_i32m1(12345, vmax);
        __riscv_vse32_v_i32m1(&C[0], va, vmax);
        __asm__ volatile("fence" ::: "memory");
        vint32m1_t vb = __riscv_vle32_v_i32m1(&C[0], vmax);
        __riscv_vse32_v_i32m1(&C[vmax], vb, vmax);
        for (size_t e = 0; e < vmax; e++)
            if (C[vmax + e] != 12345) return 850 + CASE;
        return 0;
    } else if (CASE == 8) {
        /* Magnitude test: load large values, reduce. Discriminates a
         * reduction-tree width bug from producer-provenance issues. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        static int32_t L[4096];
        for (size_t i = 0; i < vmax; i++) L[i] = (int32_t)((i + 1) * 100000);
        vint32m1_t va = __riscv_vle32_v_i32m1(&L[0], vmax);
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(va, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        int64_t exp = 0;
        for (size_t i = 0; i < vmax; i++) exp += L[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    } else if (CASE == 7) {
        /* Isolate reduce-after-load: no math, just load then reduce. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t va = __riscv_vle32_v_i32m1(&A[0], vmax);
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(va, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        int64_t exp = 0;
        for (size_t i = 0; i < vmax; i++) exp += A[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    } else if (CASE == 6) {
        /* Hazard test: vmacc accumulate, force a memory round-trip, then
         * reduce. Pass => the dot2 failure is a mul->reduce RAW hazard. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, vmax);
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
            acc = __riscv_vmacc_vv_i32m1_tu(acc, va, vb, vl);
        }
        __riscv_vse32_v_i32m1(&C[0], acc, vmax);
        __asm__ volatile("fence" ::: "memory");
        vint32m1_t acc2 = __riscv_vle32_v_i32m1(&C[0], vmax);
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(acc2, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        int64_t exp = 0;
        for (int i = 0; i < N; i++) exp += (int64_t)A[i] * B[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    } else if (CASE == 5) {
        /* Isolate vmacc: accumulate products element-wise, store, check. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, vmax);
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
            acc = __riscv_vmacc_vv_i32m1_tu(acc, va, vb, vl);
        }
        __riscv_vse32_v_i32m1(&C[0], acc, vmax);
        for (size_t e = 0; e < vmax; e++) {
            int64_t exp = 0;
            for (size_t i = 0; i < N; i += vmax) {
                size_t vl = (N - i < vmax) ? (N - i) : vmax;
                if (e < vl) exp += (int64_t)A[i + e] * B[i + e];
            }
            if (C[e] != (int32_t)exp) return 850 + CASE;
        }
        return 0;
    } else if (CASE == 3) {
        /* Isolate vmul: elementwise product, no reduction. */
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
            vint32m1_t vc = __riscv_vmul_vv_i32m1(va, vb, vl);
            __riscv_vse32_v_i32m1(&C[i], vc, vl);
        }
        for (int i = 0; i < N; i++)
            if (C[i] != A[i] * B[i]) return 850 + CASE;
        return 0;
    } else if (CASE == 4) {
        /* Isolate vredsum: accumulate A (vadd only), one final reduction. */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, vmax);
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            acc = __riscv_vadd_vv_i32m1_tu(acc, acc, va, vl);
        }
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(acc, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        int64_t exp = 0;
        for (int i = 0; i < N; i++) exp += A[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    } else if (CASE == 2) {
        /* Robust VLA dot: accumulate vector partial sums across strip-mined
         * iterations, single final reduction. Avoids chaining vredsum with a
         * shrinking vl (the pattern that failed on Ara VLEN=4096 while
         * passing on Spike). */
        size_t vmax = __riscv_vsetvlmax_e32m1();
        vint32m1_t acc = __riscv_vmv_v_x_i32m1(0, vmax);
        for (size_t vl, i = 0; i < N; i += vl) {
            vl = __riscv_vsetvl_e32m1(N - i);
            vint32m1_t va = __riscv_vle32_v_i32m1(&A[i], vl);
            vint32m1_t vb = __riscv_vle32_v_i32m1(&B[i], vl);
            acc = __riscv_vmacc_vv_i32m1_tu(acc, va, vb, vl);
        }
        vint32m1_t zero = __riscv_vmv_v_x_i32m1(0, vmax);
        vint32m1_t red = __riscv_vredsum_vs_i32m1_i32m1(acc, zero, vmax);
        int32_t got = __riscv_vmv_x_s_i32m1_i32(red);
        int64_t exp = 0;
        for (int i = 0; i < N; i++) exp += (int64_t)A[i] * B[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    } else {
        int32_t got = k_vdot();
        int64_t exp = 0;
        for (int i = 0; i < N; i++) exp += (int64_t)A[i] * B[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    }
}
