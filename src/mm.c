/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */
 
/* Flat paging implementation for the 32-bit simulator branch. */
#include "mm.h"
#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>

#if !defined(MM64)

static int mm32_valid(struct mm_struct *mm, addr_t pgn)
{
    return mm != NULL && mm->pgd != NULL && pgn < PAGING_MAX_PGN;
}

int init_pte(addr_t *pte, int pre, addr_t fpn, int drt,
             int swp, int swptyp, addr_t swpoff)
{
    if (pte == NULL || (swp && (swptyp < 0 || swptyp >= PAGING_MAX_MMSWP ||
        swpoff > (PAGING_PTE_SWPOFF_MASK >> PAGING_PTE_SWPOFF_LOBIT))) ||
        (!swp && fpn > PAGING_PTE_FPN_MASK))
        return -1;
    *pte = 0;
    if (swp)
        *pte = PAGING_PTE_SWAPPED_MASK | (addr_t)swptyp |
               (swpoff << PAGING_PTE_SWPOFF_LOBIT);
    else if (pre)
        *pte = PAGING_PTE_PRESENT_MASK | fpn;
    if (drt)
        *pte |= PAGING_PTE_DIRTY_MASK;
    return 0;
}

/* Compatibility signatures: flat paging only has a page index and offset. */
int get_pd_from_address(addr_t addr, addr_t *pgd, addr_t *p4d,
                        addr_t *pud, addr_t *pmd, addr_t *pt)
{
    if (pgd == NULL || p4d == NULL || pud == NULL || pmd == NULL || pt == NULL ||
        addr >= (UINT32_C(1) << PAGING_CPU_BUS_WIDTH))
        return -1;
    *pgd = *p4d = *pud = *pmd = 0;
    *pt = addr / PAGING_PAGESZ;
    return 0;
}

int get_pd_from_pagenum(addr_t pgn, addr_t *pgd, addr_t *p4d,
                        addr_t *pud, addr_t *pmd, addr_t *pt)
{
    if (pgn >= PAGING_MAX_PGN)
        return -1;
    return get_pd_from_address(pgn * PAGING_PAGESZ, pgd, p4d, pud, pmd, pt);
}

addr_t pte_get_entry(struct mm_struct *mm, addr_t pgn, struct pcb_t *caller)
{
    (void)caller;
    return mm32_valid(mm, pgn) ? mm->pgd[pgn] : 0;
}

int pte_set_entry(struct mm_struct *mm, addr_t pgn, uint64_t value,
                  struct pcb_t *caller)
{
    (void)caller;
    if (!mm32_valid(mm, pgn) || value > UINT32_MAX)
        return -1;
    mm->pgd[pgn] = (uint32_t)value;
    return 0;
}

int pte_set_fpn(struct mm_struct *mm, addr_t pgn, addr_t fpn,
                struct pcb_t *caller)
{
    addr_t entry;
    if (init_pte(&entry, 1, fpn, 0, 0, 0, 0) != 0)
        return -1;
    return pte_set_entry(mm, pgn, entry, caller);
}

int pte_set_swap(struct pcb_t *caller, addr_t pgn, int swptyp, addr_t swpoff)
{
    addr_t entry;
    if (caller == NULL || init_pte(&entry, 0, 0, 0, 1, swptyp, swpoff) != 0)
        return -1;
    return pte_set_entry(caller->mm, pgn, entry, caller);
}

int vmap_pgd_memset(struct pcb_t *caller, addr_t addr, int pgnum)
{
    if (caller == NULL || caller->mm == NULL || pgnum < 0 ||
        addr % PAGING_PAGESZ != 0 || addr / PAGING_PAGESZ >= PAGING_MAX_PGN ||
        (addr_t)pgnum > PAGING_MAX_PGN - addr / PAGING_PAGESZ)
        return -1;
    addr_t first = addr / PAGING_PAGESZ;
    for (int i = 0; i < pgnum; i++)
        if (pte_get_entry(caller->mm, first + i, caller) != 0)
            return -1; /* Do not silently erase a live mapping. */
    for (int i = 0; i < pgnum; i++)
        caller->mm->pgd[first + i] = 0;
    return 0;
}

