#include <core/scheduler.h>
#include <core/spinlock.h>
#include <arch/x86_64/smp.h>
#include <memory/dma.h>
#include <runtime/serial.h>

static struct sched_task tasks[SCHED_MAX_TASKS];
static spinlock_t sched_lock = SPINLOCK_INIT;
static bool sched_initialized;

/* Per-CPU state for safe SMP context switching. */
static int32_t cpu_current_task[SMP_MAX_CPUS];
static int32_t cpu_prev_switching[SMP_MAX_CPUS];
static uint64_t cpu_idle_rsp[SMP_MAX_CPUS];
static uint64_t cpu_saved_flags[SMP_MAX_CPUS];

static void copy_task_name(char dst[32], const char *src)
{
    size_t i = 0;
    if (src) {
        while (i < 31 && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

__attribute__((naked))
static void context_switch(uint64_t *old_rsp, uint64_t new_rsp)
{
    (void)old_rsp;
    (void)new_rsp;
    __asm__ volatile(
        "pushq %%rbp\n\t"
        "pushq %%rbx\n\t"
        "pushq %%r12\n\t"
        "pushq %%r13\n\t"
        "pushq %%r14\n\t"
        "pushq %%r15\n\t"
        "movq %%rsp, (%%rdi)\n\t"
        "movq %%rsi, %%rsp\n\t"
        "popq %%r15\n\t"
        "popq %%r14\n\t"
        "popq %%r13\n\t"
        "popq %%r12\n\t"
        "popq %%rbx\n\t"
        "popq %%rbp\n\t"
        "retq\n\t"
        ::: "memory"
    );
}

static void scheduler_post_switch(void)
{
    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t prev_id = cpu_prev_switching[cpu_idx];

    if (prev_id >= 0 && prev_id < SCHED_MAX_TASKS) {
        if (tasks[prev_id].state == TASK_SWITCHING)
            tasks[prev_id].state = TASK_READY;
        cpu_prev_switching[cpu_idx] = -1;
    }

    uint64_t flags = cpu_saved_flags[cpu_idx];
    spinlock_release_irqrestore(&sched_lock, flags);
}

static void task_trampoline(void)
{
    scheduler_post_switch();
    __asm__ volatile("sti" ::: "memory");

    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t tid = cpu_current_task[cpu_idx];

    if (tid >= 0 && tid < SCHED_MAX_TASKS && tasks[tid].entry) {
        tasks[tid].entry(tasks[tid].arg);
    }

    /* Task returned: mark it dead and switch back to idle/next task. */
    uint64_t flags = spinlock_acquire_irqsave(&sched_lock);
    if (tid >= 0 && tid < SCHED_MAX_TASKS) {
        tasks[tid].state = TASK_DEAD;
    }
    cpu_current_task[cpu_idx] = -1;
    uint64_t idle_rsp = cpu_idle_rsp[cpu_idx];
    uint64_t dummy_rsp = 0;
    cpu_saved_flags[cpu_idx] = flags;
    context_switch(&dummy_rsp, idle_rsp);

    for (;;)
        __asm__ volatile("hlt" ::: "memory");
}

void scheduler_init(void)
{
    for (int32_t i = 0; i < SCHED_MAX_TASKS; i++) {
        tasks[i].id = i;
        tasks[i].pid = PID_INVALID;
        tasks[i].name[0] = '\0';
        tasks[i].state = TASK_UNUSED;
        tasks[i].cpu_affinity = SCHED_ANY_CPU;
        tasks[i].running_on_cpu = 0;
        tasks[i].rsp = 0;
        tasks[i].stack_base = NULL;
        tasks[i].entry = NULL;
        tasks[i].arg = NULL;
        tasks[i].ticks_ran = 0;
    }

    for (uint32_t c = 0; c < SMP_MAX_CPUS; c++) {
        cpu_current_task[c] = -1;
        cpu_prev_switching[c] = -1;
        cpu_idle_rsp[c] = 0;
        cpu_saved_flags[c] = 0;
    }

    /* Reserve task 0 for the BSP boot/desktop thread. */
    tasks[0].id = 0;
    tasks[0].pid = PID_KERNEL;
    copy_task_name(tasks[0].name, "bsp_main");
    tasks[0].state = TASK_RUNNING;
    tasks[0].cpu_affinity = 0;
    tasks[0].running_on_cpu = 0;
    cpu_current_task[0] = 0;

    sched_initialized = true;
    serial_write("[SCHED] Multi-core scheduler initialized\n");
}

int32_t scheduler_spawn(
    const char *name,
    pid_t pid,
    task_entry_t entry,
    void *arg,
    uint32_t cpu_affinity
)
{
    if (!sched_initialized || !entry)
        return -1;

    uint8_t *stack = (uint8_t *)dma_alloc(SCHED_STACK_SIZE, NULL);
    if (!stack)
        return -1;

    uint64_t flags = spinlock_acquire_irqsave(&sched_lock);

    int32_t slot = -1;
    for (int32_t i = 1; i < SCHED_MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED || tasks[i].state == TASK_DEAD) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        spinlock_release_irqrestore(&sched_lock, flags);
        return -1;
    }

    uint64_t *sp = (uint64_t *)((uintptr_t)(stack + SCHED_STACK_SIZE) & ~0xFULL);

    /* Initial context_switch stack frame: ret -> task_trampoline, then 6 callee-saved regs. */
    *(--sp) = (uint64_t)(uintptr_t)task_trampoline;
    *(--sp) = 0; /* rbp */
    *(--sp) = 0; /* rbx */
    *(--sp) = 0; /* r12 */
    *(--sp) = 0; /* r13 */
    *(--sp) = 0; /* r14 */
    *(--sp) = 0; /* r15 */

    tasks[slot].id = slot;
    tasks[slot].pid = pid;
    copy_task_name(tasks[slot].name, name);
    tasks[slot].state = TASK_READY;
    tasks[slot].cpu_affinity = cpu_affinity;
    tasks[slot].running_on_cpu = 0;
    tasks[slot].rsp = (uint64_t)(uintptr_t)sp;
    tasks[slot].stack_base = stack;
    tasks[slot].entry = entry;
    tasks[slot].arg = arg;
    tasks[slot].ticks_ran = 0;

    spinlock_release_irqrestore(&sched_lock, flags);
    return slot;
}

static int32_t pick_next_task_locked(uint32_t cpu_idx, int32_t start_after)
{
    for (int32_t offset = 1; offset <= SCHED_MAX_TASKS; offset++) {
        int32_t idx = (start_after + offset) % SCHED_MAX_TASKS;
        if (tasks[idx].state != TASK_READY)
            continue;
        if (tasks[idx].cpu_affinity != SCHED_ANY_CPU && tasks[idx].cpu_affinity != cpu_idx)
            continue;
        return idx;
    }
    return -1;
}

void scheduler_yield(void)
{
    if (!sched_initialized)
        return;

    uint32_t cpu_idx = smp_current_cpu_index();
    uint64_t flags = spinlock_acquire_irqsave(&sched_lock);

    int32_t prev_id = cpu_current_task[cpu_idx];
    int32_t next_id = pick_next_task_locked(cpu_idx, prev_id < 0 ? 0 : prev_id);

    if (next_id < 0 || next_id == prev_id) {
        spinlock_release_irqrestore(&sched_lock, flags);
        return;
    }

    uint64_t *old_rsp_ptr = &cpu_idle_rsp[cpu_idx];
    if (prev_id >= 0 && prev_id < SCHED_MAX_TASKS) {
        if (tasks[prev_id].state == TASK_RUNNING)
            tasks[prev_id].state = TASK_SWITCHING;
        cpu_prev_switching[cpu_idx] = prev_id;
        old_rsp_ptr = &tasks[prev_id].rsp;
    } else {
        cpu_prev_switching[cpu_idx] = -1;
    }

    tasks[next_id].state = TASK_RUNNING;
    tasks[next_id].running_on_cpu = cpu_idx;
    tasks[next_id].ticks_ran++;
    cpu_current_task[cpu_idx] = next_id;
    cpu_saved_flags[cpu_idx] = flags;

    struct cpu_info *cpu = smp_get_cpu(cpu_idx);
    if (cpu)
        cpu->current_task_id = next_id;

    context_switch(old_rsp_ptr, tasks[next_id].rsp);

    scheduler_post_switch();
}

void scheduler_ap_idle_loop(void)
{
    uint32_t cpu_idx = smp_current_cpu_index();

    for (;;) {
        if (sched_initialized) {
            uint64_t flags = spinlock_acquire_irqsave(&sched_lock);
            int32_t next_id = pick_next_task_locked(cpu_idx, 0);
            if (next_id >= 0) {
                cpu_prev_switching[cpu_idx] = -1;
                tasks[next_id].state = TASK_RUNNING;
                tasks[next_id].running_on_cpu = cpu_idx;
                tasks[next_id].ticks_ran++;
                cpu_current_task[cpu_idx] = next_id;
                cpu_saved_flags[cpu_idx] = flags;

                struct cpu_info *cpu = smp_get_cpu(cpu_idx);
                if (cpu)
                    cpu->current_task_id = next_id;

                context_switch(&cpu_idle_rsp[cpu_idx], tasks[next_id].rsp);
                scheduler_post_switch();
                continue;
            }
            spinlock_release_irqrestore(&sched_lock, flags);
        }

        __asm__ volatile("sti\n\thlt" ::: "memory");
    }
}

uint32_t scheduler_active_task_count(void)
{
    uint32_t count = 0;
    uint64_t flags = spinlock_acquire_irqsave(&sched_lock);
    for (int32_t i = 0; i < SCHED_MAX_TASKS; i++) {
        if (tasks[i].state == TASK_READY || tasks[i].state == TASK_RUNNING)
            count++;
    }
    spinlock_release_irqrestore(&sched_lock, flags);
    return count;
}

struct sched_task *scheduler_current_task(void)
{
    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t tid = cpu_current_task[cpu_idx];
    if (tid < 0 || tid >= SCHED_MAX_TASKS)
        return NULL;
    return &tasks[tid];
}
