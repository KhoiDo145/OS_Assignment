/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System OS module
 */
#include "cpu.h"
#include "timer.h"
#include "sched.h"
#include "loader.h"
#include "mm.h"
#ifdef MM64
#include "mm64.h"
#endif

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>

#include "sysbus.h"
#include "dpi_rtl.h"
#include "dma.h"

static int time_slot;
static int num_cpus;
static atomic_int done = 0;
static struct krnl_t os;

#ifdef MM_PAGING
static unsigned long memramsz;
static unsigned long memswpsz[PAGING_MAX_MMSWP];

struct mmpaging_ld_args {
	/* A dispatched argument struct to compact many-fields passing to loader */
	int vmemsz;
	struct memphy_struct *mram;
	struct memphy_struct **mswp;
	struct memphy_struct *active_mswp;
	int active_mswp_id;
	struct timer_id_t  *timer_id;
};
#endif

static struct ld_args{
	char ** path;
	unsigned long * start_time;
#ifdef MLQ_SCHED
	unsigned long * prio;
#endif
} ld_processes;
int num_processes;

struct cpu_args {
	struct timer_id_t * timer_id;
	int id;
};

#if defined(MM_PAGING) && !defined(MM64)
static void destroy_mm(struct mm_struct *mm)
{
    while (mm->mmap != NULL) {
        struct vm_area_struct *area = mm->mmap;
        mm->mmap = area->vm_next;
        while (area->vm_freerg_list != NULL) {
            struct vm_rg_struct *rg = area->vm_freerg_list;
            area->vm_freerg_list = rg->rg_next;
            free(rg);
        }
        free(area);
    }
    free(mm->pgd);
    free(mm);
}
#endif

static void * cpu_routine(void *args) {
	struct cpu_args *cpu = args;
	struct timer_id_t *timer_id = cpu->timer_id;
	int id = cpu->id;
	/* Check for new process in ready queue */
	int time_left = 0;
	struct pcb_t *proc = NULL;
	while (1) {
		if (proc == NULL) {
			proc = get_proc();
		} else if (proc->pc == proc->code->size) {
#if defined(MM_PAGING) && !defined(MM64)
			int rc = free_pcb_memph(proc);
			if (rc == -EAGAIN) {
				/* The DMA worker still owns a frame. Let another process run. */
				put_proc(proc);
				proc = NULL;
				time_left = 0;
				next_slot(timer_id);
				continue;
			}
			if (rc != 0) {
				fprintf(stderr, "Cannot release memory for PID %u\n", proc->pid);
				exit(EXIT_FAILURE);
			}
#endif
			/* A DMA request can raise its IRQ while memory cleanup runs. */
			while (dma_check_and_clear_irq())
				printf("[CPU PID %u] Handled DMA completion\n", proc->pid);
			printf("\tCPU %d: Processed %2u has finished\n", id, proc->pid);
			remove_running_proc(proc);
#if defined(MM_PAGING) && !defined(MM64)
			destroy_mm(proc->mm);
#endif
			free(proc->code->text);
			free(proc->code);
			free(proc->page_table);
			free(proc);
			proc = get_proc();
			time_left = 0;
		} else if (time_left == 0) {
			printf("\tCPU %d: Put process %2u to run queue\n", id, proc->pid);
			put_proc(proc);
			proc = get_proc();
		}

		/* Recheck the queue after observing the loader's last enqueue. */
		if (proc == NULL && done)
			proc = get_proc();
		if (proc == NULL && done) {
			printf("\tCPU %d stopped\n", id);
			break;
		} else if (proc == NULL) {
			next_slot(timer_id);
			continue;
		} else if (time_left == 0) {
			printf("\tCPU %d: Dispatched process %2u\n", id, proc->pid);
			time_left = time_slot;
		}

		/* Run current process */
		if (proc->pc < proc->code->size) {
			uint32_t pc = proc->pc;
			int rc = run(proc);
			if (rc == -EAGAIN) {
				proc->pc = pc;
				put_proc(proc);
				proc = NULL;
				time_left = 0;
			} else {
				if (rc != 0)
					fprintf(stderr, "PID %u instruction %u failed (%d)\n", proc->pid, pc, rc);
				time_left--;
			}
		}
		next_slot(timer_id);
	}
	detach_event(timer_id);
	pthread_exit(NULL);
}

