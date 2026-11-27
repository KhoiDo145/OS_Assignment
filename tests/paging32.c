/* Regression tests for the 32-bit VM. Only the asynchronous DMA interface
 * is simulated here so a test can choose exactly when a frame is busy. */
#include "mm.h"
#include "libmem.h"
#include "syscall.h"
#include "queue.h"
#include "dma.h"
#include <assert.h>
#include <stdlib.h>

static uint64_t busy_byte = UINT64_MAX;

int dma_range_busy(uint64_t address, uint64_t size)
{
    return busy_byte >= address && busy_byte - address < size;
}

int dma_enqueue_request(uint64_t source, uint64_t destination, uint64_t size)
{
    (void)source; (void)destination; (void)size;
    return -1;
}

struct machine {
    struct krnl_t kernel;
    struct mm_struct kernel_mm, mm[2];
    struct pcb_t proc[2];
    struct queue_t running;
    struct memphy_struct ram, swap[2], *banks[PAGING_MAX_MMSWP];
};

static void boot(struct machine *m, unsigned frames, unsigned swap_pages)
{
    *m = (struct machine){0};
    busy_byte = UINT64_MAX;
    assert(init_memphy(&m->ram, frames * MM_PAGE_SIZE, 1) == 0);
    assert(init_mm(&m->kernel_mm, NULL) == 0);
    m->kernel = (struct krnl_t){.mm = &m->kernel_mm, .krnl_pgd = m->kernel_mm.pgd,
        .mram = &m->ram, .mswp = m->banks, .running_list = &m->running};
    for (int i = 0; i < 2; ++i) {
        assert(init_memphy(&m->swap[i], swap_pages * MM_PAGE_SIZE, 1) == 0);
        m->banks[1 + 2 * i] = &m->swap[i];
        m->proc[i] = (struct pcb_t){.pid = i + 1, .krnl = &m->kernel, .mm = &m->mm[i]};
        assert(init_mm(&m->mm[i], &m->proc[i]) == 0);
        m->running.proc[m->running.size++] = &m->proc[i];
    }
    m->kernel.active_mswp_id = 1;
    m->kernel.active_mswp = m->banks[1];
}

static void shutdown_machine(struct machine *m)
{
    for (int i = 0; i < 2; ++i) {
        assert(free_pcb_memph(&m->proc[i]) == 0);
        struct vm_area_struct *area = m->mm[i].mmap;
        while (area != NULL) {
            struct vm_area_struct *next = area->vm_next;
            while (area->vm_freerg_list != NULL) {
                struct vm_rg_struct *rg = area->vm_freerg_list;
                area->vm_freerg_list = rg->rg_next;
                free(rg);
            }
            free(area);
            area = next;
        }
        free(m->mm[i].pgd);
    }
    assert(m->kernel.oldest_page == NULL && m->kernel.newest_page == NULL);
    free(m->kernel_mm.mmap);
    free(m->kernel_mm.pgd);
    destroy_memphy(&m->ram);
    for (int i = 0; i < 2; ++i)
        destroy_memphy(&m->swap[i]);
}

static void full_swap(void)
{
    struct machine m;
    boot(&m, 1, 1); /* Three pages in total, one RAM frame. */
    struct pcb_t *p = &m.proc[0];
    assert(liballoc(p, 4 * MM_PAGE_SIZE, 0) != 0);
    struct vm_area_struct *medium = get_vma_by_num(p->mm, VM_AREA_MEDIUM);
    assert(medium->sbrk == MM_MEDIUM_BASE && m.kernel.oldest_page == NULL);
    assert(liballoc(p, 3 * MM_PAGE_SIZE, 0) == 0);
    for (int page = 0; page < 3; ++page)
        assert(libwrite(p, 81 + page, 0, page * MM_PAGE_SIZE) == 0);
    for (int page = 0; page < 3; ++page) {
        uint32_t value;
        assert(libread(p, 0, page * MM_PAGE_SIZE, &value) == 0 && value == 81u + page);
    }
    assert(liballoc(p, 1, 1) != 0);
    shutdown_machine(&m);
}

