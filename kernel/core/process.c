#include <core/process.h>
#include <graphics/graphics.h>
#include <arch/x86_64/interrupts.h>
#include <runtime/serial.h>

static struct process processes[PROCESS_MAX_COUNT];
static pid_t current_pid = PID_KERNEL;
static pid_t next_auto_pid = PID_COMPOSITOR + 1; /* PID 0 = kernel, PID 1 = compositor */
static bool process_initialized;
static process_cleanup_hook_t cleanup_hook;

static void copy_name(char dst[PROCESS_NAME_MAX], const char *src)
{
    size_t i = 0;
    if (src) {
        while (i < PROCESS_NAME_MAX - 1 && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static struct process *find_slot_by_pid(pid_t pid)
{
    if (pid < 0)
        return NULL;

    for (size_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        if (processes[i].state != PROC_UNUSED && processes[i].pid == pid)
            return &processes[i];
    }
    return NULL;
}

static struct process *find_free_slot(void)
{
    for (size_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        if (processes[i].state == PROC_UNUSED)
            return &processes[i];
    }
    return NULL;
}

void process_panic(const char *message, pid_t pid, int code)
{
    __asm__ volatile("cli" ::: "memory");

    serial_write("\n[KERNEL PANIC] ");
    serial_write(message ? message : "Fatal critical process failure");
    serial_write("\n[KERNEL PANIC] PID: ");
    serial_write_dec((uint64_t)(pid < 0 ? 0 : pid));
    serial_write(" | Code: ");
    serial_write_dec((uint64_t)(code < 0 ? -code : code));
    serial_write("\n[KERNEL PANIC] System halted.\n");

    /* Draw panic screen directly to frontbuffer (bypassing compositor). */
    uint32_t sw = framebuffer_width();
    uint32_t sh = framebuffer_height();
    if (sw > 0 && sh > 0) {
        uint32_t bg = framebuffer_rgb(120, 18, 22);
        uint32_t fg = framebuffer_rgb(255, 245, 245);
        uint32_t dim = framebuffer_rgb(235, 190, 190);

        framebuffer_reset_clip();
        framebuffer_clear(bg);
        framebuffer_draw_text(40, 48, "KERNEL PANIC", fg, 2);
        framebuffer_draw_text(40, 96, message ? message : "Critical process terminated.", fg, 1);

        if (pid == PID_COMPOSITOR) {
            framebuffer_draw_text(40, 128, "Compositor (PID 1) has terminated. OS cannot continue.", dim, 1);
        }

        framebuffer_draw_text(40, 168, "System halted.", dim, 1);
        graphics_present();
    }

    for (;;)
        __asm__ volatile("cli; hlt" ::: "memory");
}

void process_system_init(void)
{
    for (size_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        processes[i].pid = PID_INVALID;
        processes[i].ppid = PID_INVALID;
        processes[i].name[0] = '\0';
        processes[i].state = PROC_UNUSED;
        processes[i].exit_code = 0;
        processes[i].critical = false;
        processes[i].uid = 0;
        processes[i].gid = 0;
        processes[i].euid = 0;
        processes[i].egid = 0;
        processes[i].umask = 0022u;
        processes[i].nice = 0;
        processes[i].pending_signals = 0;
        processes[i].pml4_phys = 0;
        processes[i].brk_base = 0;
        processes[i].brk_current = 0;
        processes[i].mmap_next = 0x0000600000000000ULL;
        processes[i].start_ticks = 0;
        processes[i].cwd[0] = '/';
        processes[i].cwd[1] = '\0';
    }

    current_pid = PID_KERNEL;
    next_auto_pid = PID_COMPOSITOR + 1;
    process_initialized = true;

    /* Register PID 0 as kernel. */
    process_create_with_pid(PID_KERNEL, "kernel", true);
    serial_write("[PROC] Process subsystem initialized (PID 0: kernel)\n");
}

void process_set_cleanup_hook(process_cleanup_hook_t hook)
{
    cleanup_hook = hook;
}

pid_t process_create_with_pid(pid_t desired_pid, const char *name, bool critical)
{
    if (!process_initialized || desired_pid < 0)
        return PID_INVALID;

    if (find_slot_by_pid(desired_pid) != NULL)
        return PID_INVALID;

    struct process *slot = find_free_slot();
    if (!slot)
        return PID_INVALID;

    slot->pid = desired_pid;
    slot->ppid = current_pid;
    copy_name(slot->name, name);
    slot->state = PROC_READY;
    slot->exit_code = 0;
    slot->critical = critical;
    slot->uid = 0;
    slot->gid = 0;
    slot->euid = 0;
    slot->egid = 0;
    slot->umask = 0022u;
    slot->nice = 0;
    slot->pending_signals = 0;
    slot->pml4_phys = 0;
    slot->brk_base = 0;
    slot->brk_current = 0;
    slot->mmap_next = 0x0000600000000000ULL;
    slot->start_ticks = interrupts_ticks();
    slot->cwd[0] = '/';
    slot->cwd[1] = '\0';

    serial_write("[PROC] Created process '");
    serial_write(slot->name);
    serial_write("' PID=");
    serial_write_dec((uint64_t)slot->pid);
    if (critical)
        serial_write(" [CRITICAL]");
    serial_write("\n");

    return slot->pid;
}

pid_t process_create(const char *name, bool critical)
{
    if (!process_initialized)
        return PID_INVALID;

    while (find_slot_by_pid(next_auto_pid) != NULL) {
        next_auto_pid++;
        if (next_auto_pid < 0)
            return PID_INVALID;
    }

    pid_t pid = next_auto_pid++;
    return process_create_with_pid(pid, name, critical);
}

struct process *process_get(pid_t pid)
{
    return find_slot_by_pid(pid);
}

pid_t process_current_pid(void)
{
    return current_pid;
}

void process_set_current(pid_t pid)
{
    struct process *proc = find_slot_by_pid(pid);
    if (!proc || proc->state == PROC_EXITED || proc->state == PROC_KILLED)
        return;

    struct process *prev = find_slot_by_pid(current_pid);
    if (prev && prev->state == PROC_RUNNING)
        prev->state = PROC_READY;

    proc->state = PROC_RUNNING;
    current_pid = pid;
}

bool process_is_alive(pid_t pid)
{
    struct process *proc = find_slot_by_pid(pid);
    if (!proc)
        return false;

    return proc->state == PROC_READY || proc->state == PROC_RUNNING;
}

void process_exit(pid_t pid, int exit_code)
{
    struct process *proc = find_slot_by_pid(pid);
    if (!proc)
        return;

    proc->state = PROC_EXITED;
    proc->exit_code = exit_code;

    serial_write("[PROC] Process exited: '");
    serial_write(proc->name);
    serial_write("' PID=");
    serial_write_dec((uint64_t)pid);
    serial_write("\n");

    if (proc->critical) {
        if (pid == PID_COMPOSITOR)
            process_panic("Critical process 'compositor' (PID 1) exited!", pid, exit_code);
        else
            process_panic("Critical process exited!", pid, exit_code);
    }

    if (cleanup_hook)
        cleanup_hook(pid);
}

void process_kill(pid_t pid, int reason)
{
    struct process *proc = find_slot_by_pid(pid);
    if (!proc)
        return;

    proc->state = PROC_KILLED;
    proc->exit_code = reason;

    serial_write("[PROC] Process killed: '");
    serial_write(proc->name);
    serial_write("' PID=");
    serial_write_dec((uint64_t)pid);
    serial_write("\n");

    if (proc->critical) {
        if (pid == PID_COMPOSITOR)
            process_panic("Critical process 'compositor' (PID 1) was killed!", pid, reason);
        else
            process_panic("Critical process was killed!", pid, reason);
    }

    if (cleanup_hook)
        cleanup_hook(pid);
}
