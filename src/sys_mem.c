/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#include "common.h"
#include "os-mm.h"
#include "syscall.h"
#include "libmem.h"
#include "sched.h"
#include "dma.h"
#include <pthread.h>
#include <stdlib.h>

#ifdef MM64
#include "mm.h"
#else
#include "mm.h"
#endif

//typedef char BYTE;

struct memphy_struct *swap_device(struct krnl_t *krnl, addr_t id)
{
   if (id >= PAGING_MAX_MMSWP)
      return NULL;
   if (krnl->mswp != NULL)
      return krnl->mswp[id];
   return id == krnl->active_mswp_id ? krnl->active_mswp : NULL;
}

/* The same resident node belongs to the process list and the kernel FIFO. */
void track_resident(struct pcb_t *owner, struct pgn_t *node)
{
   struct krnl_t *krnl = owner->krnl;
   node->owner = owner;
   node->older = krnl->newest_page;
   node->newer = NULL;
   if (node->older != NULL)
      node->older->newer = node;
   else
      krnl->oldest_page = node;
   krnl->newest_page = node;
}

void remove_resident(struct pcb_t *owner, addr_t pgn)
{
   struct pgn_t **link = &owner->mm->fifo_pgn;
   while (*link != NULL && (*link)->pgn != pgn)
      link = &(*link)->pg_next;
   if (*link == NULL)
      return;
   struct pgn_t *node = *link;
   *link = node->pg_next;
   if (node->owner != NULL) {
      if (node->older != NULL) node->older->newer = node->newer;
      else owner->krnl->oldest_page = node->newer;
      if (node->newer != NULL) node->newer->older = node->older;
      else owner->krnl->newest_page = node->older;
   }
   free(node);
}

int oldest_evictable(struct krnl_t *krnl, struct pgn_t **victim)
{
   for (struct pgn_t *n = krnl->oldest_page; n != NULL; n = n->newer) {
      addr_t entry = pte_get_entry(n->owner->mm, n->pgn, n->owner);
      if (!dma_range_busy((uint64_t)PAGING_PTE_FPN(entry) * MM_PAGE_SIZE, MM_PAGE_SIZE)) {
         *victim = n;
         return 0;
      }
   }
   return krnl->oldest_page != NULL ? -EAGAIN : -1;
}

int free_swap_bank(struct krnl_t *krnl)
{
   for (int id = 0; id < PAGING_MAX_MMSWP; ++id) {
      struct memphy_struct *swap = swap_device(krnl, id);
      if (swap != NULL && swap->free_fp_list != NULL)
         return id;
   }
   return -1;
}

int swap_out_user_page(struct pcb_t *process, addr_t pgn)
{
   if (process == NULL || process->mm == NULL || process->krnl == NULL ||
       pgn >= MM_USER_LIMIT / MM_PAGE_SIZE)
      return -1;

   struct mm_struct *mm = process->mm;
   addr_t entry = pte_get_entry(mm, pgn, process);
   if (!PAGING_PAGE_PRESENT(entry) || (entry & PAGING_PTE_SWAPPED_MASK))
      return -1;

   struct krnl_t *krnl = process->krnl;
   struct memphy_struct *ram = krnl->mram;
   int bank = free_swap_bank(krnl);
   if (bank < 0 || ram == NULL)
      return -1;
   struct memphy_struct *swap = swap_device(krnl, bank);
   addr_t vicfpn = PAGING_PTE_FPN(entry);
   if (dma_range_busy((uint64_t)vicfpn * MM_PAGE_SIZE, MM_PAGE_SIZE))
      return -EAGAIN;
   for (struct framephy_struct *frame = ram->free_fp_list; frame != NULL;
        frame = frame->fp_next) {
      if (frame->fpn == vicfpn)
         return -1;
   }

   struct framephy_struct *slot = swap->free_fp_list;
   if (__swap_cp_page(ram, vicfpn, swap, slot->fpn) != 0 ||
       pte_set_swap(process, pgn, bank, slot->fpn) != 0)
      return -1;

   /* Reuse the swap slot's free-list node for the released RAM frame. */
   swap->free_fp_list = slot->fp_next;
   slot->fpn = vicfpn;
   slot->owner = NULL;
   slot->fp_next = ram->free_fp_list;
   ram->free_fp_list = slot;

   remove_resident(process, pgn);
   return 0;
}

