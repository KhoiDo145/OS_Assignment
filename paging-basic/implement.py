"""Fill existing TODOs only; keep other fixes in a separate, unapplied diff."""
from pathlib import Path
import difflib
import hashlib
import json

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / 'paging-basic'
FILES = ['mm64.c', 'mm-vm.c', 'mm-memphy.c', 'libmem.c', 'sys_mem.c']
original = {}
source = {}
for name in FILES:
    data = (ROOT / 'src' / name).read_bytes()
    original[name] = data
    source[name] = data.decode('utf-8').replace('\r\n', '\n')
    backup = HERE / 'original' / name
    backup.parent.mkdir(parents=True, exist_ok=True)
    if backup.exists():
        raise SystemExit('Original snapshots already exist; do not replay over edited code.')
    backup.write_bytes(data)

tracked = [p for folder in ('src', 'include', 'input', 'output')
           for p in (ROOT / folder).rglob('*') if p.is_file()]
tracked += [ROOT / 'Makefile', ROOT / 'README.md']
before = {str(p.relative_to(ROOT)).replace('\\', '/'): hashlib.sha256(p.read_bytes()).hexdigest()
          for p in tracked}
(HERE / 'before-sha256.json').write_text(json.dumps(before, indent=2), encoding='utf-8')

def add(name, function, marker, text):
    start = source[name].index(function)
    pos = source[name].index(marker, start) + len(marker)
    source[name] = source[name][:pos] + '\n' + text.strip('\n') + '\n' + source[name][pos:]

add('mm64.c', 'int init_mm(', '/* TODO init page table directory */', r'''
  /* Basic paging: an empty five-level tree, with only its root allocated. */
  if (mm == NULL || vma0 == NULL) {
    free(vma0);
    return -1;
  }
  struct mm_struct initial = {0};
  initial.pgd = calloc(512, sizeof(*initial.pgd));
  if (initial.pgd == NULL) {
    free(vma0);
    return -1;
  }
  *vma0 = (struct vm_area_struct){0};
  vma0->vm_mm = mm;
  initial.mmap = vma0;
  *mm = initial;
  (void)caller; /* os.c also calls init_mm(os.mm, NULL). */
  return 0;
''')

add('mm64.c', 'int get_pd_from_address(', '/* TODO: implement the page direactories mapping */', r'''
  /* Bits 63..57 must repeat bit 56 in this 57-bit address scheme. */
  if ((addr >> 56) != 0 && (addr >> 56) != 0xff)
    return -1;
''')

add('mm64.c', 'addr_t pte_get_entry(', '/* TODO Perform multi-level page mapping */', r'''
  /* Intermediate entries hold simulator-host pointers; leaves hold PTEs. */
  free(pte); /* Discard the supplied dummy allocation. */
  if (mm == NULL || mm->pgd == NULL ||
      pgn > (UINT64_MAX >> 12) ||
      get_pd_from_pagenum(pgn, &pgd, &p4d, &pud, &pmd, &pt) != 0)
    return 0;
  addr_t indices[5] = {pgd, p4d, pud, pmd, pt};
  addr_t *table = mm->pgd;
  for (int level = 0; level < 4; level++) {
    if (table[indices[level]] == 0)
      return 0;
    table = (addr_t *)(uintptr_t)table[indices[level]];
  }
  return table[indices[4]];
''')

add('mm64.c', 'int pte_set_entry(', '/* TODO Perform multi-level page mapping */', r'''
  free(pte);
  if (mm == NULL || mm->pgd == NULL ||
      pgn > (UINT64_MAX >> 12) ||
      get_pd_from_pagenum(pgn, &pgd, &p4d, &pud, &pmd, &pt) != 0)
    return -1;
  addr_t indices[5] = {pgd, p4d, pud, pmd, pt};
  addr_t *table = mm->pgd;
  for (int level = 0; level < 4; level++) {
    if (table[indices[level]] == 0) {
      if (pte_val == 0)
        return 0; /* Clearing an absent page creates no new tables. */
      addr_t *child = calloc(512, sizeof(*child));
      if (child == NULL)
        return -1;
      table[indices[level]] = (addr_t)(uintptr_t)child;
    }
    table = (addr_t *)(uintptr_t)table[indices[level]];
  }
  table[indices[4]] = (addr_t)pte_val;
  return 0;
''')

add('mm64.c', 'int pte_set_fpn(', '/* TODO Perform multi-level page mapping */', r'''
  free(pte);
  if (fpn > (addr_t)PAGING_PTE_FPN_MASK)
    return -1;
  return pte_set_entry(mm, pgn,
                      (addr_t)PAGING_PTE_PRESENT_MASK | fpn, caller);
''')

