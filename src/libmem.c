/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System Library
 * Memory Module Library libmem.c
 */

// #ifdef MM_PAGING

#include "string.h"
#include "mm.h"
#include "syscall.h"
#include "libmem.h"
#include "dma.h"
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>

pthread_mutex_t mmvm_lock = PTHREAD_MUTEX_INITIALIZER;

/*enlist_vm_freerg_list - add new rg to freerg_list
 *@mm: memory region
 *@rg_elmt: new region
 *
 */
int enlist_vm_freerg_list(struct mm_struct *mm, struct vm_rg_struct *rg_elmt)
{
  if (rg_elmt == NULL)
    return -1;
  struct vm_area_struct *area = get_vma_by_num(mm, rg_elmt->vmaid);
  if (area == NULL || rg_elmt->rg_start >= rg_elmt->rg_end ||
      !INCLUDE(area->vm_start, area->sbrk, rg_elmt->rg_start, rg_elmt->rg_end))
    return -1;

  /* Enlist the new region */
  rg_elmt->rg_next = area->vm_freerg_list;
  area->vm_freerg_list = rg_elmt;

  return 0;
}

/*get_symrg_byid - get mem region by region ID
 *@mm: memory region
 *@rgid: region ID act as symbol index of variable
 *
 */
struct vm_rg_struct *get_symrg_byid(struct mm_struct *mm, int rgid)
{
  if (mm == NULL || rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)
    return NULL;

  return &mm->symrgtbl[rgid];
}

/* Instruction operands name regions in the calling process, even for KMALLOC.
 * Kernel translations themselves belong to the single shared kernel table. */
static int region_address(struct pcb_t *caller, int vmaid, int rgid, int kernel,
                          addr_t offset, addr_t size, addr_t *address)
{
  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL)
    return -1;
  struct vm_rg_struct *rg = get_symrg_byid(caller->mm, rgid);
  if (rg == NULL || (vmaid != VM_AREA_AUTO && rg->vmaid != vmaid) ||
      rg->rg_start >= rg->rg_end ||
      (kernel ? rg->rg_start < MM_USER_LIMIT : rg->rg_end > MM_USER_LIMIT))
    return -1;
  addr_t length = rg->rg_end - rg->rg_start;
  if (offset > length || size > length - offset)
    return -1;
  *address = rg->rg_start + offset;
  return 0;
}

/* All callers hold mmvm_lock. A direct kernel mapping uses KBASE + physical. */
static int kernel_ram_range(struct krnl_t *krnl, addr_t address, addr_t size,
                            addr_t *physical)
{
  struct memphy_struct *ram = krnl->mram;
  if (address < MM_USER_LIMIT || size == 0 || krnl->krnl_pgd == NULL ||
      ram == NULL || ram->storage == NULL || ram->maxsz <= 0)
    return -1;
  addr_t start = address - MM_USER_LIMIT;
  if (start >= MM_USER_LIMIT || size > MM_USER_LIMIT - start ||
      start >= (addr_t)ram->maxsz || size > (addr_t)ram->maxsz - start)
    return -1;
  addr_t last = (address + size - 1) / MM_PAGE_SIZE;
  if (last >= PAGING_MAX_PGN)
    return -1;
  for (addr_t page = address / MM_PAGE_SIZE; page <= last; ++page) {
    addr_t pte = krnl->krnl_pgd[page];
    if (!PAGING_PAGE_PRESENT(pte) || (pte & PAGING_PTE_SWAPPED_MASK) ||
        PAGING_PTE_FPN(pte) != page - MM_USER_LIMIT / MM_PAGE_SIZE)
      return -1;
  }
  *physical = start;
  return 0;
}

static int free_kernel_region(struct pcb_t *caller, struct vm_rg_struct *rg)
{
  struct krnl_t *krnl = caller->krnl;
  addr_t physical, size = rg->rg_end - rg->rg_start;
  if (krnl == NULL || kernel_ram_range(krnl, rg->rg_start, size, &physical) != 0)
    return -1;
  if (dma_range_busy(physical, size))
    return -EAGAIN;
  addr_t first = physical / MM_PAGE_SIZE;
  addr_t last = (physical + size - 1) / MM_PAGE_SIZE;
  struct memphy_struct *ram = krnl->mram;
  struct framephy_struct **link = &ram->used_fp_list;
  while (*link != NULL) {
    struct framephy_struct *frame = *link;
    if (frame->fpn < first || frame->fpn > last) {
      link = &frame->fp_next;
      continue;
    }
    krnl->krnl_pgd[MM_USER_LIMIT / MM_PAGE_SIZE + frame->fpn] = 0;
    *link = frame->fp_next;
    frame->owner = NULL;
    frame->fp_next = ram->free_fp_list;
    ram->free_fp_list = frame;
  }
  *rg = (struct vm_rg_struct){0};
  return 0;
}

