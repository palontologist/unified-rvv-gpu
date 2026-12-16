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
    } else {
        int32_t got = k_vdot();
        int64_t exp = 0;
        for (int i = 0; i < N; i++) exp += (int64_t)A[i] * B[i];
        if (got != (int32_t)exp) return 850 + CASE;
        return 0;
    }
}