add('mm64.c', 'int pte_set_swap(', '/* TODO Perform multi-level page mapping */', r'''
  free(pte);
  if (swptyp < 0 || swptyp >= PAGING_MAX_MMSWP ||
      swpoff > ((addr_t)PAGING_PTE_SWPOFF_MASK >> PAGING_PTE_SWPOFF_LOBIT))
    return -1;
  addr_t swapped_entry = (addr_t)PAGING_PTE_SWAPPED_MASK |
      (addr_t)swptyp | (swpoff << PAGING_PTE_SWPOFF_LOBIT);
  return pte_set_entry(caller->mm, pgn, swapped_entry, caller);
''')

add('mm64.c', 'addr_t vmap_page_range(', '''/* TODO map range of frame to address space
   *      [addr to addr + pgnum*PAGING_PAGESZ
   *      in page table caller->krnl->mm->pgd,
   *                    caller->krnl->mm->pud...
   *                    ...
   */''', r'''
  if (caller == NULL || caller->mm == NULL || ret_rg == NULL ||
      pgnum <= 0 || addr % PAGING64_PAGESZ != 0 ||
      (addr_t)pgnum > (UINT64_MAX - addr) / PAGING64_PAGESZ)
    return (addr_t)-1;
  addr_t first = addr / PAGING64_PAGESZ;
  struct framephy_struct *frame = frames;
  for (int i = 0; i < pgnum; i++) {
    if (frame == NULL || frame->fpn > (addr_t)PAGING_PTE_FPN_MASK ||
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
  *ret_rg = (struct vm_rg_struct){
    .vmaid = 0, .rg_start = addr,
    .rg_end = addr + (addr_t)pgnum * PAGING64_PAGESZ
  };
  return 0;
''')

add('mm64.c', 'addr_t alloc_pages_range(', '/* End TODO */', r'''
  /* Keep the existing unsigned prototype: compare this sentinel by equality. */
  if (caller == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL || frm_lst == NULL || req_pgnum <= 0)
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
''')

add('mm-memphy.c', 'int MEMPHY_get_freefp(', '''/* 
    * TODO manage free frame list
    */''', r'''
   if (retfpn == NULL)
      return -1;
   *retfpn = fp->fpn;
   mp->free_fp_list = fp->fp_next;
''')

add('mm-vm.c', 'int validate_overlap_vm_area(', '/* TODO validate the planned memory area is not overlapped */', r'''
  /* Validate the proposed interval, rather than the VMA's old interval. */
  if (vmaid != 0 || vmastart >= vmaend || vmaend > (UINT64_C(1) << 56))
    return -1;
  for (struct vm_area_struct *it = vma; it != NULL; it = it->vm_next) {
    if (it->vm_id != (unsigned long)vmaid &&
        vmastart < it->vm_end && it->vm_start < vmaend)
      return -1;
  }
  return 0;
''')

add('mm-vm.c', 'int inc_vma_limit(', '/* TODO: Obtain the new vm area based on vmaid */', r'''
  if (caller == NULL || caller->mm == NULL || vmaid != 0 || inc_sz == 0)
    return -1;
  struct vm_area_struct *area = get_vma_by_num(caller->mm, vmaid);
  const addr_t user_limit = UINT64_C(1) << 56;
  if (area == NULL || area->vm_end >= user_limit ||
      inc_sz > user_limit - area->vm_end)
    return -1;
  addr_t grow = ((inc_sz - 1) / PAGING64_PAGESZ + 1) * PAGING64_PAGESZ;
  if (grow > user_limit - area->vm_end || grow / PAGING64_PAGESZ > INT32_MAX)
    return -1;
  addr_t new_end = area->vm_end + grow;
  if (validate_overlap_vm_area(caller, vmaid, area->vm_start, new_end) != 0)
    return -1;
  struct framephy_struct *frames = NULL;
  struct vm_rg_struct mapped = {0};
  if (alloc_pages_range(caller, (int)(grow / PAGING64_PAGESZ), &frames) != 0)
    return -1;
  addr_t status = vmap_page_range(caller, area->vm_end,
                                (int)(grow / PAGING64_PAGESZ), frames, &mapped);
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
''')

add('libmem.c', 'int __alloc(', '/* TODO get_free_vmrg_area FAILED handle the region management (Fig.6)*/', r'''
  /* Advance sbrk by bytes; extend mappings only when the current pages end. */
  addr_t start = cur_vma->sbrk;
  const addr_t user_limit = UINT64_C(1) << 56;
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
''')

add('libmem.c', 'int pg_getpage(', '/* TODO Initialize the target frame storing our variable */', r'''
    /* Basic milestone: allocation is eager, so a nonresident page is an error. */
    return -1;
''')