/*__alloc - allocate a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *@alloc_addr: address of allocated memory region
 *
 */
int __alloc(struct pcb_t *caller, int vmaid, int rgid, addr_t size, addr_t *alloc_addr)
{
  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      alloc_addr == NULL || size == 0 || size > INT32_MAX ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)
    return -1;
  if (vmaid == VM_AREA_AUTO) {
    vmaid = VM_AREA_SMALL;
#ifndef MM64
    if (size > MM_MEDIUM_MAX_SIZE)
      vmaid = VM_AREA_LARGE;
    else if (size > MM_SMALL_MAX_SIZE)
      vmaid = VM_AREA_MEDIUM;
#endif
  }
  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL)
    return -1;
  /*Allocate at the toproof */
  pthread_mutex_lock(&mmvm_lock);
  if (caller->mm->symrgtbl[rgid].rg_start != caller->mm->symrgtbl[rgid].rg_end) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  struct vm_rg_struct rgnode;

  if (get_free_vmrg_area(caller, vmaid, size, &rgnode) == 0)
  {
    caller->mm->symrgtbl[rgid] = rgnode;
    *alloc_addr = rgnode.rg_start;

    pthread_mutex_unlock(&mmvm_lock);
    return 0;
  }

  /* TODO get_free_vmrg_area FAILED handle the region management (Fig.6)*/
  /* Advance sbrk by bytes; extend mappings only when the current pages end. */
  addr_t start = cur_vma->sbrk;
  const addr_t limit = user_vma_max_end(cur_vma);
  if (start >= limit || size > limit - start) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  addr_t end = start + size;
  if (end > cur_vma->vm_end) {
    /* TODO INCREASE THE LIMIT through the kernel allocation path. */
    int status = inc_vma_limit(caller, vmaid, end - cur_vma->vm_end);
    if (status != 0) {
      pthread_mutex_unlock(&mmvm_lock);
      return status;
    }
  }
  caller->mm->symrgtbl[rgid] = (struct vm_rg_struct){
      .vmaid = vmaid, .rg_start = start, .rg_end = end
  };
  cur_vma->sbrk = end;
  *alloc_addr = start;
  pthread_mutex_unlock(&mmvm_lock);
  return 0;



}

/*__free - remove a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __free(struct pcb_t *caller, int vmaid, int rgid)
{
  if (caller == NULL || caller->mm == NULL ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)
    return -1;
  pthread_mutex_lock(&mmvm_lock);
  /* TODO: Manage the collect freed region to freerg_list */
  struct vm_rg_struct *region = get_symrg_byid(caller->mm, rgid);
  if (region == NULL || region->rg_start >= region->rg_end ||
      (vmaid != VM_AREA_AUTO && region->vmaid != vmaid)) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  if (region->rg_start >= MM_USER_LIMIT) {
    int status = free_kernel_region(caller, region);
    pthread_mutex_unlock(&mmvm_lock);
    return status;
  }
  addr_t last = (region->rg_end - 1) / MM_PAGE_SIZE;
  for (addr_t pgn = region->rg_start / MM_PAGE_SIZE; pgn <= last; ++pgn) {
    addr_t pte = pte_get_entry(caller->mm, pgn, caller);
    if (PAGING_PAGE_PRESENT(pte) && !(pte & PAGING_PTE_SWAPPED_MASK) &&
        dma_range_busy((uint64_t)PAGING_PTE_FPN(pte) * MM_PAGE_SIZE, MM_PAGE_SIZE)) {
      pthread_mutex_unlock(&mmvm_lock);
      return -EAGAIN;
    }
  }
  struct vm_rg_struct *node = malloc(sizeof(*node));
  if (node == NULL) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  *node = *region;
  node->rg_next = NULL;
  if (enlist_vm_freerg_list(caller->mm, node) != 0) {
    free(node);
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  *region = (struct vm_rg_struct){0};
  pthread_mutex_unlock(&mmvm_lock);
  return 0;
}

/*liballoc - PAGING-based allocate a region memory
 *@proc:  Process executing the instruction
 *@size: allocated size
 *@reg_index: memory region ID (used to identify variable in symbole table)
 */
int liballoc(struct pcb_t *proc, addr_t size, uint32_t reg_index)
{
  if (proc == NULL || reg_index >= sizeof(proc->regs) / sizeof(proc->regs[0]))
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_ALLOC_REGION, .a2 = size, .a3 = reg_index};
  int val = _syscall(proc->krnl, proc->pid, 17, &request);
  if (val != 0)
    return val;
  proc->regs[reg_index] = request.a2;
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  /* By default using vmaid = 0 */
  return val;
}

