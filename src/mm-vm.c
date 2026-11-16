/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

//#ifdef MM_PAGING
/*
 * PAGING based Memory Management
 * Virtual memory module mm/mm-vm.c
 */

#include "string.h"
#include "mm.h"
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>

/*get_vma_by_num - get vm area by numID
 *@mm: memory region
 *@vmaid: ID vm area to alloc memory region
 *
 */
struct vm_area_struct *get_vma_by_num(struct mm_struct *mm, int vmaid)
{
  if (mm == NULL || vmaid < 0)
    return NULL;
  for (struct vm_area_struct *it = mm->mmap; it != NULL; it = it->vm_next)
    if (it->vm_id == (unsigned long)vmaid)
      return it;
  return NULL;
}

int __mm_swap_page(struct pcb_t *caller, addr_t vicfpn , addr_t swpfpn)
{
    __swap_cp_page(caller->krnl->mram, vicfpn, caller->krnl->active_mswp, swpfpn);
    return 0;
}

/*get_vm_area_node - get vm area for a number of pages
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@incpgnum: number of page
 *@vmastart: vma end
 *@vmaend: vma end
 *
 */
struct vm_rg_struct *get_vm_area_node_at_brk(struct pcb_t *caller, int vmaid, addr_t alignedsz)
{
  struct vm_rg_struct * newrg;
  /* TODO retrive current vma to obtain newrg, current comment out due to compiler redundant warning*/
  //struct vm_area_struct *cur_vma = get_vma_by_num(caller->krnl->mm, vmaid);

  //newrg = malloc(sizeof(struct vm_rg_struct));

  /* TODO: update the newrg boundary
  // newrg->rg_start = ...
  // newrg->rg_end = ...
  */
  // struct vm_area_struct *cur_vma=....

  /* END TODO */

  /* Return a proposed interval; actual mapping is done by inc_vma_limit. */
  newrg = NULL;
  if (caller == NULL || caller->mm == NULL || vmaid != 0 || alignedsz == 0)
    return NULL;
  struct vm_area_struct *area = get_vma_by_num(caller->mm, vmaid);
  if (area == NULL || area->sbrk >= MM_USER_LIMIT ||
      alignedsz > MM_USER_LIMIT - area->sbrk)
    return NULL;
  newrg = calloc(1, sizeof(*newrg));
  if (newrg == NULL)
    return NULL;
  newrg->vmaid = vmaid;
  newrg->rg_start = area->sbrk;
  newrg->rg_end = area->sbrk + alignedsz;

  return newrg;
}

/*validate_overlap_vm_area
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@vmastart: vma end
 *@vmaend: vma end
 *
 */
int validate_overlap_vm_area(struct pcb_t *caller, int vmaid, addr_t vmastart, addr_t vmaend)
{
  struct vm_area_struct *vma = caller->mm->mmap;

  /* TODO validate the planned memory area is not overlapped */
  /* Validate the proposed interval, rather than the VMA's old interval. */
  if (vmaid != 0 || vmastart >= vmaend || vmaend > MM_USER_LIMIT)
    return -1;
  for (struct vm_area_struct *it = vma; it != NULL; it = it->vm_next) {
    if (it->vm_id != (unsigned long)vmaid &&
        vmastart < it->vm_end && it->vm_start < vmaend)
      return -1;
  }
  return 0;

  if (vmastart >= vmaend)
  {
    return -1;
  }

  if (vma == NULL)
  {
    return -1;
  }

  /* TODO validate the planned memory area is not overlapped */

  struct vm_area_struct *cur_area = get_vma_by_num(caller->mm, vmaid);
  if (cur_area == NULL)
  {
    return -1;
  }

  while (vma != NULL)
  {
    if (vma != cur_area && OVERLAP(cur_area->vm_start, cur_area->vm_end, vma->vm_start, vma->vm_end))
    {
      return -1;
    }
    vma = vma->vm_next;
  }
  /* End TODO*/

  return 0;
}

/*inc_vma_limit - increase vm area limits to reserve space for new variable
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@inc_sz: increment size
 *
 */
int inc_vma_limit(struct pcb_t *caller, int vmaid, addr_t inc_sz)
{
  /* TOTO with new address scheme, the size need tobe aligned 
   *      the raw inc_sz maybe not fit pagesize
   */ 

  /* 
   * TODO Validate overlap of obtained region 
   *if (validate_overlap_vm_area(caller, vmaid, area->rg_start, area->rg_end) < 0)
   *   return -1;  //Overlap and failed allocation 
   */

  /* TODO: Obtain the new vm area based on vmaid */
  if (caller == NULL || caller->mm == NULL || vmaid != 0 || inc_sz == 0)
    return -1;
  struct vm_area_struct *area = get_vma_by_num(caller->mm, vmaid);
  const addr_t user_limit = MM_USER_LIMIT;
  if (area == NULL || area->vm_end >= user_limit ||
      inc_sz > user_limit - area->vm_end)
    return -1;
  addr_t grow = ((inc_sz - 1) / MM_PAGE_SIZE + 1) * MM_PAGE_SIZE;
  if (grow > user_limit - area->vm_end || grow / MM_PAGE_SIZE > INT32_MAX)
    return -1;
  addr_t new_end = area->vm_end + grow;
  if (validate_overlap_vm_area(caller, vmaid, area->vm_start, new_end) != 0)
    return -1;
  struct framephy_struct *frames = NULL;
  struct vm_rg_struct mapped = {0};
  if (alloc_pages_range(caller, (int)(grow / MM_PAGE_SIZE), &frames) != 0)
    return -1;
  addr_t status = vmap_page_range(caller, area->vm_end,
                                (int)(grow / MM_PAGE_SIZE), frames, &mapped);
  while (frames != NULL) {
    struct framephy_struct *old = frames;
    frames = old->fp_next;
    if (status != 0)
      MEMPHY_put_freefp(caller->krnl->mram, old->fpn);
    free(old);
  }
  if (status != 0)
    return -1;
  area->vm_end = new_end;
  return 0;



  return 0;
}

// #endif