static void map_and_registers(void)
{
    struct machine m;
    boot(&m, 4, 1);
    struct pcb_t *p = &m.proc[0];
    struct sc_regs request = {.a1 = SYSMEM_MAP_OP, .a2 = 0, .a3 = 1};
    assert(_syscall(&m.kernel, p->pid, 17, &request) == 0);
    assert(liballoc(p, 100, 0) == 0 && liballoc(p, 100, 2) == 0 && p->regs[2] == 100);
    assert(libwrite(p, (BYTE)0xaa, 2, 0) == 0);
    assert(_syscall(&m.kernel, p->pid, 17, &request) == 0);
    uint32_t value;
    assert(libread(p, 2, 0, &value) == 0 && value == 0xaa);
    request.a2 = MM_USER_LIMIT;
    assert(_syscall(&m.kernel, p->pid, 17, &request) != 0);
    assert(libkmem_malloc(p, 300, 1) == 0);
    assert(libkmem_copy_from_user(p, 2, 1, 0, 100) == 0);
    assert(libkmem_copy_to_user(p, 1, 0, 4, 96) == 0);
    assert(libread(p, 0, 4, &value) == 0 && value == 0xaa);
    assert(libread(p, 1, 0, &value) != 0 && libread(&m.proc[1], 2, 0, &value) != 0);
    shutdown_machine(&m);
}

static void fifo_and_dma(void)
{
    struct machine m;
    boot(&m, 2, 2);
    struct pcb_t *a = &m.proc[0], *b = &m.proc[1];
    assert(liballoc(a, 2 * MM_PAGE_SIZE, 0) == 0);
    assert(libwrite(a, 55, 0, MM_PAGE_SIZE) == 0);
    addr_t first = a->regs[0] / MM_PAGE_SIZE;
    busy_byte = PAGING_PTE_FPN(a->mm->pgd[first]) * MM_PAGE_SIZE;
    assert(liballoc(b, MM_PAGE_SIZE, 0) == 0);
    assert(PAGING_PAGE_PRESENT(a->mm->pgd[first]));
    assert(a->mm->pgd[first + 1] & PAGING_PTE_SWAPPED_MASK);
    uint32_t value;
    assert(libread(a, 0, 0, &value) == -EAGAIN);
    assert(libread(a, 0, MM_PAGE_SIZE, &value) == 0 && value == 55);
    assert(free_pcb_memph(a) == -EAGAIN);
    busy_byte = UINT64_MAX;
    assert(free_pcb_memph(a) == 0 && free_pcb_memph(b) == 0);
    assert(libkmem_malloc(b, 2 * MM_PAGE_SIZE, 1) == 0);
    busy_byte = b->regs[1] - MM_USER_LIMIT;
    assert(free_pcb_memph(b) == -EAGAIN);
    busy_byte = UINT64_MAX;
    assert(free_pcb_memph(b) == 0);
    assert(libkmem_malloc(a, 2 * MM_PAGE_SIZE, 1) == 0);
    shutdown_machine(&m);
}

static void *grow_and_access(void *arg)
{
    struct pcb_t *p = arg;
    struct sc_regs grow = {.a1 = SYSMEM_INC_OP, .a2 = VM_AREA_MEDIUM, .a3 = MM_PAGE_SIZE};
    assert(_syscall(p->krnl, p->pid, 17, &grow) == 0);
    assert(liballoc(p, 2 * MM_PAGE_SIZE, 0) == 0);
    for (unsigned i = 0; i < 32; ++i) {
        addr_t offset = (i % 2) * MM_PAGE_SIZE + i;
        BYTE byte = (BYTE)(p->pid * 64 + i);
        uint32_t value;
        assert(__write_user_mem(p, VM_AREA_MEDIUM, 0, offset, byte) == 0);
        assert(libread(p, 0, offset, &value) == 0 && value == (unsigned char)byte);
    }
    return NULL;
}

static void concurrent_syscalls(void)
{
    struct machine m;
    boot(&m, 1, 3);
    pthread_t threads[2];
    for (int i = 0; i < 2; ++i)
        assert(pthread_create(&threads[i], NULL, grow_and_access, &m.proc[i]) == 0);
    for (int i = 0; i < 2; ++i)
        assert(pthread_join(threads[i], NULL) == 0);
    shutdown_machine(&m);
}

