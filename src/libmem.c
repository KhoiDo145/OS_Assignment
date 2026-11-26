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
static pthread_mutex_t kmm_lock = PTHREAD_MUTEX_INITIALIZER;

/*enlist_vm_freerg_list - add new rg to freerg_list
 *@mm: memory region
 *@rg_elmt: new region
 *
 */
int enlist_vm_freerg_list(struct mm_struct *mm, struct vm_rg_struct *rg_elmt)
{
  struct vm_rg_struct *rg_node = mm->mmap->vm_freerg_list;

  if (rg_elmt->rg_start >= rg_elmt->rg_end)
    return -1;

  rg_elmt->rg_next = rg_node;

  /* Enlist the new region */
  mm->mmap->vm_freerg_list = rg_elmt;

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
      alloc_addr == NULL || vmaid != 0 || size == 0 || size > INT32_MAX ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ ||
      caller->mm->symrgtbl[rgid].rg_start != caller->mm->symrgtbl[rgid].rg_end ||
      get_vma_by_num(caller->mm, vmaid) == NULL)
    return -1;
  /*Allocate at the toproof */
  pthread_mutex_lock(&mmvm_lock);
  struct vm_rg_struct rgnode;
  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  int inc_sz=0;

  if (get_free_vmrg_area(caller, vmaid, size, &rgnode) == 0)
  {
    caller->mm->symrgtbl[rgid].rg_start = rgnode.rg_start;
    caller->mm->symrgtbl[rgid].rg_end = rgnode.rg_end;
 
    *alloc_addr = rgnode.rg_start;

    pthread_mutex_unlock(&mmvm_lock);
    return 0;
  }

  /* TODO get_free_vmrg_area FAILED handle the region management (Fig.6)*/
  /* Advance sbrk by bytes; extend mappings only when the current pages end. */
  addr_t start = cur_vma->sbrk;
  const addr_t user_limit = MM_USER_LIMIT;
  if (start >= user_limit || size > user_limit - start) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  addr_t end = start + size;
  if (end > cur_vma->vm_end) {
    struct sc_regs request = {0};
    request.a1 = SYSMEM_INC_OP;
    request.a2 = vmaid;
    request.a3 = end - cur_vma->vm_end;
    if (_syscall(caller->krnl, caller->pid, 17, &request) != 0) {
      pthread_mutex_unlock(&mmvm_lock);
      return -1;
    }
  }
  caller->mm->symrgtbl[rgid] = (struct vm_rg_struct){
      .vmaid = vmaid, .rg_start = start, .rg_end = end
  };
  cur_vma->sbrk = end;
  *alloc_addr = start;
  pthread_mutex_unlock(&mmvm_lock);
  return 0;


  /*Attempt to increate limit to get space */
#ifdef MM64
  inc_sz = (uint32_t)(size/(int)MM_PAGE_SIZE);
  inc_sz = inc_sz + 1;
#else
  inc_sz = PAGING_PAGE_ALIGNSZ(size);
#endif
  int old_sbrk;
  inc_sz = inc_sz + 1;

  old_sbrk = cur_vma->sbrk;

  /* TODO INCREASE THE LIMIT
   * SYSCALL 1 sys_memmap
   */
  struct sc_regs regs;
  regs.a1 = SYSMEM_INC_OP;
  regs.a2 = vmaid;
#ifdef MM64
  regs.a3 = size;
#else
  regs.a3 = PAGING_PAGE_ALIGNSZ(size);
