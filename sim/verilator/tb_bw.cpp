// Bandwidth probe for decode_kv_top DMA: measures cycles/beat against
// response latency and the DMA_MAX_OUTSTANDING elaboration parameter.
// Usage: ./tb_bw <latency_cycles> <beats>
#include "Vdecode_kv_top.h"
#include "verilated.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

static const int PIPE_MAX = 200;

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    int lat = argc > 1 ? std::atoi(argv[1]) : 20;
    int beats = argc > 2 ? std::atoi(argv[2]) : 2048;
    if (lat < 1) lat = 1;
    if (lat > PIPE_MAX) lat = PIPE_MAX;
    if (beats < 1) beats = 1;
    if (beats > 4096) beats = 4096;   // scratchpad depth

    Vdecode_kv_top* top = new Vdecode_kv_top;

    std::array<bool, PIPE_MAX> pv{};      // response pipeline valid
    uint64_t cycles = 0, reqs = 0, rsps = 0, max_inflight = 0;

    auto tick = [&]() {
        top->clk = 0;
        top->eval();

        top->clk = 1;
        bool req_fire = top->mem_req_valid && top->mem_req_ready;
        if (req_fire) reqs++;
        if (pv[lat - 1]) rsps++;
        if (reqs - rsps > max_inflight) max_inflight = reqs - rsps;

        top->mem_rsp_valid = pv[lat - 1] ? 1 : 0;
        top->mem_rsp_rdata[0] = pv[lat - 1] ? 0x11111111u : 0u;
        top->mem_rsp_rdata[1] = 0;
        top->mem_rsp_rdata[2] = 0;
        top->mem_rsp_rdata[3] = 0;

        for (int i = lat - 1; i > 0; --i) pv[i] = pv[i - 1];
        pv[0] = req_fire;

        top->mem_req_ready = 1;
        top->eval();
        cycles++;
    };

    top->reset = 1;
    top->dma_desc_valid = 0;
    top->dma_desc_src_addr = 0;
    top->dma_desc_dst_spad = 0;
    top->dma_desc_len_beats = 0;
    top->dma_desc_stride_beats = 1;
    top->dma_desc_buf_sel = 0;
    for (int i = 0; i < 5; ++i) tick();

    while (!top->dma_desc_ready) tick();

    top->reset = 0;
    top->dma_desc_src_addr = 0;
    top->dma_desc_dst_spad = 0;
    top->dma_desc_len_beats = beats;
    top->dma_desc_stride_beats = 1;
    top->dma_desc_valid = 1;
    tick();
    if (!top->dma_desc_ready) {
        // descriptor accepted on this edge
    }
    top->dma_desc_valid = 0;

    uint64_t start = cycles;
    bool done = false;
    while (cycles - start < 20000000ull) {
        tick();
        if (top->dma_done_pulse) { done = true; break; }
    }

    uint64_t span = cycles - start;
    double bytes = (double)beats * 16.0;
    std::printf("lat=%d beats=%d %s cycles=%llu reqs=%llu rsps=%llu max_inflight=%llu "
                "cyc_per_beat=%.3f bytes_per_cycle=%.3f rtl_total=%u rtl_stall=%u\n",
                lat, beats, done ? "OK " : "TO ", (unsigned long long)span,
                (unsigned long long)reqs, (unsigned long long)rsps,
                (unsigned long long)max_inflight,
                done ? (double)span / beats : 0.0,
                done ? bytes / (double)span : 0.0,
                top->dma_total_cycles, top->dma_stall_cycles);
    delete top;
    return done ? 0 : 1;
}