/*libfree - PAGING-based free a region memory
 *@proc: Process executing the instruction
 *@size: allocated size
 *@reg_index: memory region ID (used to identify variable in symbole table)
 */

int libfree(struct pcb_t *proc, uint32_t reg_index)
{
  if (proc == NULL)
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_FREE_REGION, .a2 = reg_index};
  int val = _syscall(proc->krnl, proc->pid, 17, &request);
  if (val != 0)
    return val;
printf("%s:%d\n",__func__,__LINE__);
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif
  return 0;//val;
}

/*pg_getpage - get the page in ram
 *@mm: memory region
 *@pagenum: PGN
 *@framenum: return FPN
 *@caller: caller
 *
 */
int pg_getpage(struct mm_struct *mm, addr_t pgn, addr_t *fpn, struct pcb_t *caller)
{
  if (mm == NULL || caller == NULL || fpn == NULL)
    return -1;

  uint64_t pte = pte_get_entry(mm, pgn, caller);
  int present = PAGING_PAGE_PRESENT(pte) != 0;
  int swapped = (pte & PAGING_PTE_SWAPPED_MASK) != 0;

  if (present && !swapped) {
    *fpn = PAGING_PTE_FPN(pte);
    return 0;
  }
  if (present || !swapped || caller->krnl == NULL)
    return -1;

  struct krnl_t *krnl = caller->krnl;
  struct memphy_struct *ram = krnl->mram;
  addr_t swap_id = PAGING_PTE_SWPTYP(pte);
  struct memphy_struct *swap = swap_device(krnl, swap_id);
  addr_t swap_fpn = PAGING_PTE_SWP(pte);
  if (ram == NULL || swap == NULL || ram == swap ||
      ram->storage == NULL || ram->maxsz <= 0 ||
      swap->storage == NULL || swap->maxsz <= 0 ||
      swap_fpn >= (addr_t)swap->maxsz / MM_PAGE_SIZE)
    return -1;

  /* The paged read/write paths hold mmvm_lock during this transfer. */
  for (struct framephy_struct *frame = swap->free_fp_list; frame != NULL;
       frame = frame->fp_next) {
    if (frame->fpn == swap_fpn)
      return -1;
  }

  struct pgn_t *page = malloc(sizeof(*page));
  if (page == NULL)
    return -1;

  /* TODO: Initialize the target frame storing our variable. */
  struct framephy_struct *ram_slot = ram->free_fp_list;
  addr_t ram_fpn;
  if (ram_slot == NULL) {
    /* TODO: Implement swap frame from MEMRAM to MEMSWP and vice versa.
     * Exchange in the incoming page's own slot, even when every slot is busy.
     */
    struct pgn_t *victim;
    int status = oldest_evictable(krnl, &victim);
    if (status != 0) {
      free(page);
      return status;
    }
    struct pcb_t *owner = victim->owner;
    addr_t old_pgn = victim->pgn;
    addr_t entry = pte_get_entry(owner->mm, old_pgn, owner);
    ram_fpn = PAGING_PTE_FPN(entry);
    if (!PAGING_PAGE_PRESENT(entry) || (entry & PAGING_PTE_SWAPPED_MASK) ||
        ram_fpn >= (addr_t)ram->maxsz / MM_PAGE_SIZE ||
        pte_set_fpn(mm, pgn, ram_fpn, caller) != 0) {
      free(page);
      return -1;
    }
    if (pte_set_swap(owner, old_pgn, swap_id, swap_fpn) != 0) {
      pte_set_entry(mm, pgn, pte, caller);
      free(page);
      return -1;
    }
    BYTE temporary[MM_PAGE_SIZE];
    BYTE *resident = ram->storage + ram_fpn * MM_PAGE_SIZE;
    BYTE *backing = swap->storage + swap_fpn * MM_PAGE_SIZE;
    memcpy(temporary, backing, MM_PAGE_SIZE);
    memcpy(backing, resident, MM_PAGE_SIZE);
    memcpy(resident, temporary, MM_PAGE_SIZE);
    remove_resident(owner, old_pgn);
  } else {
    ram_fpn = ram_slot->fpn;
    if (__swap_cp_page(swap, swap_fpn, ram, ram_fpn) != 0 ||
        pte_set_fpn(mm, pgn, ram_fpn, caller) != 0) {
      free(page);
      return -1;
    }
    ram->free_fp_list = ram_slot->fp_next;
    ram_slot->fpn = swap_fpn;
    ram_slot->owner = NULL;
    ram_slot->fp_next = swap->free_fp_list;
    swap->free_fp_list = ram_slot;
  }

  page->pgn = pgn;
  page->pg_next = mm->fifo_pgn;
  mm->fifo_pgn = page;
  track_resident(caller, page);
  *fpn = ram_fpn;
  return 0;
}

