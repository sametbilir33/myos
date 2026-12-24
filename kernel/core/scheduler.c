#include <core/scheduler.h>
#include <core/spinlock.h>
#include <arch/x86_64/interrupts.h>
#include <arch/x86_64/smp.h>
#include <memory/kheap.h>
#include <runtime/serial.h>

struct irq_context {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rip, cs, rflags, rsp, ss;
} __attribute__((packed));

static struct sched_task tasks[SCHED_MAX_TASKS];
static spinlock_t sched_lock = SPINLOCK_INIT;
static bool sched_initialized;

static int32_t cpu_current_task[SMP_MAX_CPUS];
static int32_t cpu_prev_switching[SMP_MAX_CPUS];
static uint64_t cpu_idle_rsp[SMP_MAX_CPUS];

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

__attribute__((used))
static uint64_t scheduler_irq_dispatch(uint64_t current_rsp, uint64_t source)
{
    if (source == 0)
        interrupts_pit_tick_eoi();
    else if (source == 1)
        smp_lapic_eoi();

    if (!sched_initialized)
        return current_rsp;

    spinlock_acquire(&sched_lock);

    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t prev_id = cpu_current_task[cpu_idx];
    bool prev_is_dead = (prev_id >= 0 && prev_id < SCHED_MAX_TASKS && tasks[prev_id].state == TASK_DEAD);

    /* For timer ticks, only preempt when the current task's time slice expires. */
    if (source != 2 && prev_id >= 0 && prev_id < SCHED_MAX_TASKS && !prev_is_dead) {
        tasks[prev_id].ticks_ran++;
        if (tasks[prev_id].slice_ticks > 1) {
            tasks[prev_id].slice_ticks--;
            cpu_prev_switching[cpu_idx] = -1;
            return current_rsp;
        }
        tasks[prev_id].slice_ticks = 0;
    }

    int32_t next_id = pick_next_task_locked(cpu_idx, prev_id < 0 ? 0 : prev_id);

    if (next_id < 0 || next_id == prev_id) {
        if (prev_is_dead) {
            /* Current task died and no other ready task exists; return to AP idle loop. */
            cpu_current_task[cpu_idx] = -1;
            cpu_prev_switching[cpu_idx] = -1;
            struct cpu_info *cpu = smp_get_cpu(cpu_idx);
            if (cpu)
                cpu->current_task_id = -1;
            if (cpu_idle_rsp[cpu_idx] != 0)
                return cpu_idle_rsp[cpu_idx];
        }

        if (prev_id >= 0 && prev_id < SCHED_MAX_TASKS)
            tasks[prev_id].slice_ticks = SCHED_TIMESLICE_TICKS;

        cpu_prev_switching[cpu_idx] = -1;
        return current_rsp;
    }

    if (prev_id >= 0 && prev_id < SCHED_MAX_TASKS) {
        tasks[prev_id].rsp = current_rsp;
        if (tasks[prev_id].state == TASK_RUNNING)
            tasks[prev_id].state = TASK_SWITCHING;
        cpu_prev_switching[cpu_idx] = prev_id;
    } else {
        cpu_idle_rsp[cpu_idx] = current_rsp;
        cpu_prev_switching[cpu_idx] = -1;
    }

    tasks[next_id].state = TASK_RUNNING;
    tasks[next_id].running_on_cpu = cpu_idx;
    tasks[next_id].slice_ticks = SCHED_TIMESLICE_TICKS;
    cpu_current_task[cpu_idx] = next_id;

    struct cpu_info *cpu = smp_get_cpu(cpu_idx);
    if (cpu)
        cpu->current_task_id = next_id;

    return tasks[next_id].rsp;
}

__attribute__((used))
static void scheduler_post_switch(void)
{
    if (!sched_initialized)
        return;

    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t prev_id = cpu_prev_switching[cpu_idx];

    if (prev_id >= 0 && prev_id < SCHED_MAX_TASKS) {
        if (tasks[prev_id].state == TASK_SWITCHING)
            tasks[prev_id].state = TASK_READY;
        cpu_prev_switching[cpu_idx] = -1;
    }

    spinlock_release(&sched_lock);
}

#define DEFINE_IRQ_STUB(NAME, SOURCE_ID) \
    __attribute__((naked)) static void NAME(void) \
    { \
        __asm__ volatile( \
            "pushq %%rax\n\t" \
            "pushq %%rbx\n\t" \
            "pushq %%rcx\n\t" \
            "pushq %%rdx\n\t" \
            "pushq %%rsi\n\t" \
            "pushq %%rdi\n\t" \
            "pushq %%rbp\n\t" \
            "pushq %%r8\n\t" \
            "pushq %%r9\n\t" \
            "pushq %%r10\n\t" \
            "pushq %%r11\n\t" \
            "pushq %%r12\n\t" \
            "pushq %%r13\n\t" \
            "pushq %%r14\n\t" \
            "pushq %%r15\n\t" \
            "movq %%rsp, %%rdi\n\t" \
            "movq $" #SOURCE_ID ", %%rsi\n\t" \
            "callq scheduler_irq_dispatch\n\t" \
            "movq %%rax, %%rsp\n\t" \
            "callq scheduler_post_switch\n\t" \
            "popq %%r15\n\t" \
            "popq %%r14\n\t" \
            "popq %%r13\n\t" \
            "popq %%r12\n\t" \
            "popq %%r11\n\t" \
            "popq %%r10\n\t" \
            "popq %%r9\n\t" \
            "popq %%r8\n\t" \
            "popq %%rbp\n\t" \
            "popq %%rdi\n\t" \
            "popq %%rsi\n\t" \
            "popq %%rdx\n\t" \
            "popq %%rcx\n\t" \
            "popq %%rbx\n\t" \
            "popq %%rax\n\t" \
            "iretq\n\t" \
            ::: "memory" \
        ); \
    }