static void size_classes(void)
{
    struct machine m;
    boot(&m, 48, 4);
    struct pcb_t *p = &m.proc[0];
    struct vm_area_struct *small = get_vma_by_num(p->mm, VM_AREA_SMALL);
    struct vm_area_struct *medium = get_vma_by_num(p->mm, VM_AREA_MEDIUM);
    struct vm_area_struct *large = get_vma_by_num(p->mm, VM_AREA_LARGE);
    assert(small != NULL && medium != NULL && large != NULL);
    assert(small->vm_max_end == medium->vm_start && medium->vm_max_end == large->vm_start);
    assert(large->vm_max_end == MM_USER_LIMIT && large->vm_next == NULL);
    assert(m.kernel_mm.mmap->vm_start == MM_USER_LIMIT && m.kernel_mm.mmap->vm_next == NULL);

    assert(liballoc(p, MM_SMALL_MAX_SIZE, 0) == 0 && p->regs[0] == 0);
    assert(liballoc(p, MM_SMALL_MAX_SIZE + 1, 1) == 0 && p->regs[1] == MM_MEDIUM_BASE);
    assert(liballoc(p, MM_MEDIUM_MAX_SIZE, 2) == 0);
    assert(p->regs[2] == MM_MEDIUM_BASE + MM_SMALL_MAX_SIZE + 1);
    assert(liballoc(p, MM_MEDIUM_MAX_SIZE + 1, 3) == 0 && p->regs[3] == MM_LARGE_BASE);
    assert(p->mm->symrgtbl[0].vmaid == VM_AREA_SMALL);
    assert(p->mm->symrgtbl[1].vmaid == VM_AREA_MEDIUM);
    assert(p->mm->symrgtbl[2].vmaid == VM_AREA_MEDIUM);
    assert(p->mm->symrgtbl[3].vmaid == VM_AREA_LARGE);

    assert(libwrite(p, 91, 3, MM_MEDIUM_MAX_SIZE) == 0);
    assert(libwrite(p, 91, 3, MM_MEDIUM_MAX_SIZE + 1) != 0);
    assert(__write_user_mem(p, VM_AREA_SMALL, 3, 0, 91) != 0);
    assert(libwrite(p, 92, 3, 0) == 0);
    addr_t large_frame = PAGING_PTE_FPN(p->mm->pgd[MM_LARGE_BASE / MM_PAGE_SIZE]);
    struct sc_regs io = {.a1 = SYSMEM_IO_READ, .a2 = large_frame * MM_PAGE_SIZE};
    assert(_syscall(&m.kernel, p->pid, 17, &io) == 0 && io.a3 == 92);
    assert(_syscall(&m.kernel, m.proc[1].pid, 17, &io) != 0);

    assert(libkmem_malloc(p, 64, 4) == 0);
    assert(libkmem_copy_from_user(p, 3, 4, 0, 8) == 0);
    assert(libkmem_copy_to_user(p, 4, 1, 4, 8) == 0);
    uint32_t value;
    assert(libread(p, 1, 4, &value) == 0 && value == 92);
    assert(libread(p, 4, 0, &value) != 0);

    assert(libfree(p, 1) == 0 && libfree(p, 3) == 0);
    assert(liballoc(p, 1, 5) == 0 && p->regs[5] == MM_SMALL_MAX_SIZE);
    assert(liballoc(p, MM_SMALL_MAX_SIZE + 1, 6) == 0 && p->regs[6] == MM_MEDIUM_BASE);
    assert(liballoc(p, MM_MEDIUM_MAX_SIZE + 1, 7) == 0 && p->regs[7] == MM_LARGE_BASE);
    assert(p->mm->symrgtbl[6].vmaid == VM_AREA_MEDIUM);
    assert(p->mm->symrgtbl[7].vmaid == VM_AREA_LARGE);
    shutdown_machine(&m);
}

static void vma_limits(void)
{
    struct machine m;
    boot(&m, 4, 4);
    struct pcb_t *p = &m.proc[0];
    addr_t boundaries[] = {MM_MEDIUM_BASE, MM_LARGE_BASE, MM_USER_LIMIT};
    for (int i = 0; i < 3; ++i) {
        addr_t last_page = boundaries[i] - MM_PAGE_SIZE;
        struct sc_regs map = {.a1 = SYSMEM_MAP_OP, .a2 = last_page, .a3 = 2};
        assert(_syscall(&m.kernel, p->pid, 17, &map) != 0);
        assert(p->mm->pgd[last_page / MM_PAGE_SIZE] == 0);
        map.a3 = 1;
        assert(_syscall(&m.kernel, p->pid, 17, &map) == 0);
    }
    struct vm_area_struct *medium = get_vma_by_num(p->mm, VM_AREA_MEDIUM);
    struct sc_regs grow = {.a1 = SYSMEM_INC_OP, .a2 = VM_AREA_MEDIUM,
                           .a3 = medium->vm_max_end - medium->vm_start + 1};
    assert(_syscall(&m.kernel, p->pid, 17, &grow) != 0);
    assert(medium->sbrk == MM_MEDIUM_BASE && medium->vm_end == MM_MEDIUM_BASE);
    grow.a3 = 1;
    assert(_syscall(&m.kernel, p->pid, 17, &grow) == 0);
    assert(medium->vm_end == MM_MEDIUM_BASE + MM_PAGE_SIZE);
    assert(liballoc(p, MM_USER_LIMIT - MM_LARGE_BASE + 1, 0) != 0);
    shutdown_machine(&m);
}

int main(void)
{
    full_swap();
    map_and_registers();
    fifo_and_dma();
    concurrent_syscalls();
    size_classes();
    vma_limits();
    puts("PASS: 32-bit paging regressions");
    return 0;
}