/*pg_getval - read value at given offset
 *@mm: memory region
 *@addr: virtual address to acess
 *@value: value
 *
 */
int pg_getval(struct mm_struct *mm, addr_t addr, BYTE *data, struct pcb_t *caller)
{
  /* TODO MEMPHY READ after the kernel has validated this PID and user region. */
  if (data == NULL)
    return -1;
  addr_t fpn;
  int status = pg_getpage(mm, addr / MM_PAGE_SIZE, &fpn, caller);
  if (status != 0)
    return status;
  addr_t physical = fpn * MM_PAGE_SIZE + addr % MM_PAGE_SIZE;
  if (dma_range_busy(physical, 1))
    return -EAGAIN;
  return MEMPHY_read(caller->krnl->mram, physical, data);
}

/*pg_setval - write value to given offset
 *@mm: memory region
 *@addr: virtual address to acess
 *@value: value
 *
 */
int pg_setval(struct mm_struct *mm, addr_t addr, BYTE value, struct pcb_t *caller)
{
  /* TODO MEMPHY WRITE after the kernel has validated this PID and user region. */
  addr_t page = addr / MM_PAGE_SIZE, fpn;
  int status = pg_getpage(mm, page, &fpn, caller);
  if (status != 0)
    return status;
  addr_t physical = fpn * MM_PAGE_SIZE + addr % MM_PAGE_SIZE;
  if (dma_range_busy(physical, 1))
    return -EAGAIN;
  status = MEMPHY_write(caller->krnl->mram, physical, value);
  if (status == 0)
    status = pte_set_entry(mm, page, pte_get_entry(mm, page, caller) | PAGING_PTE_DIRTY_MASK, caller);
  return status;
}

/*__read - read value in region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@offset: offset to acess in memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __read(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
//struct vm_area_struct *cur_vma = get_vma_by_num(caller->krnl->mm, vmaid);

  /* TODO Invalid memory identify */
  pthread_mutex_lock(&mmvm_lock);
  addr_t address;
  int status = region_address(caller, vmaid, rgid, 0, offset, 1, &address);
  if (status == 0)
    status = data == NULL ? -1 : pg_getval(caller->mm, address, data, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return status;
}

/*libread - PAGING-based read a region memory */
int libread(
    struct pcb_t *proc, // Process executing the instruction
    uint32_t source,    // Index of source register
    addr_t offset,    // Source address = [source] + [offset]
    uint32_t* destination)
{
  if (proc == NULL || destination == NULL)
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_READ_REGION, .a2 = source, .a3 = offset};
  int val = _syscall(proc->krnl, proc->pid, 17, &request);
  if (val == 0)
    *destination = request.a3;
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  return val;
}

/*__write - write a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@offset: offset to acess in memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __write(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
  pthread_mutex_lock(&mmvm_lock);
  addr_t address;
  int status = region_address(caller, vmaid, rgid, 0, offset, 1, &address);
  if (status == 0)
    status = pg_setval(caller->mm, address, value, caller);

  pthread_mutex_unlock(&mmvm_lock);
  return status;
}

/*libwrite - PAGING-based write a region memory */
int libwrite(
    struct pcb_t *proc,   // Process executing the instruction
    BYTE data,            // Data to be wrttien into memory
    uint32_t destination, // Index of destination register
    addr_t offset)
{
  if (proc == NULL)
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_WRITE_REGION, .a2 = destination,
                            .a3 = offset, .a4 = (unsigned char)data};
  int val = _syscall(proc->krnl, proc->pid, 17, &request);
  if (val != 0)
    return val;
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  return val;
}


/*libkmem_malloc- alloc region memory in kmem
 *@caller: caller
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: memory size
 */

int libkmem_malloc(struct pcb_t * caller, uint32_t size, uint32_t reg_index)
{
  /* 
   * TODO: provide OS level management
   *       and forward the request to helper
   */
  struct sc_regs request = {.a1 = SYSMEM_KMALLOC, .a2 = size, .a3 = reg_index};

  /* 
   * TODO: provide OS kmem allocation validation
   */

  if (caller == NULL || reg_index >= sizeof(caller->regs) / sizeof(caller->regs[0]))
    return -1;
  if (_syscall(caller->krnl, caller->pid, 17, &request) != 0)
    return -1;
  caller->regs[reg_index] = request.a2;
  return 0;
}


/*kmalloc - alloc region memory in kmem
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: memory size
 *@alloc_addr: allocated address
 */