static int physical_io(struct pcb_t *process, struct sc_regs *regs)
{
   struct krnl_t *krnl = process->krnl;
   BYTE value;
   if (regs->a1 != SYSMEM_IO_READ && regs->a1 != SYSMEM_IO_WRITE)
      return -1;
   if (krnl->mram == NULL || krnl->mram->storage == NULL ||
       krnl->mram->maxsz <= 0 || regs->a2 >= (addr_t)krnl->mram->maxsz)
      return -1;

   /* A physical address must correspond to a live user region of this PID. */
   addr_t physical = regs->a2;
   addr_t fpn = physical / MM_PAGE_SIZE;
   addr_t off = physical % MM_PAGE_SIZE;
   int permitted = 0;
   for (int r = 0; r < PAGING_MAX_SYMTBL_SZ && !permitted; r++) {
      struct vm_rg_struct *region = &process->mm->symrgtbl[r];
      if (region->rg_start >= region->rg_end || region->rg_end > MM_USER_LIMIT)
         continue;
      addr_t first = region->rg_start / MM_PAGE_SIZE;
      addr_t last = (region->rg_end - 1) / MM_PAGE_SIZE;
      for (addr_t page = first; page <= last; page++) {
         addr_t entry = pte_get_entry(process->mm, page, process);
         addr_t virtual_byte = page * MM_PAGE_SIZE + off;
         if (PAGING_PAGE_PRESENT(entry) && !(entry & PAGING_PTE_SWAPPED_MASK) &&
             PAGING_PTE_FPN(entry) == fpn && virtual_byte >= region->rg_start &&
             virtual_byte < region->rg_end) {
            permitted = 1;
            break;
         }
      }
   }
   if (!permitted)
      return -1;
   if (dma_range_busy(physical, 1))
      return -EAGAIN;
   if (regs->a1 == SYSMEM_IO_WRITE)
      return MEMPHY_write(krnl->mram, physical, (BYTE)(unsigned char)regs->a3);
   int status = MEMPHY_read(krnl->mram, physical, &value);
   if (status == 0)
      regs->a3 = (unsigned char)value;
   return status;
}

int __sys_memmap(struct krnl_t *krnl, uint32_t pid, struct sc_regs *regs)
{
   /* TODO: resolve and validate the process inside kernel space. */
   if (krnl == NULL || regs == NULL)
      return -1;
   struct pcb_t *process = find_running_proc(krnl, pid);
   if (process == NULL || process->mm == NULL)
      return -1;

   addr_t address;
   BYTE byte;
   int status;
   switch (regs->a1) {
   case SYSMEM_FREE_REGION:
      return __free(process, VM_AREA_AUTO, regs->a2);
   case SYSMEM_ALLOC_REGION:
   case SYSMEM_KMALLOC:
      if (regs->a3 >= sizeof(process->regs) / sizeof(process->regs[0]))
         return -1;
      if (regs->a1 == SYSMEM_KMALLOC)
         status = (int)__kmalloc(process, 0, regs->a3, regs->a2, &address);
      else
         status = __alloc(process, VM_AREA_AUTO, regs->a3, regs->a2, &address);
      if (status == 0)
         regs->a2 = address;
      return status;
   case SYSMEM_READ_REGION:
      status = __read(process, VM_AREA_AUTO, regs->a2, regs->a3, &byte);
      if (status == 0)
         regs->a3 = (unsigned char)byte;
      return status;
   case SYSMEM_WRITE_REGION:
      return __write(process, VM_AREA_AUTO, regs->a2, regs->a3, (BYTE)regs->a4);
   case SYSMEM_COPY_FROM_USER:
   case SYSMEM_COPY_TO_USER:
      return copy_between_spaces(process, regs->a2, regs->a3, regs->a4, regs->a5,
                                 regs->a1 == SYSMEM_COPY_FROM_USER ? FROM_USER : TO_USER);
   }

   /* Raw MAP/INC/SWP/IO and the region helpers use the same VM lock. */
   pthread_mutex_lock(&mmvm_lock);
   switch (regs->a1) {
   case SYSMEM_MAP_OP:
      status = regs->a3 <= INT32_MAX ? vmap_pgd_memset(process, regs->a2, regs->a3) : -1;
      break;
   case SYSMEM_INC_OP:
      status = inc_vma_limit(process, regs->a2, regs->a3);
      break;
   case SYSMEM_SWP_OP:
      status = swap_out_user_page(process, regs->a2);
      break;
   default:
      status = physical_io(process, regs);
   }
   pthread_mutex_unlock(&mmvm_lock);
   return status;
}
