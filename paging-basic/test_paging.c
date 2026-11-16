#include "mm.h"
#ifdef MM64
#error This test must run in 32-bit paging mode.
#endif
#include "libmem.h"
#include "syscall.h"
#include "queue.h"
#include "cpu.h"
#include <stdlib.h>
#include <string.h>

static int checks;
#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

struct fixture {
    struct memphy_struct ram;
    struct mm_struct mm[2];
    struct mm_struct kernel_mm;
    struct queue_t running;
    struct krnl_t kernel;
    struct pcb_t proc[2];
};

static int free_frames(struct fixture *f)
{
    int n = 0;
    for (struct framephy_struct *p = f->ram.free_fp_list; p; p = p->fp_next) {
        CHECK(n < 64);
        n++;
    }
    return n;
}

static void setup(struct fixture *f)
{
    memset(f, 0, sizeof(*f));
    CHECK(init_memphy(&f->ram, 64 * PAGING_PAGESZ, 1) == 0);
    CHECK(init_mm(&f->kernel_mm, NULL) == 0);
    f->kernel.mm = &f->kernel_mm;
    f->kernel.mram = &f->ram;
    f->kernel.running_list = &f->running;
    f->running.size = 2;
    for (int i = 0; i < 2; i++) {
        f->proc[i].pid = i + 1;
        f->proc[i].krnl = &f->kernel;
        f->proc[i].mm = &f->mm[i];
        CHECK(init_mm(&f->mm[i], &f->proc[i]) == 0);
        f->running.proc[i] = &f->proc[i];
    }
}

static void teardown(struct fixture *f)
{
    for (int i = 0; i < 3; i++) {
        struct mm_struct *mm = i < 2 ? &f->mm[i] : &f->kernel_mm;
        free(mm->pgd);
        while (mm->mmap) {
            struct vm_area_struct *vma = mm->mmap;
            mm->mmap = vma->vm_next;
            while (vma->vm_freerg_list) {
                struct vm_rg_struct *region = vma->vm_freerg_list;
                vma->vm_freerg_list = region->rg_next;
                free(region);
            }
            free(vma);
        }
    }
    while (f->ram.free_fp_list) {
        struct framephy_struct *frame = f->ram.free_fp_list;
        f->ram.free_fp_list = frame->fp_next;
        free(frame);
    }
    free(f->ram.storage);
}

static void expect_byte(struct pcb_t *proc, uint32_t region, addr_t offset, uint32_t expected)
{
    uint32_t value = 0xdeadbeef;
    CHECK(libread(proc, region, offset, &value) == 0);
    CHECK(value == expected);
}

static void test_smoke(void)
{
    struct fixture f;
    setup(&f);
    CHECK(liballoc(&f.proc[0], 5000, 1) == 0);
    CHECK(f.mm[0].mmap->sbrk == 5000);
    CHECK(f.mm[0].mmap->vm_end == 5120);
    CHECK(PAGING_PAGE_PRESENT(pte_get_entry(&f.mm[0], 0, &f.proc[0])));
    CHECK(PAGING_PTE_FPN(pte_get_entry(&f.mm[0], 0, &f.proc[0])) == 0);
    CHECK(libwrite(&f.proc[0], 65, 1, 0) == 0);
    expect_byte(&f.proc[0], 1, 0, 65);
    teardown(&f);
}