addr_t __kmalloc(struct pcb_t *caller, int vmaid, int rgid, addr_t size, addr_t *alloc_addr)
{
  /* TODO: provide OS kernel memory allocation
   *       update krnl_pgd for OS kernel level management */

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      alloc_addr == NULL || vmaid != 0 || size == 0 || size > MM_USER_LIMIT)
    return (addr_t)-1;
  struct krnl_t *krnl = caller->krnl;
  struct memphy_struct *ram = krnl->mram;
  struct vm_area_struct *area = get_vma_by_num(krnl->mm, vmaid);
  struct vm_rg_struct *rg = get_symrg_byid(caller->mm, rgid);
  if (rg == NULL || area == NULL || area->vm_start != MM_USER_LIMIT ||
      MM_USER_LIMIT / MM_PAGE_SIZE >= PAGING_MAX_PGN || krnl->krnl_pgd == NULL ||
      ram == NULL || ram->storage == NULL || ram->maxsz <= 0)
    return (addr_t)-1;

  addr_t frames = (addr_t)ram->maxsz / MM_PAGE_SIZE;
  if (frames > MM_USER_LIMIT / MM_PAGE_SIZE)
    frames = MM_USER_LIMIT / MM_PAGE_SIZE;
  addr_t needed = (size - 1) / MM_PAGE_SIZE + 1;
  if (needed > frames)
    return (addr_t)-1;

  /* FREE and swap can return frames in any order. Search by frame number. */
  unsigned char *available = calloc(frames, sizeof(*available));
  if (available == NULL)
    return (addr_t)-1;
  pthread_mutex_lock(&mmvm_lock);
  addr_t status = (addr_t)-1;
  if (rg->rg_start != rg->rg_end)
    goto out;
  addr_t base_page = MM_USER_LIMIT / MM_PAGE_SIZE;
  for (struct framephy_struct *f = ram->free_fp_list; f != NULL; f = f->fp_next)
    if (f->fpn < frames && krnl->krnl_pgd[base_page + f->fpn] == 0)
      available[f->fpn] = 1;

  addr_t run = 0, end = 0;
  while (end < frames && run < needed) {
    run = available[end] ? run + 1 : 0;
    ++end;
  }
  if (run < needed)
    goto out;
  addr_t first = end - needed;
  struct framephy_struct **link = &ram->free_fp_list;
  while (*link != NULL) {
    struct framephy_struct *f = *link;
    if (f->fpn < first || f->fpn >= end) {
      link = &f->fp_next;
      continue;
    }
    *link = f->fp_next;
    f->owner = krnl->mm;
    f->fp_next = ram->used_fp_list;
    ram->used_fp_list = f;
    krnl->krnl_pgd[base_page + f->fpn] = PAGING_PTE_PRESENT_MASK | f->fpn;
  }
  memset(ram->storage + first * MM_PAGE_SIZE, 0, needed * MM_PAGE_SIZE);
  addr_t start = MM_USER_LIMIT + first * MM_PAGE_SIZE;
  *rg = (struct vm_rg_struct){.vmaid = vmaid, .rg_start = start, .rg_end = start + size};
  if (area->sbrk < rg->rg_end)
    area->sbrk = rg->rg_end;
  addr_t mapped_end = MM_USER_LIMIT + end * MM_PAGE_SIZE;
  if (area->vm_end < mapped_end)
    area->vm_end = mapped_end;
  *alloc_addr = start;
  status = 0;

out:
  pthread_mutex_unlock(&mmvm_lock);
  free(available);
  return status;
}



/*libmem_dma_memcpy - DMA memcpy
 *@caller: caller
 *@src: source region
 *@dst: destination region
 *@offset: memory offset
 *@size: copied data size
 */
static int dma_phys_range(struct pcb_t *caller, uint32_t rgid, addr_t offset,
                          addr_t length, uint64_t *physical)
{
  struct vm_rg_struct *region = get_symrg_byid(caller->mm, rgid);
  if (region == NULL || region->rg_start >= region->rg_end ||
      offset >= region->rg_end - region->rg_start ||
      length > region->rg_end - region->rg_start - offset)
    return -1;

  addr_t start = region->rg_start + offset;
  if (region->rg_start >= MM_USER_LIMIT) {
    addr_t pa;
    if (kernel_ram_range(caller->krnl, start, length, &pa) != 0)
      return -1;
    *physical = pa;
    return 0;
  }
  if (region->rg_end > MM_USER_LIMIT)
    return -1;
  addr_t first = start / MM_PAGE_SIZE;
  addr_t last = (start + length - 1) / MM_PAGE_SIZE;
  addr_t first_fpn = PAGING_PTE_FPN(pte_get_entry(caller->mm, first, caller));
  for (addr_t page = first; page <= last; ++page) {
    addr_t pte = pte_get_entry(caller->mm, page, caller);
    if (!PAGING_PAGE_PRESENT(pte) || (pte & PAGING_PTE_SWAPPED_MASK) ||
        PAGING_PTE_FPN(pte) != first_fpn + page - first)
      return -1;
  }
  *physical = (uint64_t)first_fpn * MM_PAGE_SIZE + start % MM_PAGE_SIZE;
  return 0;
}

