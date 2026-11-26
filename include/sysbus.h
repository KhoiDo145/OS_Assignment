/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System bus interface
 */

#ifndef SYSTEM_BUS_H
#define SYSTEM_BUS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_MEMORY_BANKS 8
typedef int memory_bank_t;
#define MEMORY_BANK_INVALID (-1)

memory_bank_t memory_bank_init(size_t size_bytes);
memory_bank_t memory_bank_attach(void *ptr, size_t size_bytes);
void memory_bank_cleanup(void);
void* memory_bank_get_ptr(uint64_t offset);
size_t memory_bank_get_size(void);
int memory_bank_is_available(void);


int _dma_copy(int bank, uint64_t src_offset, uint64_t dst_offset, uint64_t length);


int dpi_bank_read32_legacy(long long offset);
int dpi_bank_write32_legacy(long long offset, int value);
void dma_done_callback(void);


int dma_check_and_clear_irq(void);
uint32_t dma_get_completed_count(void);

#ifdef __cplusplus
}
#endif

#endif // SYSTEM_BUS_H