DEFINE_IRQ_STUB(sched_pit_irq_stub, 0)
DEFINE_IRQ_STUB(sched_lapic_irq_stub, 1)
DEFINE_IRQ_STUB(sched_yield_irq_stub, 2)

static void task_trampoline(void)
{
    uint32_t cpu_idx = smp_current_cpu_index();
    int32_t tid = cpu_current_task[cpu_idx];

    if (tid >= 0 && tid < SCHED_MAX_TASKS && tasks[tid].entry)
        tasks[tid].entry(tasks[tid].arg);

    uint64_t flags = spinlock_acquire_irqsave(&sched_lock);
    if (tid >= 0 && tid < SCHED_MAX_TASKS)
        tasks[tid].state = TASK_DEAD;
    spinlock_release_irqrestore(&sched_lock, flags);

    for (;;) {
        scheduler_yield();
        __asm__ volatile("sti\n\thlt" ::: "memory");
    }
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
        tasks[i].slice_ticks = 0;
    }

    for (uint32_t c = 0; c < SMP_MAX_CPUS; c++) {
        cpu_current_task[c] = -1;
        cpu_prev_switching[c] = -1;
        cpu_idle_rsp[c] = 0;
    }

    /* Reserve task 0 for the BSP boot/desktop thread. */
    tasks[0].id = 0;
    tasks[0].pid = PID_KERNEL;
    copy_task_name(tasks[0].name, "bsp_main");
    tasks[0].state = TASK_RUNNING;
    tasks[0].cpu_affinity = 0;
    tasks[0].running_on_cpu = 0;
    tasks[0].slice_ticks = SCHED_TIMESLICE_TICKS;
    cpu_current_task[0] = 0;

    interrupts_set_gate((uint8_t)PIT_IRQ_VECTOR, (uintptr_t)sched_pit_irq_stub);
    interrupts_set_gate((uint8_t)LAPIC_TIMER_VECTOR, (uintptr_t)sched_lapic_irq_stub);
    interrupts_set_gate((uint8_t)SCHED_YIELD_VECTOR, (uintptr_t)sched_yield_irq_stub);

    sched_initialized = true;
    serial_write("[SCHED] Preemptive multi-core scheduler initialized\n");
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

    uint8_t *stack = (uint8_t *)kmalloc(SCHED_STACK_SIZE);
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
        kfree(stack);
        return -1;
    }

    if (tasks[slot].stack_base) {
        kfree(tasks[slot].stack_base);
        tasks[slot].stack_base = NULL;
    }

    uint16_t cs = 0, ss = 0;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    __asm__ volatile("mov %%ss, %0" : "=r"(ss));

    uintptr_t stack_top = (uintptr_t)(stack + SCHED_STACK_SIZE) & ~0xFULL;
    struct irq_context *ctx = (struct irq_context *)(stack_top - sizeof(struct irq_context));

    uint64_t *raw = (uint64_t *)ctx;
    for (size_t i = 0; i < sizeof(struct irq_context) / sizeof(uint64_t); i++)
        raw[i] = 0;

    ctx->rip = (uint64_t)(uintptr_t)task_trampoline;
    ctx->cs = cs;
    ctx->rflags = 0x202ULL; /* IF = 1 */
    ctx->rsp = (uint64_t)stack_top;
    ctx->ss = ss;

    tasks[slot].id = slot;
    tasks[slot].pid = pid;
    copy_task_name(tasks[slot].name, name);
    tasks[slot].state = TASK_READY;
    tasks[slot].cpu_affinity = cpu_affinity;
    tasks[slot].running_on_cpu = 0;
    tasks[slot].rsp = (uint64_t)(uintptr_t)ctx;
    tasks[slot].stack_base = stack;
    tasks[slot].entry = entry;
    tasks[slot].arg = arg;
    tasks[slot].ticks_ran = 0;
    tasks[slot].slice_ticks = SCHED_TIMESLICE_TICKS;

    spinlock_release_irqrestore(&sched_lock, flags);
    return slot;
}

void scheduler_yield(void)
{
    if (!sched_initialized)
        return;

    __asm__ volatile("int $0x31" ::: "memory");
}

void scheduler_ap_idle_loop(void)
{
    for (;;) {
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