int libmem_dma_memcpy(struct pcb_t *caller, uint32_t src, uint32_t dst, uint32_t offset, uint32_t size)
{
  /* TODO: provide asynchronous DMA memcpy for the validated regions. */
  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      src >= PAGING_MAX_SYMTBL_SZ || dst >= PAGING_MAX_SYMTBL_SZ ||
      size == 0 || size % 4 != 0)
    return -1;

  struct memphy_struct *ram = caller->krnl->mram;
  if (ram == NULL || ram->storage == NULL || ram->maxsz <= 0)
    return -1;

  uint64_t src_pa, dst_pa;
  int status = -1;
  pthread_mutex_lock(&mmvm_lock);
  if (dma_phys_range(caller, src, offset, size, &src_pa) == 0 &&
      dma_phys_range(caller, dst, offset, size, &dst_pa) == 0 &&
      src_pa % 4 == 0 && dst_pa % 4 == 0 &&
      src_pa + size <= (uint64_t)ram->maxsz && dst_pa + size <= (uint64_t)ram->maxsz &&
      (src_pa + size <= dst_pa || dst_pa + size <= src_pa))
    status = dma_enqueue_request(src_pa, dst_pa, size);
  pthread_mutex_unlock(&mmvm_lock);
  return status;
}


/* A later page fault can fail after earlier destination pages were written.
 * With mmvm_lock held, each completed page is still in RAM or in active swap.
 * Restore its saved bytes in the current backing store without a new fault. */
static void restore_user_prefix(struct pcb_t *caller, addr_t address,
                                const BYTE *saved, addr_t size)
{
  while (size > 0) {
    addr_t off = address % MM_PAGE_SIZE;
    addr_t count = MM_PAGE_SIZE - off;
    if (count > size)
      count = size;
    addr_t pte = pte_get_entry(caller->mm, address / MM_PAGE_SIZE, caller);
    struct memphy_struct *device = caller->krnl->mram;
    addr_t frame = PAGING_PTE_FPN(pte);
    if (pte & PAGING_PTE_SWAPPED_MASK) {
      device = swap_device(caller->krnl, PAGING_PTE_SWPTYP(pte));
      frame = PAGING_PTE_SWP(pte);
    }
    memcpy(device->storage + frame * MM_PAGE_SIZE + off, saved, count);
    address += count;
    saved += count;
    size -= count;
  }
}

int copy_between_spaces(struct pcb_t *caller, uint32_t source, uint32_t destination,
                        addr_t offset, addr_t size, enum copy_direction direction)
{
  if (source >= PAGING_MAX_SYMTBL_SZ || destination >= PAGING_MAX_SYMTBL_SZ)
    return -1;
  int to_user = direction == TO_USER;
  addr_t user, kernel, kernel_pa;
  int status = -1;
  BYTE *saved = NULL;
  pthread_mutex_lock(&mmvm_lock);
  if (region_address(caller, VM_AREA_AUTO, to_user ? destination : source, 0,
                     to_user ? offset : 0, size, &user) != 0 ||
      region_address(caller, 0, to_user ? source : destination, 1,
                     to_user ? 0 : offset, size, &kernel) != 0)
    goto out;
  if (size == 0) {
    status = 0;
    goto out;
  }
  if (kernel_ram_range(caller->krnl, kernel, size, &kernel_pa) != 0)
    goto out;
  if (dma_range_busy(kernel_pa, size)) {
    status = -EAGAIN;
    goto out;
  }

  saved = malloc(size);
  if (saved == NULL)
    goto out;
  struct memphy_struct *ram = caller->krnl->mram;
  BYTE *kernel_bytes = ram->storage + kernel_pa;
  for (addr_t done = 0; done < size;) {
    addr_t va = user + done, page = va / MM_PAGE_SIZE, off = va % MM_PAGE_SIZE;
    addr_t count = MM_PAGE_SIZE - off;
    if (count > size - done)
      count = size - done;
    addr_t fpn;
    int rc = pg_getpage(caller->mm, page, &fpn, caller);
    if (rc == 0 && fpn >= (addr_t)ram->maxsz / MM_PAGE_SIZE) rc = -1;
    if (rc == 0 && dma_range_busy(fpn * MM_PAGE_SIZE + off, count)) rc = -EAGAIN;
    if (rc != 0) {
      status = rc;
      if (to_user)
        restore_user_prefix(caller, user, saved, done);
      goto out;
    }
    BYTE *user_bytes = ram->storage + fpn * MM_PAGE_SIZE + off;
    memcpy(saved + done, user_bytes, count);
    if (to_user) {
      memcpy(user_bytes, kernel_bytes + done, count);
      caller->mm->pgd[page] |= PAGING_PTE_DIRTY_MASK;
    }
    done += count;
  }
  if (!to_user) {
    memcpy(kernel_bytes, saved, size);
    for (addr_t page = kernel / MM_PAGE_SIZE; page <= (kernel + size - 1) / MM_PAGE_SIZE; ++page)
      caller->krnl->krnl_pgd[page] |= PAGING_PTE_DIRTY_MASK;
  }
  status = 0;
out:
  pthread_mutex_unlock(&mmvm_lock);
  free(saved);
  return status;
}

