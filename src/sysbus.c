/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System bus and DMA memory bank
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include "sysbus.h"

#ifdef DEBUG_ENABLED
#define DEBUG_PRINT(...) printf(__VA_ARGS__)
#else
#define DEBUG_PRINT(...) do { } while (0)
#endif

typedef struct {
    uint8_t *data;
    size_t size;
    int initialized;
    int is_attached;
} memory_bank_t_struct;

static memory_bank_t_struct g_banks[MAX_MEMORY_BANKS] = {0};
static int g_bank_count = 0;

static pthread_mutex_t g_irq_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_dma_irq_pending = 0;
static uint32_t g_dma_completed_count = 0;

memory_bank_t memory_bank_init(size_t size_bytes) {
    int free_slot = -1;
    for (int i = 0; i < MAX_MEMORY_BANKS; i++) {
        if (!g_banks[i].initialized) { free_slot = i; break; }
    }
    if (free_slot == -1 || size_bytes == 0) return MEMORY_BANK_INVALID;

    uint8_t *data = (uint8_t *)malloc(size_bytes);
    if (!data) return MEMORY_BANK_INVALID;

    memset(data, 0, size_bytes);
    g_banks[free_slot].data = data;
    g_banks[free_slot].size = size_bytes;
    g_banks[free_slot].initialized = 1;
    g_banks[free_slot].is_attached = 0;
    g_bank_count++;
    printf("[SYSBUS] Memory bank [%d] initialized: %zu bytes at %p\n", free_slot, size_bytes, (void *)data);
    return free_slot;
}

memory_bank_t memory_bank_attach(void *ptr, size_t size_bytes) {
    if (!ptr || size_bytes == 0) return MEMORY_BANK_INVALID;
    if (g_banks[0].initialized && !g_banks[0].is_attached && g_banks[0].data) {
        free(g_banks[0].data);
    }
    if (!g_banks[0].initialized) g_bank_count++;
    g_banks[0].data = (uint8_t *)ptr;
    g_banks[0].size = size_bytes;
    g_banks[0].initialized = 1;
    g_banks[0].is_attached = 1;
    printf("[SYSBUS] Attached OS RAM (mram->storage=%p, size=%zu bytes) to bank 0\n", ptr, size_bytes);
    return 0;
}

void memory_bank_cleanup(void) {
    for (int i = 0; i < MAX_MEMORY_BANKS; i++) {
        if (g_banks[i].initialized) {
            if (!g_banks[i].is_attached && g_banks[i].data) free(g_banks[i].data);
            g_banks[i].data = NULL;
            g_banks[i].size = 0;
            g_banks[i].initialized = 0;
            g_banks[i].is_attached = 0;
            if (g_bank_count > 0) g_bank_count--;
        }
    }
}

int memory_bank_is_available(void) {
    for (int i = 0; i < MAX_MEMORY_BANKS; i++)
        if (g_banks[i].initialized) return 1;
    return 0;
}

void *memory_bank_get_ptr(uint64_t offset) {
    if (!g_banks[0].initialized || !g_banks[0].data || offset >= g_banks[0].size) return NULL;
    return g_banks[0].data + offset;
}

size_t memory_bank_get_size(void) {
    return g_banks[0].size;
}

#ifdef __cplusplus
extern "C" {
#endif


int _dma_copy(int bank, uint64_t src_offset, uint64_t dst_offset, uint64_t length) {
    DEBUG_PRINT("[DMA SW PROTOTYPE] bank=%d, src=0x%llx, dst=0x%llx, len=%llu\n",
                bank, (unsigned long long)src_offset, (unsigned long long)dst_offset, (unsigned long long)length);
    size_t size = g_banks[0].size;
    if (bank != 0 || !g_banks[0].initialized || src_offset > size || dst_offset > size ||
        length > size - src_offset || length > size - dst_offset)
        return -1;
    if (length == 0) { dma_done_callback(); return 0; }

    void *src = memory_bank_get_ptr(src_offset);
    void *dst = memory_bank_get_ptr(dst_offset);
    if (src && dst) {
        memmove(dst, src, (size_t)length);
        dma_done_callback();
        return 0;
    }
    return -1;
}

int dpi_bank_read32_legacy(long long offset) {
    uint8_t data[4] = {0, 0, 0, 0};
    if (offset < 0 || !g_banks[0].initialized || (size_t)offset >= g_banks[0].size) return 0;
    void *src = memory_bank_get_ptr((uint64_t)offset);
    if (!src) return 0;
    size_t avail = g_banks[0].size - (size_t)offset;
    memcpy(data, src, avail < 4 ? avail : 4);
    uint32_t val = 0;
    memcpy(&val, data, 4);
    return (int)val;
}

int dpi_bank_write32_legacy(long long offset, int value) {
    if (offset < 0 || !g_banks[0].initialized || (size_t)offset >= g_banks[0].size) return -1;
    void *dst = memory_bank_get_ptr((uint64_t)offset);
    if (!dst) return -1;
    size_t avail = g_banks[0].size - (size_t)offset;
    memcpy(dst, &value, avail < 4 ? avail : 4);
    return 0;
}

void dma_done_callback(void) {
    pthread_mutex_lock(&g_irq_lock);
    ++g_dma_irq_pending;
    g_dma_completed_count++;
    uint32_t count = g_dma_completed_count;
    pthread_mutex_unlock(&g_irq_lock);
    printf("\t[DMA IRQ] Transfer completed (ch_done=1, IRQ raised, total_done=%u)\n", count);
    fflush(stdout);
}

int dma_check_and_clear_irq(void) {
    int pending = 0;
    pthread_mutex_lock(&g_irq_lock);
    if (g_dma_irq_pending) { pending = 1; --g_dma_irq_pending; }
    pthread_mutex_unlock(&g_irq_lock);
    return pending;
}

uint32_t dma_get_completed_count(void) {
    pthread_mutex_lock(&g_irq_lock);
    uint32_t count = g_dma_completed_count;
    pthread_mutex_unlock(&g_irq_lock);
    return count;
}

#ifdef __cplusplus
}
#endif