static void test_regions_and_isolation(void)
{
    struct fixture f;
    setup(&f);
    CHECK(f.mm[0].mmap->vm_mm == &f.mm[0]);
    CHECK(f.mm[0].mmap->vm_freerg_list == NULL);
    CHECK(sizeof(addr_t) == 4);
    CHECK(f.kernel_mm.mmap->vm_start == MM_USER_LIMIT);
    for (int i = 0; i < PAGING_MAX_PGN; i++)
        CHECK(f.mm[0].pgd[i] == 0);
    CHECK(liballoc(&f.proc[0], 5000, 1) == 0);
    CHECK(libwrite(&f.proc[0], 31, 1, 255) == 0);
    CHECK(libwrite(&f.proc[0], 32, 1, 256) == 0);
    expect_byte(&f.proc[0], 1, 255, 31);
    expect_byte(&f.proc[0], 1, 256, 32);
    CHECK(libwrite(&f.proc[0], (BYTE)255, 1, 4095) == 0);
    CHECK(libwrite(&f.proc[0], 66, 1, 4096) == 0);
    CHECK(libwrite(&f.proc[0], 67, 1, 4999) == 0);
    expect_byte(&f.proc[0], 1, 4095, 255);
    expect_byte(&f.proc[0], 1, 4096, 66);
    expect_byte(&f.proc[0], 1, 4999, 67);
    int before = free_frames(&f);
    CHECK(liballoc(&f.proc[0], 100, 2) == 0);
    CHECK(f.mm[0].symrgtbl[2].rg_start == 5000);
    CHECK(f.mm[0].mmap->sbrk == 5100);
    CHECK(f.mm[0].mmap->vm_end == 5120);
    CHECK(free_frames(&f) == before);
    CHECK(libwrite(&f.proc[0], 91, 2, 23) == 0);
    expect_byte(&f.proc[0], 2, 23, 91);

    CHECK(liballoc(&f.proc[1], 5000, 1) == 0);
    CHECK(libwrite(&f.proc[1], 99, 1, 4096) == 0);
    expect_byte(&f.proc[0], 1, 4096, 66);
    expect_byte(&f.proc[1], 1, 4096, 99);
    CHECK(PAGING_PTE_FPN(pte_get_entry(&f.mm[0], 1, &f.proc[0])) !=
          PAGING_PTE_FPN(pte_get_entry(&f.mm[1], 1, &f.proc[1])));

    uint32_t unchanged = 123;
    CHECK(libread(&f.proc[0], 1, 5000, &unchanged) != 0);
    CHECK(unchanged == 123);
    CHECK(libwrite(&f.proc[0], 1, 1, 5000) != 0);
    CHECK(libwrite(&f.proc[0], 1, 29, 0) != 0);
    CHECK(liballoc(&f.proc[0], 0, 3) != 0);
    CHECK(liballoc(&f.proc[0], 1, 30) != 0);
    CHECK(liballoc(&f.proc[0], 1, 1) != 0);
    CHECK(get_symrg_byid(&f.mm[0], 30) == NULL);
    CHECK(get_vma_by_num(&f.mm[0], 1) == NULL);

    struct sc_regs request = {0};
    request.a1 = SYSMEM_IO_READ;
    request.a2 = PAGING_PTE_FPN(pte_get_entry(&f.mm[1], 0, &f.proc[1])) * PAGING_PAGESZ;
    CHECK(_syscall(&f.kernel, f.proc[0].pid, 17, &request) != 0);
    request.a2 = 6000; /* Mapped frame, but no live user region owns this byte. */
    CHECK(_syscall(&f.kernel, f.proc[0].pid, 17, &request) != 0);
    request.a2 = f.ram.maxsz;
    CHECK(_syscall(&f.kernel, f.proc[0].pid, 17, &request) != 0);
    CHECK(_syscall(&f.kernel, 999, 17, &request) != 0);

    before = free_frames(&f);
    CHECK(liballoc(&f.proc[0], 64 * PAGING_PAGESZ, 3) != 0);
    CHECK(free_frames(&f) == before);
    CHECK(f.mm[0].mmap->sbrk == 5100 && f.mm[0].mmap->vm_end == 5120);
    CHECK(f.mm[0].symrgtbl[3].rg_start == f.mm[0].symrgtbl[3].rg_end);
    expect_byte(&f.proc[0], 1, 4096, 66);
    CHECK(libfree(&f.proc[0], 1) == 0);
    CHECK(libfree(&f.proc[0], 1) != 0);
    CHECK(libfree(&f.proc[0], 30) != 0);
    CHECK(libread(&f.proc[0], 1, 0, &unchanged) != 0);
    before = free_frames(&f);
    CHECK(liballoc(&f.proc[0], 100, 3) == 0);
    CHECK(f.mm[0].symrgtbl[3].rg_start == 0);
    CHECK(free_frames(&f) == before);
    CHECK(libwrite(&f.proc[0], 22, 3, 0) == 0);
    expect_byte(&f.proc[0], 3, 0, 22);
    teardown(&f);
}

static void test_user_boundary_and_cpu(void)
{
    struct fixture f;
    setup(&f);
    addr_t base = MM_USER_LIMIT - 8192; /* Last part of user space. */
    f.mm[0].mmap->vm_start = base;
    f.mm[0].mmap->sbrk = base;
    f.mm[0].mmap->vm_end = base;
    CHECK(liballoc(&f.proc[0], 5000, 1) == 0);
    CHECK(f.mm[0].symrgtbl[1].rg_start == base);
    CHECK(libwrite(&f.proc[0], 77, 1, 4096) == 0);
    expect_byte(&f.proc[0], 1, 4096, 77);
    CHECK(f.mm[0].pgd[base / PAGING_PAGESZ] != 0 && f.mm[0].pgd[0] == 0);
    CHECK(liballoc(&f.proc[0], 8192, 2) != 0);
    CHECK(libwrite(&f.proc[0], 1, 1, MM_USER_LIMIT - base) != 0);
    addr_t a, b, c, d, e;
    CHECK(get_pd_from_address(UINT32_C(1) << PAGING_CPU_BUS_WIDTH, &a, &b, &c, &d, &e) != 0);
    teardown(&f);

    setup(&f);
    struct inst_t instructions[] = {
        {.opcode = ALLOC, .arg_0 = 5000, .arg_1 = 1},
        {.opcode = WRITE, .arg_0 = 255, .arg_1 = 1, .arg_2 = 4096},
        {.opcode = READ, .arg_0 = 1, .arg_1 = 4096, .arg_2 = 2},
        {.opcode = READ, .arg_0 = 1, .arg_1 = 4096, .arg_2 = 10}
    };
    struct code_seg_t code = {.text = instructions, .size = 4};
    f.proc[0].code = &code;
    for (int i = 0; i < 3; i++)
        CHECK(run(&f.proc[0]) == 0);
    CHECK(f.proc[0].regs[2] == 255);
    CHECK(run(&f.proc[0]) != 0);
    teardown(&f);
}

int main(int argc, char **argv)
{
    test_smoke();
    if (argc > 1 && strcmp(argv[1], "smoke") == 0) {
        printf("PASS smoke (%d checks)\n", checks);
        return 0;
    }
    test_regions_and_isolation();
    test_user_boundary_and_cpu();
    printf("PASS basic 32-bit paging (%d checks)\n", checks);
    return 0;
}