int libkmem_copy_from_user(struct pcb_t *caller, uint32_t source, uint32_t destination, uint32_t offset, uint32_t size)
{
  /* TODO: provide OS level management kmem
   */
  /*
   * TODO: Map kernel address range
   */
  //__read_user_mem(...)
  //__write_kernel_mem(...);

  if (caller == NULL)
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_COPY_FROM_USER, .a2 = source,
                            .a3 = destination, .a4 = offset, .a5 = size};
  return _syscall(caller->krnl, caller->pid, 17, &request);
}

int libkmem_copy_to_user(struct pcb_t *caller, uint32_t source, uint32_t destination, uint32_t offset, uint32_t size)
{
  /* TODO: provide OS level management kmem
   */
  /*
   * TODO: Map kernel address range
   */
  //__read_kernel_mem(...)
  //__write_user_mem(...);

  if (caller == NULL)
    return -1;
  struct sc_regs request = {.a1 = SYSMEM_COPY_TO_USER, .a2 = source,
                            .a3 = destination, .a4 = offset, .a5 = size};
  return _syscall(caller->krnl, caller->pid, 17, &request);
}

static int kernel_byte_address(struct pcb_t *caller, int vmaid, int rgid, addr_t offset,
                               addr_t *physical)
{
  addr_t va;
  if (region_address(caller, vmaid, rgid, 1, offset, 1, &va) != 0 ||
      kernel_ram_range(caller->krnl, va, 1, physical) != 0)
    return -1;
  return dma_range_busy(*physical, 1) ? -EAGAIN : 0;
}

/*__read_kernel_mem - read value in kernel region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __read_kernel_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
  /* TODO: provide OS memory operator for kernel memory region */
  //krnl->krnl_pgd ... or krnl->pgd ... based on kmem implementation strategy

  addr_t pa;
  pthread_mutex_lock(&mmvm_lock);
  int status = kernel_byte_address(caller, vmaid, rgid, offset, &pa);
  if (status == 0)
    status = MEMPHY_read(caller->krnl->mram, pa, data);
  pthread_mutex_unlock(&mmvm_lock);
  return status;
}

/*__write_kernel_mem - write a kernel region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __write_kernel_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
  /* TODO: provide OS memory operator for kernel memory region */
  //krnl->krnl_pgd ... or krnl->pgd ... based on kmem implementation strategy

  addr_t pa;
  pthread_mutex_lock(&mmvm_lock);
  int status = kernel_byte_address(caller, vmaid, rgid, offset, &pa);
  if (status == 0) {
    status = MEMPHY_write(caller->krnl->mram, pa, value);
    if (status == 0)
      caller->krnl->krnl_pgd[(MM_USER_LIMIT + pa) / MM_PAGE_SIZE] |= PAGING_PTE_DIRTY_MASK;
  }
  pthread_mutex_unlock(&mmvm_lock);
  return status;
}

/*__read_user_mem - read value in user region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __read_user_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
  /* TODO: provide OS level management user memory access */
  //krnl->pgd ... or krnl->krnl_pgd  ... based on kmem implementation strategy

  return __read(caller, vmaid, rgid, offset, data);
}


/*__write_user_mem - write a user region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __write_user_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
  /* TODO: provide OS level management user memory access */
  //krnl->pgd ... or krnl->krnl_pgd  ... based on kmem implementation strategy

  return __write(caller, vmaid, rgid, offset, value);
}


/* Return the user pages and kernel allocations of a finished process.
 * Pages already released are skipped if cleanup resumes after an error.
 */