struct dma_request {
    uint64_t src_pa, dst_pa, length;
    struct dma_request *next;
};

static struct dma_request *dma_head, *dma_tail, *dma_active;
static pthread_mutex_t dma_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t dma_cond = PTHREAD_COND_INITIALIZER;
static bool dma_initialized, dma_accepting;

static bool dma_overlaps(uint64_t start, uint64_t length,
                         uint64_t buffer, uint64_t buffer_length)
{
    if (length == 0 || buffer_length == 0)
        return false;
    return start <= buffer ? buffer - start < length : start - buffer < buffer_length;
}

static bool request_uses_range(const struct dma_request *req, uint64_t start, uint64_t length)
{
    return req != NULL &&
           (dma_overlaps(start, length, req->src_pa, req->length) ||
            dma_overlaps(start, length, req->dst_pa, req->length));
}

int dma_range_busy(uint64_t start, uint64_t length)
{
    pthread_mutex_lock(&dma_lock);
    bool busy = request_uses_range(dma_active, start, length);
    for (const struct dma_request *req = dma_head; !busy && req != NULL; req = req->next)
        busy = request_uses_range(req, start, length);
    pthread_mutex_unlock(&dma_lock);
    return busy;
}

int dma_enqueue_request(uint64_t src_pa, uint64_t dst_pa, uint64_t length)
{
    struct dma_request *req = malloc(sizeof(*req));
    if (req == NULL)
        return -1;
    *req = (struct dma_request){.src_pa = src_pa, .dst_pa = dst_pa, .length = length};

    pthread_mutex_lock(&dma_lock);
    if (!dma_accepting) {
        pthread_mutex_unlock(&dma_lock);
        free(req);
        return -1;
    }
    if (dma_tail != NULL)
        dma_tail->next = req;
    else
        dma_head = req;
    dma_tail = req;
    pthread_cond_signal(&dma_cond);
    pthread_mutex_unlock(&dma_lock);
    return 0;
}

static void *co_processor(void *arg)
{
    (void)arg;
    int status = rtl_dma_init_simulation();
    pthread_mutex_lock(&dma_lock);
    dma_initialized = true;
    dma_accepting = status == 0;
    pthread_cond_broadcast(&dma_cond);

    while (dma_accepting || dma_head != NULL) {
        while (dma_head == NULL && dma_accepting)
            pthread_cond_wait(&dma_cond, &dma_lock);
        if (dma_head == NULL)
            break;

        struct dma_request *req = dma_head;
        dma_head = req->next;
        if (dma_head == NULL)
            dma_tail = NULL;
        dma_active = req;
        pthread_mutex_unlock(&dma_lock);

        if (do_dma(NULL, req->src_pa, req->dst_pa, req->length) != 0)
            fprintf(stderr, "DMA transfer failed\n");

        pthread_mutex_lock(&dma_lock);
        dma_active = NULL;
        free(req);
    }
    pthread_mutex_unlock(&dma_lock);
    if (status == 0)
        rtl_dma_cleanup_simulation();
    return NULL;
}

