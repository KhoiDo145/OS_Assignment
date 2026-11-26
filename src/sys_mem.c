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

/* Also held by allocation and the paged read/write paths in libmem.c. */
extern pthread_mutex_t mmvm_lock;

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
   struct memphy_struct *swap = krnl->active_mswp;
   if (ram == NULL || swap == NULL || ram == swap ||
       krnl->active_mswp_id >= PAGING_MAX_MMSWP || swap->free_fp_list == NULL)
      return -1;

   addr_t vicfpn = PAGING_PTE_FPN(entry);
   if (dma_range_busy((uint64_t)vicfpn * MM_PAGE_SIZE, MM_PAGE_SIZE))
      return -1;
   for (struct framephy_struct *frame = ram->free_fp_list; frame != NULL;
        frame = frame->fp_next) {
      if (frame->fpn == vicfpn)
         return -1;
   }

   struct framephy_struct *slot = swap->free_fp_list;
   if (__mm_swap_page(process, vicfpn, slot->fpn) != 0 ||
       pte_set_swap(process, pgn, krnl->active_mswp_id, slot->fpn) != 0)
      return -1;

   /* Reuse the swap slot's free-list node for the released RAM frame. */
   swap->free_fp_list = slot->fp_next;
   slot->fpn = vicfpn;
   slot->owner = NULL;
   slot->fp_next = ram->free_fp_list;
   ram->free_fp_list = slot;

   struct pgn_t **link = &mm->fifo_pgn;
   while (*link != NULL && (*link)->pgn != pgn)
      link = &(*link)->pg_next;
   if (*link != NULL) {
      struct pgn_t *page = *link;
      *link = page->pg_next;
      free(page);
   }
   return 0;
}

int __sys_memmap(struct krnl_t *krnl, uint32_t pid, struct sc_regs* regs)
{
   /* 
    * TODO THIS DUMMY CREATE EMPTY PROC TO AVOID COMPILER NOTIFY 
    *      need to be eliminated
	*/
   /* Resolve PID inside the kernel. The scheduler owns this running list. */
   if (krnl == NULL || regs == NULL)
      return -1;

   int memop = regs->a1;
   BYTE value;

   struct pcb_t *process = find_running_proc(krnl, pid);
   if (process == NULL || process->mm == NULL)
      return -1;
   if (regs->a1 == SYSMEM_INC_OP) {
      if (regs->a2 != 0)
         return -1;
      return inc_vma_limit(process, 0, regs->a3);
   }

   if (memop == SYSMEM_SWP_OP) {
      pthread_mutex_lock(&mmvm_lock);
      int status = swap_out_user_page(process, regs->a2);
      pthread_mutex_unlock(&mmvm_lock);
      return status;
   }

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
      if (region->rg_start >= region->rg_end || region->vmaid != 0 ||
          region->rg_end > MM_USER_LIMIT)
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
   if (!permitted || dma_range_busy(physical, 1))
      return -1;
   if (regs->a1 == SYSMEM_IO_WRITE)
      return MEMPHY_write(krnl->mram, physical, (BYTE)(unsigned char)regs->a3);
   int status = MEMPHY_read(krnl->mram, physical, &value);
   if (status == 0)
      regs->a3 = (unsigned char)value;
   return status;

   struct pcb_t *caller = malloc(sizeof(struct pcb_t));
   caller->krnl = malloc(sizeof(struct krnl_t));

   /*
    * @bksysnet: Please note in the dual spacing design
    *            syscall implementations are in kernel space.
    */

   /* TODO: Traverse proclist to terminate the proc
    *       stcmp to check the process match proc_name
    */

    /* TODO Maching and marking the process */
    /* user process are not allowed to access directly pcb in kernel space of syscall */
    //....

   switch (memop) {
   case SYSMEM_MAP_OP:
            /* Reserved process case*/
			vmap_pgd_memset(caller, regs->a2, regs->a3);
            break;
   case SYSMEM_INC_OP:
            inc_vma_limit(caller, regs->a2, regs->a3);
            break;
   case SYSMEM_SWP_OP:
            __mm_swap_page(caller, regs->a2, regs->a3);
            break;
   case SYSMEM_IO_READ:
            MEMPHY_read(krnl->mram, regs->a2, &value);
            regs->a3 = value;
            break;
   case SYSMEM_IO_WRITE:
            MEMPHY_write(krnl->mram, regs->a2, regs->a3);
            break;
   default:
            printf("Memop code: %d\n", memop);
            break;
   }
   
   return 0;
}