add('libmem.c', 'int pg_getval(', '''/* TODO 
   *  MEMPHY_read(caller->krnl->mram, phyaddr, data);
   *  MEMPHY READ 
   *  SYSCALL 17 sys_memmap with SYSMEM_IO_READ
   */''', r'''
  /* Use 4 KiB page indices in MM64, independent of the legacy code above. */
  addr_t virtual_addr = (addr_t)addr;
  addr_t entry = pte_get_entry(mm, virtual_addr / PAGING64_PAGESZ, caller);
  if (data == NULL || !PAGING_PAGE_PRESENT(entry) ||
      (entry & PAGING_PTE_SWAPPED_MASK) != 0)
    return -1;
  struct sc_regs request = {0};
  request.a1 = SYSMEM_IO_READ;
  request.a2 = PAGING_PTE_FPN(entry) * PAGING64_PAGESZ +
               virtual_addr % PAGING64_PAGESZ;
  int status = _syscall(caller->krnl, caller->pid, 17, &request);
  if (status == 0)
    *data = (BYTE)(unsigned char)request.a3;
  return status;
''')

add('libmem.c', 'int pg_setval(', '''/* TODO 
   *  MEMPHY_write(caller->krnl->mram, phyaddr, value);
   *  MEMPHY WRITE with SYSMEM_IO_WRITE 
   * SYSCALL 17 sys_memmap
   */''', r'''
  addr_t virtual_addr = (addr_t)addr;
  addr_t entry = pte_get_entry(mm, virtual_addr / PAGING64_PAGESZ, caller);
  if (!PAGING_PAGE_PRESENT(entry) || (entry & PAGING_PTE_SWAPPED_MASK) != 0)
    return -1;
  struct sc_regs request = {0};
  request.a1 = SYSMEM_IO_WRITE;
  request.a2 = PAGING_PTE_FPN(entry) * PAGING64_PAGESZ +
               virtual_addr % PAGING64_PAGESZ;
  request.a3 = (unsigned char)value;
  int status = _syscall(caller->krnl, caller->pid, 17, &request);
  if (status == 0)
    status = pte_set_entry(mm, virtual_addr / PAGING64_PAGESZ,
                          entry | PAGING_PTE_DIRTY_MASK, caller);
  return status;
''')

add('libmem.c', 'int __read(', '/* TODO Invalid memory identify */', r'''
  if (data == NULL || vmaid != 0 || rgid < 0 ||
      rgid >= PAGING_MAX_SYMTBL_SZ || currg == NULL ||
      currg->rg_start >= currg->rg_end ||
      offset >= currg->rg_end - currg->rg_start)
    return -1;
  pthread_mutex_lock(&mmvm_lock);
  int status = pg_getval(caller->mm, currg->rg_start + offset, data, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return status;
''')

add('sys_mem.c', 'int __sys_memmap(', '''/* 
    * TODO THIS DUMMY CREATE EMPTY PROC TO AVOID COMPILER NOTIFY 
    *      need to be eliminated
\t*/''', r'''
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
''')

# Publish only insertions into the original sources.
for name in FILES:
    old_lines = original[name].decode('utf-8').replace('\r\n', '\n').splitlines(True)
    new_lines = source[name].splitlines(True)
    changes = difflib.SequenceMatcher(a=old_lines, b=new_lines, autojunk=False).get_opcodes()
    assert all(tag in ('equal', 'insert') for tag, *_ in changes), name
    newline = '\r\n' if b'\r\n' in original[name] else '\n'
    (ROOT / 'src' / name).write_bytes(source[name].replace('\n', newline).encode('utf-8'))

# Prepare fixes outside TODOs on a separate copy, never applying them to src/.
candidate = dict(source)
candidate['cpu.c'] = (ROOT / 'src' / 'cpu.c').read_text(encoding='utf-8')

def fix(name, old, new):
    if old not in candidate[name]:
        raise SystemExit('Missing fix anchor: ' + name + ': ' + old[:70])
    candidate[name] = candidate[name].replace(old, new, 1)

fix('sys_mem.c', '#include "os-mm.h"', '#include "common.h"\n#include "os-mm.h"')
fix('libmem.c', 'if (rgid < 0 || rgid > PAGING_MAX_SYMTBL_SZ)',
    'if (mm == NULL || rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)')
fix('libmem.c', '  /*Allocate at the toproof */', '''  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      alloc_addr == NULL || vmaid != 0 || size == 0 || size > INT32_MAX ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ ||
      caller->mm->symrgtbl[rgid].rg_start != caller->mm->symrgtbl[rgid].rg_end ||
      get_vma_by_num(caller->mm, vmaid) == NULL)
    return -1;
  /*Allocate at the toproof */''')
fix('libmem.c', 'int pg_getpage(struct mm_struct *mm, int pgn, int *fpn, struct pcb_t *caller)',
    'int pg_getpage(struct mm_struct *mm, addr_t pgn, addr_t *fpn, struct pcb_t *caller)')
