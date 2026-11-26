/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * C++ interface to the DMA RTL
 */

#include <verilated.h>
#include <verilated_vcd_c.h>
#include "Vdma_top.h"
#include "sysbus.h"
#include "dpi_rtl.h"
#include <cstdio>
#include <cstdint>
#include <cstring>

static Vdma_top *top = nullptr;
static VerilatedContext *context = nullptr;
static VerilatedVcdC *tracer = nullptr;
static bool is_tracing = false;
static uint64_t sim_time = 0;

static inline void tick_and_trace(void) {
    top->eval();
    if (is_tracing && tracer) {
        tracer->dump(sim_time);
        sim_time += 10;
    }
}

extern "C" int rtl_dma_init_simulation(void) {
    if (top || context) return 0;
    context = new VerilatedContext;
    const char *args[] = {};
    context->commandArgs(0, args);
    top = new Vdma_top(context, "dma_top");

    tracer = new VerilatedVcdC;
    context->traceEverOn(true);
    top->trace(tracer, 99);
    tracer->open("rtl_trace.vcd");
    is_tracing = true;
    sim_time = 0;
    printf("[RTL DMA] Initialized Verilator dma_top simulation (trace -> rtl_trace.vcd)\n");
    return 0;
}

extern "C" void rtl_dma_cleanup_simulation(void) {
    if (tracer) { tracer->flush(); tracer->close(); delete tracer; tracer = nullptr; }
    if (top) { delete top; top = nullptr; }
    if (context) { delete context; context = nullptr; }
    is_tracing = false;
    sim_time = 0;
    printf("[RTL DMA] Cleaned up Verilator dma_top simulation\n");
}

extern "C" int dpi_rtl_dma_copy(uint64_t source, uint64_t destination, uint64_t length) {
    if (!top) {
        printf("[RTL DMA] Cannot perform DMA copy: RTL simulation not initialized\n");
        return -1;
    }

    top->clk = 0; top->rst_n = 0; top->desc_valid = 0; top->ch_enable = 0; top->ch_pause = 0;
    tick_and_trace();
    top->clk ^= 1; tick_and_trace();

    top->rst_n = 1;
    top->clk ^= 1; tick_and_trace();
    top->clk ^= 1; tick_and_trace();

    top->desc_valid = 1;
    top->desc_data_0 = source;
    top->desc_data_1 = destination;
    top->desc_data_2 = length;
    top->desc_data_3 = 0;
    top->ch_enable = 1;
    top->ch_pause = 0;

    int cycle = 0, max_cycles = 100000;
    while (cycle < max_cycles && !top->ch_done) {
        top->clk ^= 1;
        tick_and_trace();
        cycle++;
    }

    /* Them 2 nua chu ky de RTL bat canh len ch_done va goi dma_done_callback() */
    top->clk ^= 1; tick_and_trace();
    top->clk ^= 1; tick_and_trace();

    int done_ok = (int)top->ch_done;
    uint32_t xfer_cnt = (uint32_t)top->ch_bytes_transferred;

    top->desc_valid = 0; top->ch_enable = 0; top->ch_pause = 0;
    top->clk ^= 1; tick_and_trace();

    printf("\t[RTL DMA] Copy finished in %d half-cycles (src=0x%llx -> dst=0x%llx, len=%llu, ch_done=%d, xfer=%u)\n",
           cycle, (unsigned long long)source, (unsigned long long)destination, (unsigned long long)length, done_ok, xfer_cnt);
    return done_ok ? 0 : -1;
}

extern "C" int dpi_rtl_dma_is_available(void) {
    return top != nullptr;
}
