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
#include "queue.h"
#include <stdlib.h>

#ifdef MM64
#include "mm64.h"
#else
#include "mm.h"
#endif

//typedef char BYTE;

int __sys_memmap(struct krnl_t *krnl, uint32_t pid, struct sc_regs* regs)
{
   int memop = regs->a1;
   BYTE value;
   /* 
    * TODO THIS DUMMY CREATE EMPTY PROC TO AVOID COMPILER NOTIFY 
    *      need to be eliminated
	*/
   /* Resolve PID inside the kernel. The scheduler owns this running list. */
   if (krnl == NULL || regs == NULL || krnl->running_list == NULL ||
       krnl->running_list->size < 0 || krnl->running_list->size > MAX_QUEUE_SIZE)
      return -1;
   struct pcb_t *process = NULL;
   for (int i = 0; i < krnl->running_list->size; i++) {
      struct pcb_t *it = krnl->running_list->proc[i];
      if (it != NULL && it->pid == pid && it->krnl == krnl) {
         process = it;
         break;
      }
   }
   if (process == NULL || process->mm == NULL)
      return -1;
   if (regs->a1 == SYSMEM_INC_OP) {
      if (regs->a2 != 0)
         return -1;
      return inc_vma_limit(process, 0, regs->a3);
   }
   if (regs->a1 != SYSMEM_IO_READ && regs->a1 != SYSMEM_IO_WRITE)
      return -1; /* Swap and raw mapping are outside this basic milestone. */
   if (krnl->mram == NULL || krnl->mram->storage == NULL ||
       krnl->mram->maxsz <= 0 || regs->a2 >= (addr_t)krnl->mram->maxsz)
      return -1;

   /* A physical address must correspond to a live user region of this PID. */
   addr_t physical = regs->a2;
   addr_t fpn = physical / PAGING64_PAGESZ;
   addr_t off = physical % PAGING64_PAGESZ;
   int permitted = 0;
   for (int r = 0; r < PAGING_MAX_SYMTBL_SZ && !permitted; r++) {
      struct vm_rg_struct *region = &process->mm->symrgtbl[r];
      if (region->rg_start >= region->rg_end || region->vmaid != 0 ||
          region->rg_end > (UINT64_C(1) << 56))
         continue;
      addr_t first = region->rg_start / PAGING64_PAGESZ;
      addr_t last = (region->rg_end - 1) / PAGING64_PAGESZ;
      for (addr_t page = first; page <= last; page++) {
         addr_t entry = pte_get_entry(process->mm, page, process);
         addr_t virtual_byte = page * PAGING64_PAGESZ + off;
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