static void * ld_routine(void * args) {
#ifdef MM_PAGING
	struct memphy_struct* mram = ((struct mmpaging_ld_args *)args)->mram;
	struct memphy_struct** mswp = ((struct mmpaging_ld_args *)args)->mswp;
	struct memphy_struct* active_mswp = ((struct mmpaging_ld_args *)args)->active_mswp;
	struct timer_id_t * timer_id = ((struct mmpaging_ld_args *)args)->timer_id;
#else
	struct timer_id_t * timer_id = (struct timer_id_t*)args;
#endif
	int i = 0;
  /* TODO init kernel page table directory */
#ifdef MM64
	os.krnl_pgd = (addr_t*)malloc(PAGING64_MAX_PGN * sizeof(addr_t));
	os.krnl_p4d = NULL;
	os.krnl_pud = NULL;
	os.krnl_pmd = NULL;
	os.krnl_pt = NULL;
#endif
	i=0;
	printf("ld_routine\n");
	os.mram = mram;
	os.mswp = mswp;
	os.active_mswp = active_mswp;
	os.active_mswp_id = ((struct mmpaging_ld_args *)args)->active_mswp_id;
	os.mm = (struct mm_struct*)malloc(sizeof(struct mm_struct));
	if (os.mm == NULL || init_mm(os.mm, NULL) != 0) {
		fprintf(stderr, "Cannot initialize kernel memory\n");
		exit(EXIT_FAILURE);
	}
#ifndef MM64
	os.krnl_pgd = os.mm->pgd;
#endif
	while (i < num_processes) {
		struct pcb_t * proc = load(ld_processes.path[i]);
		proc->krnl = &os;

#ifdef MLQ_SCHED
	proc->prio = ld_processes.prio[i];
#endif
	while (current_time() < ld_processes.start_time[i]) {
		next_slot(timer_id);
	}
#ifdef MM_PAGING
	proc->mm = (struct mm_struct*)malloc(sizeof(struct mm_struct));
	if (proc->mm == NULL || init_mm(proc->mm, proc) != 0) {
		fprintf(stderr, "Cannot initialize user memory for PID %u\n", proc->pid);
		exit(EXIT_FAILURE);
	}
#endif
		printf("\tLoaded a process at %s, PID: %d PRIO: %ld\n",
			ld_processes.path[i], proc->pid, ld_processes.prio[i]);
		add_proc(proc);
		free(ld_processes.path[i]);
		i++;
		next_slot(timer_id);
	}
	free(ld_processes.path);
	free(ld_processes.start_time);
#ifdef MLQ_SCHED
	free(ld_processes.prio);
#endif
	done = 1;
	detach_event(timer_id);
	pthread_exit(NULL);
}

static void read_config(const char * path) {
	FILE * file;
	if ((file = fopen(path, "r")) == NULL) {
		printf("Cannot find configure file at %s\n", path);
		exit(1);
	}
	fscanf(file, "%d %d %d\n", &time_slot, &num_cpus, &num_processes);
	ld_processes.path = (char**)malloc(sizeof(char*) * num_processes);
	ld_processes.start_time = (unsigned long*)
		malloc(sizeof(unsigned long) * num_processes);
#ifdef MM_PAGING
	int sit;
#ifdef MM_FIXED_MEMSZ
	/* We provide here a back compatible with legacy OS simulatiom config file
         * In which, it have no addition config line for Mema, keep only one line
	 * for legacy info 
         *  [time slice] [N = Number of CPU] [M = Number of Processes to be run]
         */
        memramsz = PAGING_MEMRAMSZ;
        memswpsz[0] = 0x1000000;
	for(sit = 1; sit < PAGING_MAX_MMSWP; sit++)
		memswpsz[sit] = 0;
#else
	/* Read input config of memory size: MEMRAM and upto 4 MEMSWP (mem swap)
	 * Format: (size=0 result non-used memswap, must have RAM and at least 1 SWAP)
	 *        MEM_RAM_SZ MEM_SWP0_SZ MEM_SWP1_SZ MEM_SWP2_SZ MEM_SWP3_SZ
	*/
	if (fscanf(file, "%lu", &memramsz) != 1) {
		fprintf(stderr, "Missing RAM capacity\n");
		exit(EXIT_FAILURE);
	}
	for(sit = 0; sit < PAGING_MAX_MMSWP; sit++)
		if (fscanf(file, "%lu", &memswpsz[sit]) != 1) {
			fprintf(stderr, "Missing swap capacity for bank %d\n", sit);
			exit(EXIT_FAILURE);
		}

       fscanf(file, "\n"); /* Final character */
#endif
#endif

#ifdef MLQ_SCHED
	ld_processes.prio = (unsigned long*)
		malloc(sizeof(unsigned long) * num_processes);
#endif
	int i;
	for (i = 0; i < num_processes; i++) {
		ld_processes.path[i] = (char*)malloc(sizeof(char) * 100);
		ld_processes.path[i][0] = '\0';
		strcat(ld_processes.path[i], "input/proc/");
		char proc[100];
#ifdef MLQ_SCHED
		fscanf(file, "%lu %s %lu\n", &ld_processes.start_time[i], proc, &ld_processes.prio[i]);
#else
		fscanf(file, "%lu %s\n", &ld_processes.start_time[i], proc);
#endif
		strcat(ld_processes.path[i], proc);
	}
	fclose(file);
}