int free_pcb_memph(struct pcb_t *caller)
{
  if (caller == NULL || caller->mm == NULL ||
      caller->mm->pgd == NULL || caller->krnl == NULL)
    return -1;

  const addr_t user_pages = MM_USER_LIMIT / MM_PAGE_SIZE;
  if (user_pages > PAGING_MAX_PGN)
    return -1;

  struct mm_struct *mm = caller->mm;
  struct krnl_t *krnl = caller->krnl;
  int status = -1;
  pthread_mutex_lock(&mmvm_lock);

  for (addr_t pgn = 0; pgn < user_pages; ++pgn) {
    addr_t pte = mm->pgd[pgn];
    int present = PAGING_PAGE_PRESENT(pte) != 0;
    int swapped = (pte & PAGING_PTE_SWAPPED_MASK) != 0;

    if (!present && !swapped)
      continue;
    if (present && swapped)
      goto out;

    struct memphy_struct *device;
    addr_t fpn;
    if (present) {
      device = krnl->mram;
      fpn = PAGING_PTE_FPN(pte);
      if (dma_range_busy((uint64_t)fpn * MM_PAGE_SIZE, MM_PAGE_SIZE)) {
        status = -EAGAIN;
        goto out;
      }
    } else {
      addr_t swap_id = PAGING_PTE_SWPTYP(pte);
      device = swap_device(krnl, swap_id);
      fpn = PAGING_PTE_SWP(pte);
    }

    if (MEMPHY_put_freefp(device, fpn) != 0)
      goto out;
    if (present)
      remove_resident(caller, pgn);
    mm->pgd[pgn] = 0;
  }

  for (int id = 0; id < PAGING_MAX_SYMTBL_SZ; ++id) {
    struct vm_rg_struct *rg = &mm->symrgtbl[id];
    if (rg->rg_start >= MM_USER_LIMIT && rg->rg_start < rg->rg_end) {
      status = free_kernel_region(caller, rg);
      if (status != 0)
        goto out;
    }
  }
  status = 0;

out:
  pthread_mutex_unlock(&mmvm_lock);
  return status;
}


/*find_victim_page - find victim page
 *@caller: caller
 *@pgn: return page number
 *
 */
int find_victim_page(struct mm_struct *mm, addr_t *retpgn)
{
  if (mm == NULL || retpgn == NULL) {
    return -1;
  }
  struct pgn_t *pg = mm->fifo_pgn;
  /* TODO: Implement the theorical mechanism to find the victim page */
  int status = pg == NULL ? -1 : -EAGAIN;
  for (; pg != NULL; pg = pg->pg_next) {
    if (pg->owner != NULL) {
      addr_t pte = pte_get_entry(mm, pg->pgn, pg->owner);
      if (dma_range_busy((uint64_t)PAGING_PTE_FPN(pte) * MM_PAGE_SIZE, MM_PAGE_SIZE))
        continue;
    }
    /* New entries are at the head. Keep the last eligible page. */
    *retpgn = pg->pgn;
    status = 0;
  }
  return status;
}

/*get_free_vmrg_area - get a free vm region
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@size: allocated size
 *
 */
int get_free_vmrg_area(struct pcb_t *caller, int vmaid, int size, struct vm_rg_struct *newrg)
{
  if (caller == NULL || newrg == NULL || size <= 0)
    return -1;
  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL)
    return -1;

  struct vm_rg_struct *rgit = cur_vma->vm_freerg_list;

  if (rgit == NULL)
    return -1;

  /* Probe unintialized newrg */
  newrg->rg_start = newrg->rg_end = -1;

  /* Traverse on list of free vm region to find a fit space */
  while (rgit != NULL)
  {
    if (rgit->rg_start < rgit->rg_end && (addr_t)size <= rgit->rg_end - rgit->rg_start)
    { /* Current region has enough space */
      *newrg = (struct vm_rg_struct){
        .vmaid = vmaid, .rg_start = rgit->rg_start, .rg_end = rgit->rg_start + size
      };

      /* Update left space in chosen region */
      if (rgit->rg_start + size < rgit->rg_end)
      {
        rgit->rg_start = rgit->rg_start + size;
      }
      else
      { /*Use up all space, remove current node */
        /*Clone next rg node */
        struct vm_rg_struct *nextrg = rgit->rg_next;

        /*Cloning */
        if (nextrg != NULL)
        {
          rgit->rg_start = nextrg->rg_start;
          rgit->rg_end = nextrg->rg_end;

          rgit->rg_next = nextrg->rg_next;

          free(nextrg);
        }
        else
        {                                /*End of free list */
          rgit->rg_start = rgit->rg_end; // dummy, size 0 region
          rgit->rg_next = NULL;
        }
      }
      break;
    }
    else
    {
      rgit = rgit->rg_next; // Traverse next rg
    }
  }

  if (newrg->rg_start == (addr_t)-1) // new region not found
    return -1;

  return 0;
}

// #endif