#endif  
  _syscall(caller->krnl, caller->pid, 17, &regs); /* SYSCALL 17 sys_memmap */
  /*Successful increase limit */
  caller->mm->symrgtbl[rgid].rg_start = old_sbrk;
  caller->mm->symrgtbl[rgid].rg_end = old_sbrk + size;

  *alloc_addr = old_sbrk;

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
  if (caller == NULL || caller->mm == NULL || vmaid != 0 ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)
    return -1;
  pthread_mutex_lock(&mmvm_lock);
  struct vm_rg_struct *region = get_symrg_byid(caller->mm, rgid);
  if (region == NULL || region->rg_start >= region->rg_end) {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }
  addr_t last = (region->rg_end - 1) / MM_PAGE_SIZE;
  for (addr_t pgn = region->rg_start / MM_PAGE_SIZE; pgn <= last; ++pgn) {
    addr_t pte = pte_get_entry(caller->mm, pgn, caller);
    if (PAGING_PAGE_PRESENT(pte) && !(pte & PAGING_PTE_SWAPPED_MASK) &&
        dma_range_busy((uint64_t)PAGING_PTE_FPN(pte) * MM_PAGE_SIZE, MM_PAGE_SIZE)) {
      pthread_mutex_unlock(&mmvm_lock);
      return -1;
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
  addr_t  addr;
  int val = __alloc(proc, 0, reg_index, size, &addr);
  if (val == -1)
  {
    return -1;
  }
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
  int val = __free(proc, 0, reg_index);
  if (val == -1)
  {
    return -1;
  }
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
  struct memphy_struct *swap = krnl->active_mswp;
  addr_t swap_id = PAGING_PTE_SWPTYP(pte);
  addr_t swap_fpn = PAGING_PTE_SWP(pte);
  if (ram == NULL || swap == NULL || ram == swap ||
      swap_id >= PAGING_MAX_MMSWP || swap_id != krnl->active_mswp_id ||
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

  struct framephy_struct *ram_slot = ram->free_fp_list;
  if (ram_slot == NULL) {
    addr_t vicpgn;
    if (mm != caller->mm || find_victim_page(mm, &vicpgn) != 0 ||
        swap_out_user_page(caller, vicpgn) != 0) {
      free(page);
      return -1;
    }
    ram_slot = ram->free_fp_list;
  }

  addr_t ram_fpn = ram_slot->fpn;
  if (__swap_cp_page(swap, swap_fpn, ram, ram_fpn) != 0 ||
      pte_set_fpn(mm, pgn, ram_fpn, caller) != 0) {
    free(page);
    return -1;
  }

  /* Reuse the RAM free-list node for the released swap slot. */
  ram->free_fp_list = ram_slot->fp_next;
  ram_slot->fpn = swap_fpn;
  ram_slot->owner = NULL;
  ram_slot->fp_next = swap->free_fp_list;
  swap->free_fp_list = ram_slot;

  page->pgn = pgn;
  page->pg_next = mm->fifo_pgn;
  mm->fifo_pgn = page;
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
  addr_t pgn = addr / MM_PAGE_SIZE;
//int off = ...
  addr_t fpn;

  if (pg_getpage(mm, pgn, &fpn, caller) != 0)
    return -1; /* invalid page access */

//int phyaddr = ...

  /* TODO 
   *  MEMPHY_read(caller->krnl->mram, phyaddr, data);
   *  MEMPHY READ 
   *  SYSCALL 17 sys_memmap with SYSMEM_IO_READ
   */
  /* Use the page size selected by the active address mode. */
  addr_t virtual_addr = (addr_t)addr;
  addr_t entry = pte_get_entry(mm, virtual_addr / MM_PAGE_SIZE, caller);
  if (data == NULL || !PAGING_PAGE_PRESENT(entry) ||
      (entry & PAGING_PTE_SWAPPED_MASK) != 0)
    return -1;
  struct sc_regs request = {0};
  request.a1 = SYSMEM_IO_READ;
  request.a2 = PAGING_PTE_FPN(entry) * MM_PAGE_SIZE +
               virtual_addr % MM_PAGE_SIZE;
  int status = _syscall(caller->krnl, caller->pid, 17, &request);
  if (status == 0)
    *data = (BYTE)(unsigned char)request.a3;
  return status;


  return 0;
}

/*pg_setval - write value to given offset
 *@mm: memory region
 *@addr: virtual address to acess
 *@value: value
 *
 */
int pg_setval(struct mm_struct *mm, addr_t addr, BYTE value, struct pcb_t *caller)
{
  addr_t pgn = addr / MM_PAGE_SIZE;
//int off = ...
  addr_t fpn;

  /* Get the page to MEMRAM, swap from MEMSWAP if needed */
  if (pg_getpage(mm, pgn, &fpn, caller) != 0)
    return -1; /* invalid page access */


  /* TODO 
   *  MEMPHY_write(caller->krnl->mram, phyaddr, value);
   *  MEMPHY WRITE with SYSMEM_IO_WRITE 
   * SYSCALL 17 sys_memmap
   */
  addr_t virtual_addr = (addr_t)addr;
  addr_t entry = pte_get_entry(mm, virtual_addr / MM_PAGE_SIZE, caller);
  if (!PAGING_PAGE_PRESENT(entry) || (entry & PAGING_PTE_SWAPPED_MASK) != 0)
    return -1;
  struct sc_regs request = {0};
  request.a1 = SYSMEM_IO_WRITE;
  request.a2 = PAGING_PTE_FPN(entry) * MM_PAGE_SIZE +
               virtual_addr % MM_PAGE_SIZE;
  request.a3 = (unsigned char)value;
  int status = _syscall(caller->krnl, caller->pid, 17, &request);
  if (status == 0)
    status = pte_set_entry(mm, virtual_addr / MM_PAGE_SIZE,
                          entry | PAGING_PTE_DIRTY_MASK, caller);
  return status;


  return 0;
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
  struct vm_rg_struct *currg = get_symrg_byid(caller->mm, rgid);

//struct vm_area_struct *cur_vma = get_vma_by_num(caller->krnl->mm, vmaid);

  /* TODO Invalid memory identify */
  if (data == NULL || vmaid != 0 || rgid < 0 ||
      rgid >= PAGING_MAX_SYMTBL_SZ || currg == NULL ||
      currg->rg_start >= currg->rg_end ||
      offset >= currg->rg_end - currg->rg_start)
    return -1;
  pthread_mutex_lock(&mmvm_lock);
  int status = pg_getval(caller->mm, currg->rg_start + offset, data, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return status;


  pg_getval(caller->krnl->mm, currg->rg_start + offset, data, caller);

  return 0;
}

/*libread - PAGING-based read a region memory */
int libread(
    struct pcb_t *proc, // Process executing the instruction
    uint32_t source,    // Index of source register
    addr_t offset,    // Source address = [source] + [offset]
    uint32_t* destination)
{
  BYTE data;
printf("%s:%d\n",__func__,__LINE__);
  int val = __read(proc, 0, source, offset, &data);

  if (val == 0 && destination != NULL)
    *destination = (unsigned char)data;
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
  struct vm_rg_struct *currg = get_symrg_byid(caller->mm, rgid);

  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);

  if (currg == NULL || cur_vma == NULL || vmaid != 0 ||
      currg->rg_start >= currg->rg_end ||
      offset >= currg->rg_end - currg->rg_start) /* Invalid memory identify */
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  int status = pg_setval(caller->mm, currg->rg_start + offset, value, caller);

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
  int val = __write(proc, 0, destination, offset, data);
  if (val == -1)
  {
    return -1;
  }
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
//addr_t  addr;
//int val = ...

  /* 
   * TODO: provide OS kmem allocation validation
   */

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

  //struct krnl_t *krnl = caller->krnl;
  //krnl->symrgtbl...
  //krnl->krnl_pgd ...

  return 0;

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
      region->rg_end > MM_USER_LIMIT || offset >= region->rg_end - region->rg_start ||
      length > region->rg_end - region->rg_start - offset)
    return -1;

  addr_t start = region->rg_start + offset;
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


int libkmem_copy_from_user(struct pcb_t *caller, uint32_t source, uint32_t destination, uint32_t offset, uint32_t size)
{
  /* TODO: provide OS level management kmem
   */
  /*
   * TODO: Map kernel address range
   */
  //__read_user_mem(...)
  //__write_kernel_mem(...);

  return 0;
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

  return 1;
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

  return 0;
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

  return 0;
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

   return 0;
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

  return 0;
}


/*free_pcb_memphy - collect all memphy of pcb
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@incpgnum: number of page
 */
int free_pcb_memph(struct pcb_t *caller)
{
  pthread_mutex_lock(&mmvm_lock);
  int pagenum, fpn;
  uint32_t pte;

  for (pagenum = 0; pagenum < PAGING_MAX_PGN; pagenum++)
  {
    pte = caller->mm->pgd[pagenum];

    if (PAGING_PAGE_PRESENT(pte))
    {
      fpn = PAGING_FPN(pte);
      MEMPHY_put_freefp(caller->krnl->mram, fpn);
    }
    else
    {
      fpn = PAGING_SWP(pte);
      MEMPHY_put_freefp(caller->krnl->active_mswp, fpn);
    }
  }

  pthread_mutex_unlock(&mmvm_lock);
  return 0;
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
  if (!pg)
    return -1;
  while (pg->pg_next)
  {
    pg = pg->pg_next;
  }
  *retpgn = pg->pgn;
  return 0;
}

/*get_free_vmrg_area - get a free vm region
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@size: allocated size
 *
 */
int get_free_vmrg_area(struct pcb_t *caller, int vmaid, int size, struct vm_rg_struct *newrg)
{
  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);

  struct vm_rg_struct *rgit = cur_vma->vm_freerg_list;

  if (rgit == NULL)
    return -1;

  /* Probe unintialized newrg */
  newrg->rg_start = newrg->rg_end = -1;

  /* Traverse on list of free vm region to find a fit space */
  while (rgit != NULL)
  {
    if (rgit->rg_start + size <= rgit->rg_end)
    { /* Current region has enough space */
      newrg->rg_start = rgit->rg_start;
      newrg->rg_end = rgit->rg_start + size;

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

  if (newrg->rg_start == -1) // new region not found
    return -1;

  return 0;
}

// #endif