int main(int argc, char * argv[]) {
	/* Read config */
	if (argc != 2) {
		printf("Usage: os [path to configure file]\n");
		return 1;
	}
	char path[100];
	path[0] = '\0';
	strcat(path, "input/");
	strcat(path, argv[1]);
	read_config(path);

	pthread_t * cpu = (pthread_t*)malloc(num_cpus * sizeof(pthread_t));
	pthread_t dma;
	struct cpu_args * args =
		(struct cpu_args*)malloc(sizeof(struct cpu_args) * num_cpus);
	pthread_t ld;
	
	/* Init timer */
	int i;
	for (i = 0; i < num_cpus; i++) {
		args[i].timer_id = attach_event();
		args[i].id = i;
	}
	struct timer_id_t * ld_event = attach_event();
	start_timer();

#ifdef MM_PAGING
	/* Init all MEMPHY include 1 MEMRAM and n of MEMSWP */
	int rdmflag = 1; /* By default memphy is RANDOM ACCESS MEMORY */

	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP] = {0};
	struct memphy_struct *banks[PAGING_MAX_MMSWP] = {0};
	int active_id = -1;
#ifndef MM64
	if (memramsz > PAGING_MEMRAMSZ) {
		fprintf(stderr, "32-bit PTEs address %u bytes of RAM; using that capacity\n", PAGING_MEMRAMSZ);
		memramsz = PAGING_MEMRAMSZ;
	}
#endif

	/* Create MEM RAM */
	if (init_memphy(&mram, memramsz, rdmflag) != 0 ||
	    memory_bank_attach(mram.storage, (size_t)mram.maxsz) == MEMORY_BANK_INVALID) {
		fprintf(stderr, "Cannot initialize RAM for DMA\n");
		return 1;
	}

        /* Create all MEM SWAP */ 
	int sit;
	for (sit = 0; sit < PAGING_MAX_MMSWP; ++sit) {
		if (memswpsz[sit] == 0)
			continue;
		if (memswpsz[sit] > PAGING_MEMSWPSZ ||
		    init_memphy(&mswp[sit], memswpsz[sit], rdmflag) != 0) {
			fprintf(stderr, "Cannot initialize swap bank %d\n", sit);
			return 1;
		}
		banks[sit] = &mswp[sit];
		if (active_id < 0)
			active_id = sit;
	}

	/* In Paging mode, it needs passing the system mem to each PCB through loader*/
	struct mmpaging_ld_args *mm_ld_args = (struct mmpaging_ld_args*)malloc(sizeof(struct mmpaging_ld_args));

	mm_ld_args->timer_id = ld_event;
	mm_ld_args->mram = (struct memphy_struct *) &mram;
	mm_ld_args->mswp = banks;
	mm_ld_args->active_mswp = active_id < 0 ? NULL : banks[active_id];
        mm_ld_args->active_mswp_id = active_id < 0 ? 0 : active_id;


#endif

	/* Init scheduler */
	init_scheduler();
	int dma_started = pthread_create(&dma, NULL, co_processor, NULL) == 0;
	if (dma_started) {
		pthread_mutex_lock(&dma_lock);
		while (!dma_initialized)
			pthread_cond_wait(&dma_cond, &dma_lock);
		pthread_mutex_unlock(&dma_lock);
	}

	/* Run CPU and loader */
#ifdef MM_PAGING
	pthread_create(&ld, NULL, ld_routine, (void*)mm_ld_args);
#else
	pthread_create(&ld, NULL, ld_routine, (void*)ld_event);
#endif
	for (i = 0; i < num_cpus; i++) {
		pthread_create(&cpu[i], NULL,
			cpu_routine, (void*)&args[i]);
	}

	/* Wait for CPU and loader finishing */
	for (i = 0; i < num_cpus; i++) {
		pthread_join(cpu[i], NULL);
	}
	pthread_join(ld, NULL);
	if (dma_started) {
		pthread_mutex_lock(&dma_lock);
		dma_accepting = false;
		pthread_cond_broadcast(&dma_cond);
		pthread_mutex_unlock(&dma_lock);
		pthread_join(dma, NULL);
	}
	memory_bank_cleanup();
#if defined(MM_PAGING) && !defined(MM64)
	destroy_mm(os.mm);
#endif
#ifdef MM_PAGING
	for (int i = 0; i < PAGING_MAX_MMSWP; ++i)
		if (banks[i] != NULL) destroy_memphy(banks[i]);
	destroy_memphy(&mram);
	free(mm_ld_args);
#endif
	free(args);
	free(cpu);

	/* Stop timer */
	stop_timer();

	return 0;

}