addr_t vmap_page_range(struct pcb_t *caller, addr_t addr, int pgnum,
                       struct framephy_struct *frames, struct vm_rg_struct *ret_rg)
{
    if (caller == NULL || caller->mm == NULL || ret_rg == NULL || pgnum <= 0 ||
        addr % PAGING_PAGESZ != 0 || addr >= MM_USER_LIMIT ||
        (addr_t)pgnum > (MM_USER_LIMIT - addr) / PAGING_PAGESZ)
        return (addr_t)-1;
    addr_t first = addr / PAGING_PAGESZ;
    struct framephy_struct *frame = frames;
    for (int i = 0; i < pgnum; i++) {
        if (frame == NULL || frame->fpn > PAGING_PTE_FPN_MASK ||
            pte_get_entry(caller->mm, first + i, caller) != 0)
            return (addr_t)-1;
        frame = frame->fp_next;
    }
    frame = frames;
    for (int i = 0; i < pgnum; i++, frame = frame->fp_next) {
        if (pte_set_fpn(caller->mm, first + i, frame->fpn, caller) != 0) {
            for (int j = 0; j < i; j++)
                pte_set_entry(caller->mm, first + j, 0, caller);
            return (addr_t)-1;
        }
    }
    *ret_rg = (struct vm_rg_struct){.vmaid = 0, .rg_start = addr,
        .rg_end = addr + (addr_t)pgnum * PAGING_PAGESZ};
    return 0;
}

addr_t alloc_pages_range(struct pcb_t *caller, int req_pgnum,
                         struct framephy_struct **frm_lst)
{
    if (caller == NULL || caller->krnl == NULL || caller->krnl->mram == NULL ||
        frm_lst == NULL || req_pgnum <= 0)
        return (addr_t)-3000;
    *frm_lst = NULL;
    struct framephy_struct **tail = frm_lst;
    for (int i = 0; i < req_pgnum; i++) {
        struct framephy_struct *node = calloc(1, sizeof(*node));
        if (node == NULL || MEMPHY_get_freefp(caller->krnl->mram, &node->fpn) != 0) {
            free(node);
            while (*frm_lst != NULL) {
                struct framephy_struct *old = *frm_lst;
                *frm_lst = old->fp_next;
                MEMPHY_put_freefp(caller->krnl->mram, old->fpn);
                free(old);
            }
            return (addr_t)-3000;
        }
        node->owner = caller->mm;
        *tail = node;
        tail = &node->fp_next;
    }
    return 0;
}

addr_t vm_map_ram(struct pcb_t *caller, addr_t astart, addr_t aend,
                  addr_t mapstart, int incpgnum, struct vm_rg_struct *ret_rg)
{
    if (mapstart < astart || mapstart > aend || incpgnum <= 0 ||
        (addr_t)incpgnum > (aend - mapstart) / PAGING_PAGESZ)
        return (addr_t)-1;
    struct framephy_struct *frames = NULL;
    if (alloc_pages_range(caller, incpgnum, &frames) != 0)
        return (addr_t)-1;
    addr_t status = vmap_page_range(caller, mapstart, incpgnum, frames, ret_rg);
    while (frames != NULL) {
        struct framephy_struct *old = frames;
        frames = old->fp_next;
        if (status != 0)
            MEMPHY_put_freefp(caller->krnl->mram, old->fpn);
        free(old);
    }
    return status;
}

int __swap_cp_page(struct memphy_struct *src, addr_t srcfpn,
                   struct memphy_struct *dst, addr_t dstfpn)
{
    if (src == NULL || dst == NULL || src->maxsz < PAGING_PAGESZ ||
        dst->maxsz < PAGING_PAGESZ ||
        srcfpn >= (addr_t)src->maxsz / PAGING_PAGESZ ||
        dstfpn >= (addr_t)dst->maxsz / PAGING_PAGESZ)
        return -1;
    for (addr_t off = 0; off < PAGING_PAGESZ; off++) {
        BYTE byte;
        if (MEMPHY_read(src, srcfpn * PAGING_PAGESZ + off, &byte) != 0 ||
            MEMPHY_write(dst, dstfpn * PAGING_PAGESZ + off, byte) != 0)
            return -1;
    }
    return 0;
}