fix('libmem.c', 'uint64_t pte = pte_get_entry(caller->mm, pgn, caller);',
    'uint64_t pte = pte_get_entry(mm, pgn, caller);')
fix('libmem.c', 'if (!PAGING_PAGE_PRESENT(pte))',
    'if (!PAGING_PAGE_PRESENT(pte) || (pte & PAGING_PTE_SWAPPED_MASK))')
fix('libmem.c', '*fpn = PAGING_FPN(pte_get_entry(caller->mm,pgn, caller));',
    '*fpn = PAGING_PTE_FPN(pte);')
for fn, valdecl in [('pg_getval', 'BYTE *data'), ('pg_setval', 'BYTE value')]:
    fix('libmem.c', f'int {fn}(struct mm_struct *mm, int addr, {valdecl}, struct pcb_t *caller)',
        f'int {fn}(struct mm_struct *mm, addr_t addr, {valdecl}, struct pcb_t *caller)')
    # Both identical fragments must be fixed, once per function.
    fix('libmem.c', '  int pgn = PAGING_PGN(addr);\n//int off = ...\n  int fpn;',
        '  addr_t pgn = addr / PAGING64_PAGESZ;\n//int off = ...\n  addr_t fpn;')
fix('libmem.c', '  *destination = data;',
    '  if (val == 0 && destination != NULL)\n    *destination = (unsigned char)data;')
fix('libmem.c', '  struct vm_rg_struct *currg = get_symrg_byid(caller->krnl->mm, rgid);',
    '  struct vm_rg_struct *currg = get_symrg_byid(caller->mm, rgid);')
fix('libmem.c', '  struct vm_area_struct *cur_vma = get_vma_by_num(caller->krnl->mm, vmaid);',
    '  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);')
fix('libmem.c', '  if (currg == NULL || cur_vma == NULL) /* Invalid memory identify */',
    '''  if (currg == NULL || cur_vma == NULL || vmaid != 0 ||
      currg->rg_start >= currg->rg_end ||
      offset >= currg->rg_end - currg->rg_start) /* Invalid memory identify */''')
fix('libmem.c', '''  pg_setval(caller->krnl->mm, currg->rg_start + offset, value, caller);

  pthread_mutex_unlock(&mmvm_lock);
  return 0;''', '''  int status = pg_setval(caller->mm, currg->rg_start + offset, value, caller);

  pthread_mutex_unlock(&mmvm_lock);
  return status;''')
old_start = candidate['mm-vm.c'].index('struct vm_area_struct *get_vma_by_num(')
old_end = candidate['mm-vm.c'].index('\nint __mm_swap_page(', old_start)
old = candidate['mm-vm.c'][old_start:old_end]
fix('mm-vm.c', old, '''struct vm_area_struct *get_vma_by_num(struct mm_struct *mm, int vmaid)
{
  if (mm == NULL || vmaid < 0)
    return NULL;
  for (struct vm_area_struct *it = mm->mmap; it != NULL; it = it->vm_next)
    if (it->vm_id == (unsigned long)vmaid)
      return it;
  return NULL;
}
''')
fix('cpu.c', '\t\tstat = libread(proc, ins.arg_0, ins.arg_1, (uint32_t*) &ins.arg_2);', '''        {
            uint32_t value = 0;
            if (ins.arg_2 >= sizeof(proc->regs) / sizeof(proc->regs[0])) {
                stat = -1;
                break;
            }
            stat = libread(proc, ins.arg_0, ins.arg_1, &value);
            if (stat == 0)
                proc->regs[ins.arg_2] = value;
        }''')

patch = []
for name, text in candidate.items():
    base = source.get(name, (ROOT / 'src' / name).read_text(encoding='utf-8'))
    patch.extend(difflib.unified_diff(base.splitlines(True), text.splitlines(True),
                                    fromfile='a/src/' + name, tofile='b/src/' + name))
    target = HERE / 'review-src' / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding='utf-8')
(HERE / 'required-fixes.patch').write_text(''.join(patch), encoding='utf-8')
after = {str(p.relative_to(ROOT)).replace('\\', '/'): hashlib.sha256(p.read_bytes()).hexdigest()
         for p in tracked}
changed = [p for p in before if before[p] != after[p]]
assert set(changed) <= {'src/' + f for f in FILES}, changed
(HERE / 'change-audit.json').write_text(json.dumps({
    'changed_source_files': changed,
    'existing_lines_deleted_or_replaced': 0,
    'outside_todo_fixes_applied': False,
    'unchanged_files_verified': len(before) - len(changed)
}, indent=2), encoding='utf-8')
print('Filled TODOs in:', ', '.join(changed))
print('Outside-TODO fixes are review-only:', HERE / 'required-fixes.patch')
