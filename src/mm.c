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
#include <string.h>

#if !defined(MM64)

static int mm32_valid(struct mm_struct *mm, addr_t pgn)
{
    return mm != NULL && mm->pgd != NULL && pgn < PAGING_MAX_PGN;
}

int init_pte(addr_t *pte,
             int pre,    // present
             addr_t fpn,    // FPN
             int drt,    // dirty
             int swp,    // swap
             int swptyp, // swap type
             addr_t swpoff) // swap offset
{
  if (pte == NULL || (pre != 0 && swp != 0))
    return -1;

  addr_t entry = 0;

  if (swp != 0) {
    if (swptyp < 0 || swptyp >= PAGING_MAX_MMSWP ||
        swpoff > (PAGING_PTE_SWPOFF_MASK >> PAGING_PTE_SWPOFF_LOBIT))
      return -1;

    SETBIT(entry, PAGING_PTE_SWAPPED_MASK);
    SETVAL(entry, swptyp, PAGING_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
    SETVAL(entry, swpoff, PAGING_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);
  } else if (pre != 0) {
    if (fpn > (PAGING_PTE_FPN_MASK >> PAGING_PTE_FPN_LOBIT))
      return -1;

    SETBIT(entry, PAGING_PTE_PRESENT_MASK);
    SETVAL(entry, fpn, PAGING_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);
    if (drt != 0)
      SETBIT(entry, PAGING_PTE_DIRTY_MASK);
  }

  *pte = entry;
  return 0;
}

/* Compatibility signatures: flat paging only has a page index and offset. */
int get_pd_from_address(addr_t addr, addr_t* pgd, addr_t* p4d, addr_t* pud, addr_t* pmd, addr_t* pt)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int get_pd_from_pagenum(addr_t pgn, addr_t* pgd, addr_t* p4d, addr_t* pud, addr_t* pmd, addr_t* pt)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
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
  if (caller == NULL || !mm32_valid(caller->mm, pgn) ||
      swptyp < 0 || swptyp >= PAGING_MAX_MMSWP ||
      swpoff > (PAGING_PTE_SWPOFF_MASK >> PAGING_PTE_SWPOFF_LOBIT))
    return -1;

  /* Rebuild the entry: the old RAM frame bits overlap the swap fields. */
  addr_t entry = 0;
  SETBIT(entry, PAGING_PTE_SWAPPED_MASK);
  SETVAL(entry, swptyp, PAGING_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
  SETVAL(entry, swpoff, PAGING_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);

  return pte_set_entry(caller->mm, pgn, entry, caller);
}

int vmap_pgd_memset(struct pcb_t *caller,           // process call
                    addr_t addr,                       // start address which is aligned to pagesz
                    int pgnum)                      // num of mapping page
{
  if (caller == NULL || caller->krnl == NULL || caller->mm == NULL ||
      caller->mm->pgd == NULL || pgnum <= 0 || addr % MM_PAGE_SIZE != 0 ||
      addr >= MM_USER_LIMIT || (addr_t)pgnum > (MM_USER_LIMIT - addr) / MM_PAGE_SIZE)
    return -1;
  addr_t end = addr + (addr_t)pgnum * MM_PAGE_SIZE;
  if (get_user_vma_for_range(caller->mm, addr, end) == NULL)
    return -1;

  /* Keep one descriptor per new page so rollback needs no allocation, even
   * if FIFO moved an earlier page to swap while mapping a large range. */
  struct reservation { addr_t pgn; struct framephy_struct *frame; };
  struct reservation *added = calloc(pgnum, sizeof(*added));
  if (added == NULL)
    return -1;
  struct krnl_t *krnl = caller->krnl;
  struct memphy_struct *ram = krnl->mram;
  int count = 0, status = -1;
  for (int i = 0; i < pgnum; ++i) {
    addr_t pgn = addr / MM_PAGE_SIZE + i;
    if (pte_get_entry(caller->mm, pgn, caller) != 0)
      continue; /* MAP preserves existing pages and their contents. */
    struct framephy_struct *frame = NULL;
    addr_t rc = alloc_pages_range(caller, 1, &frame);
    if (rc == 0) {
      struct vm_rg_struct region;
      if (vmap_page_range(caller, pgn * MM_PAGE_SIZE, 1, frame, &region) != 0) {
        frame->owner = NULL;
        frame->fp_next = ram->free_fp_list;
        ram->free_fp_list = frame;
        goto rollback;
      }
    } else {
      int id = free_swap_bank(krnl);
      if (id < 0) {
        status = rc == (addr_t)-EAGAIN ? -EAGAIN : -1;
        goto rollback;
      }
      struct memphy_struct *swap = swap_device(krnl, id);
      frame = swap->free_fp_list;
      if (pte_set_swap(caller, pgn, id, frame->fpn) != 0)
        goto rollback;
      swap->free_fp_list = frame->fp_next;
      memset(swap->storage + frame->fpn * MM_PAGE_SIZE, 0, MM_PAGE_SIZE);
    }
    added[count++] = (struct reservation){pgn, frame};
  }
  for (int i = 0; i < count; ++i)
    free(added[i].frame);
  free(added);
  return 0;

rollback:
  while (count > 0) {
    struct reservation item = added[--count];
    addr_t pte = caller->mm->pgd[item.pgn];
    struct memphy_struct *dev = ram;
    if (PAGING_PAGE_PRESENT(pte)) {
      item.frame->fpn = PAGING_PTE_FPN(pte);
      remove_resident(caller, item.pgn);
    } else {
      dev = swap_device(krnl, PAGING_PTE_SWPTYP(pte));
      item.frame->fpn = PAGING_PTE_SWP(pte);
    }
    item.frame->owner = NULL;
    item.frame->fp_next = dev->free_fp_list;
    dev->free_fp_list = item.frame;
    caller->mm->pgd[item.pgn] = 0;
  }
  free(added);
  return status;
}

addr_t vmap_page_range(struct pcb_t *caller, addr_t addr, int pgnum,
                       struct framephy_struct *frames, struct vm_rg_struct *ret_rg)
{
  if (caller == NULL || caller->krnl == NULL || caller->mm == NULL || caller->mm->pgd == NULL ||
      ret_rg == NULL || pgnum <= 0 ||
      addr % PAGING_PAGESZ != 0 || addr >= MM_USER_LIMIT ||
      (addr_t)pgnum > (MM_USER_LIMIT - addr) / PAGING_PAGESZ)
      return (addr_t)-1;
  struct mm_struct *mm = caller->mm;
  addr_t end = addr + (addr_t)pgnum * PAGING_PAGESZ;
  struct vm_area_struct *area = get_user_vma_for_range(mm, addr, end);
  if (area == NULL)
      return (addr_t)-1;
  addr_t first = addr / PAGING_PAGESZ;
  struct framephy_struct *frame = frames;
  for (int i = 0; i < pgnum; i++) {
      if (frame == NULL || frame->fpn > PAGING_PTE_FPN_MASK ||
          pte_get_entry(mm, first + i, caller) != 0)
          return (addr_t)-1;
      frame = frame->fp_next;
  }
  struct pgn_t *old_head = mm->fifo_pgn;
  int mapped = 0;
  frame = frames;
  for (int i = 0; i < pgnum; i++, frame = frame->fp_next) {
      addr_t pgn = first + i;
      if (pte_set_fpn(mm, pgn, frame->fpn, caller) != 0)
          goto rollback;
      ++mapped;
      if (enlist_pgn_node(&mm->fifo_pgn, pgn) != 0)
          goto rollback;
      track_resident(caller, mm->fifo_pgn);
  }
  *ret_rg = (struct vm_rg_struct){
      .vmaid = (int)area->vm_id, .rg_start = addr, .rg_end = end
  };
  return 0;

rollback:
  for (int i = 0; i < mapped; i++)
      pte_set_entry(mm, first + i, 0, caller);
  while (mm->fifo_pgn != old_head)
      remove_resident(caller, mm->fifo_pgn->pgn);
  return (addr_t)-1;
}

addr_t alloc_pages_range(struct pcb_t *caller, int req_pgnum,
                         struct framephy_struct **frm_lst)
{
  if (frm_lst == NULL)
    return (addr_t)-3000;
  *frm_lst = NULL;
  if (caller == NULL || caller->mm == NULL || caller->mm->pgd == NULL ||
      caller->krnl == NULL || req_pgnum <= 0)
    return (addr_t)-3000;

  struct memphy_struct *ram = caller->krnl->mram;
  if (ram == NULL || ram->storage == NULL || ram->maxsz <= 0)
    return (addr_t)-3000;
  addr_t ram_frames = (addr_t)ram->maxsz / MM_PAGE_SIZE;
  if ((addr_t)req_pgnum > ram_frames)
    return (addr_t)-3000;

  addr_t failure = (addr_t)-3000;
  struct framephy_struct **tail = frm_lst;
  for (int i = 0; i < req_pgnum; i++) {
      if (ram->free_fp_list == NULL) {
        struct pgn_t *victim;
        int rc = oldest_evictable(caller->krnl, &victim);
        if (rc == 0)
          rc = swap_out_user_page(victim->owner, victim->pgn);
        if (rc != 0) {
          if (rc == -EAGAIN) failure = (addr_t)-EAGAIN;
          goto rollback;
        }
      }

      struct framephy_struct *node = ram->free_fp_list;
      if (node == NULL || node->fpn >= ram_frames ||
          node->fpn > (PAGING_PTE_FPN_MASK >> PAGING_PTE_FPN_LOBIT))
        goto rollback;
      ram->free_fp_list = node->fp_next;
      node->fp_next = NULL;
      node->owner = caller->mm;
      *tail = node;
      tail = &node->fp_next;
  }

  /* Clear recycled contents before the caller maps the new pages. */
  for (struct framephy_struct *node = *frm_lst; node != NULL; node = node->fp_next)
    memset(ram->storage + node->fpn * MM_PAGE_SIZE, 0, MM_PAGE_SIZE);
  return 0;

rollback:
  while (*frm_lst != NULL) {
    struct framephy_struct *node = *frm_lst;
    *frm_lst = node->fp_next;
    node->owner = NULL;
    node->fp_next = ram->free_fp_list;
    ram->free_fp_list = node;
  }
  return failure;
}

addr_t vm_map_ram(struct pcb_t *caller, addr_t astart, addr_t aend, addr_t mapstart, int incpgnum, struct vm_rg_struct *ret_rg)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int __swap_cp_page(struct memphy_struct *mpsrc, addr_t srcfpn,
                   struct memphy_struct *mpdst, addr_t dstfpn)
{
  if (mpsrc == NULL || mpdst == NULL ||
      mpsrc->storage == NULL || mpdst->storage == NULL ||
      mpsrc->maxsz <= 0 || mpdst->maxsz <= 0 ||
      srcfpn >= mpsrc->maxsz / MM_PAGE_SIZE || dstfpn >= mpdst->maxsz / MM_PAGE_SIZE) {
    return -1;
  }

  addr_t src = srcfpn * MM_PAGE_SIZE;
  addr_t dst = dstfpn * MM_PAGE_SIZE;
  BYTE value;

  for (addr_t i = 0; i < MM_PAGE_SIZE; ++i) {
    if (MEMPHY_read(mpsrc, src + i, &value) != 0)
      return -1;
    if (MEMPHY_write(mpdst, dst + i, value) != 0)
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
    const addr_t user_bounds[] = {0, MM_MEDIUM_BASE, MM_LARGE_BASE, MM_USER_LIMIT};
    int area_count = caller == NULL ? 1 : VM_AREA_LARGE + 1;
    struct vm_area_struct **next = &initial.mmap;
    for (int id = 0; id < area_count; ++id) {
        struct vm_area_struct *area = calloc(1, sizeof(*area));
        if (area == NULL) {
            while (initial.mmap != NULL) {
                struct vm_area_struct *old = initial.mmap;
                initial.mmap = old->vm_next;
                free(old);
            }
            free(initial.pgd);
            return -1;
        }
        area->vm_id = id;
        area->vm_start = caller == NULL ? MM_USER_LIMIT : user_bounds[id];
        area->vm_max_end = caller == NULL ? 2 * MM_USER_LIMIT : user_bounds[id + 1];
        area->sbrk = area->vm_end = area->vm_start;
        area->vm_mm = mm;
        *next = area;
        next = &area->vm_next;
    }
    *mm = initial;
    return 0;
}

struct vm_rg_struct *init_vm_rg(addr_t rg_start, addr_t rg_end)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int enlist_vm_rg_node(struct vm_rg_struct **rglist, struct vm_rg_struct *rgnode)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int enlist_pgn_node(struct pgn_t **plist, addr_t pgn)
{
  if (plist == NULL || pgn >= PAGING_MAX_PGN) {
    return -1;
  }

  struct pgn_t *node = calloc(1, sizeof(struct pgn_t));
  if (node == NULL)
    return -1;

  node->pgn = pgn;
  node->pg_next = *plist;
  *plist = node;

  return 0;
}

int print_list_fp(struct framephy_struct *ifp)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int print_list_rg(struct vm_rg_struct *irg)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int print_list_vma(struct vm_area_struct *ivma)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
  return 0;
}

int print_list_pgn(struct pgn_t *ip)
{
  printf("[ERROR] %s: This feature 32 bit mode is deprecated\n", __func__);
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
    pthread_mutex_lock(&mmvm_lock);
    for (addr_t page = first; page < last; page++)
        if (caller->mm->pgd[page] != 0)
            printf("PID=%" PRIu32 " page=%" PRIu32 " PTE=%08" PRIx32 "\n",
                   caller->pid, page, caller->mm->pgd[page]);
    pthread_mutex_unlock(&mmvm_lock);
    return 0;
}
#endif