int init_mm(struct mm_struct *mm, struct pcb_t *caller)
{
    if (mm == NULL)
        return -1;
    struct mm_struct initial = {0};
    initial.pgd = calloc(PAGING_MAX_PGN, sizeof(*initial.pgd));
    if (initial.pgd == NULL)
        return -1;
    struct vm_area_struct *area = calloc(1, sizeof(*area));
    if (area == NULL) {
        free(initial.pgd);
        return -1;
    }
    /* Each PID starts at 0; the shared kernel context starts in the upper half. */
    area->vm_start = caller == NULL ? MM_USER_LIMIT : 0;
    area->sbrk = area->vm_end = area->vm_start;
    area->vm_mm = mm;
    initial.mmap = area;
    *mm = initial;
    return 0;
}

struct vm_rg_struct *init_vm_rg(addr_t start, addr_t end)
{
    if (end < start)
        return NULL;
    struct vm_rg_struct *region = calloc(1, sizeof(*region));
    if (region != NULL) {
        region->rg_start = start;
        region->rg_end = end;
    }
    return region;
}

int enlist_vm_rg_node(struct vm_rg_struct **list, struct vm_rg_struct *node)
{
    if (list == NULL || node == NULL)
        return -1;
    node->rg_next = *list;
    *list = node;
    return 0;
}

int enlist_pgn_node(struct pgn_t **list, addr_t pgn)
{
    if (list == NULL || pgn >= PAGING_MAX_PGN)
        return -1;
    for (struct pgn_t *it = *list; it != NULL; it = it->pg_next)
        if (it->pgn == pgn)
            return 0;
    struct pgn_t *node = malloc(sizeof(*node));
    if (node == NULL)
        return -1;
    node->pgn = pgn;
    node->pg_next = *list;
    *list = node;
    return 0;
}

int print_list_fp(struct framephy_struct *fp)
{
    for (; fp != NULL; fp = fp->fp_next)
        printf("frame=%" PRIu32 "\n", fp->fpn);
    return 0;
}

int print_list_rg(struct vm_rg_struct *rg)
{
    for (; rg != NULL; rg = rg->rg_next)
        printf("region=[%" PRIu32 ",%" PRIu32 ")\n", rg->rg_start, rg->rg_end);
    return 0;
}

int print_list_vma(struct vm_area_struct *vma)
{
    for (; vma != NULL; vma = vma->vm_next)
        printf("vma=%lu start=%" PRIu32 " sbrk=%" PRIu32 " end=%" PRIu32 "\n",
               vma->vm_id, vma->vm_start, vma->sbrk, vma->vm_end);
    return 0;
}

int print_list_pgn(struct pgn_t *pg)
{
    for (; pg != NULL; pg = pg->pg_next)
        printf("page=%" PRIu32 "\n", pg->pgn);
    return 0;
}

int print_pgtbl(struct pcb_t *caller, uint32_t start, uint32_t end)
{
    if (caller == NULL || caller->mm == NULL || caller->mm->pgd == NULL)
        return -1;
    addr_t first = start / PAGING_PAGESZ;
    addr_t last = end == UINT32_MAX ? PAGING_MAX_PGN :
                  end / PAGING_PAGESZ + (end % PAGING_PAGESZ != 0);
    if (first > PAGING_MAX_PGN || last > PAGING_MAX_PGN || first > last)
        return -1;
    for (addr_t page = first; page < last; page++)
        if (caller->mm->pgd[page] != 0)
            printf("PID=%" PRIu32 " page=%" PRIu32 " PTE=%08" PRIx32 "\n",
                   caller->pid, page, caller->mm->pgd[page]);
    return 0;
}
#endif
