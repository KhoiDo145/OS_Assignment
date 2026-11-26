/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * DMA testbench and runtime adapter
 */

#ifndef DMA_MAIN
#define DMA_MAIN 0
#endif

#include "sysbus.h"
#include "dpi_rtl.h"
#include "dma.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cstdbool>

#ifndef DMA_SW_PROTOTYPE
#include <verilated.h>
#include <verilated_vcd_c.h>
#include "Vdma_top.h"
#include "Vdma_top__Dpi.h"
#endif

#if DMA_MAIN == 1
extern "C" {
#include "common.h"
#include "os-mm.h"
}
#endif

static void print_mem_preview(const char *label, const void *ptr, uint64_t length) {
    if (!ptr) { printf("  %s = NULL\n", label); return; }
    const uint8_t *buf = (const uint8_t *)ptr;
    uint64_t n = (length < 8) ? length : 8;
    printf("  %s[0..%llu] =", label, (unsigned long long)(n > 0 ? n - 1 : 0));
    for (uint64_t i = 0; i < n; i++) printf(" 0x%02x", buf[i]);
    printf("\n");
}

int dpi_dma_copy(struct pcb_t *caller, uint64_t src_offset, uint64_t dst_offset, uint64_t length) {
    (void)caller;
    uint64_t size = memory_bank_get_size();
    if (!memory_bank_is_available() || length == 0 ||
        src_offset > size || dst_offset > size ||
        length > size - src_offset || length > size - dst_offset)
        return -1;
#ifndef DMA_SW_PROTOTYPE
    if ((src_offset | dst_offset | length) % 4 != 0 ||
        (src_offset < dst_offset + length && dst_offset < src_offset + length))
        return -1;
#endif
    void *src = memory_bank_get_ptr(src_offset);
    void *dst = memory_bank_get_ptr(dst_offset);
    if (!src || !dst) return -1;

#if DMA_MAIN == 1
    uint8_t *psrc = (uint8_t *)src;
    uint64_t pat = (length <= 255) ? length : 255;
    for (uint64_t i = 0; i < length; i++) psrc[i] = (uint8_t)((i % pat) + 1);
#endif

    printf("\t[DMA] Transfer start: src_pa=0x%llx, dst_pa=0x%llx, len=%llu\n",
           (unsigned long long)src_offset, (unsigned long long)dst_offset, (unsigned long long)length);
    print_mem_preview("Before src", src, length);
    print_mem_preview("Before dst", dst, length);

    int result = -1;
#ifdef DMA_SW_PROTOTYPE
    result = _dma_copy(0, src_offset, dst_offset, length);
#else
    if (!dpi_rtl_dma_is_available()) return -1;
    result = dpi_rtl_dma_copy(src_offset, dst_offset, length);
#endif

    print_mem_preview("After  src", src, length);
    print_mem_preview("After  dst", dst, length);
    fflush(stdout);
    return result;
}

extern "C" int do_dma(struct pcb_t *caller, uint64_t source, uint64_t destination, uint64_t length) {
    return dpi_dma_copy(caller, source, destination, length);
}

#if DMA_MAIN == 1
int main(int argc, char **argv) {
    uint64_t source = 0x1000, destination = 0x2000, length = 512;
    if (argc >= 4) {
        source = strtoull(argv[1], NULL, 0);
        destination = strtoull(argv[2], NULL, 0);
        length = strtoull(argv[3], NULL, 0);
    }
    if (memory_bank_init(1024 * 1024) == MEMORY_BANK_INVALID)
        return 1;
#ifndef DMA_SW_PROTOTYPE
    if (rtl_dma_init_simulation() != 0) { memory_bank_cleanup(); return 1; }
#endif
    int result = do_dma(NULL, source, destination, length);
    printf("Standalone DMA test finished (result=%d, irq_pending=%d, total_done=%u)\n",
           result, dma_check_and_clear_irq(), dma_get_completed_count());
#ifndef DMA_SW_PROTOTYPE
    rtl_dma_cleanup_simulation();
#endif
    memory_bank_cleanup();
    return result;
}
#endif
