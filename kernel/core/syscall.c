#include <core/syscall.h>
#include <core/process.h>
#include <core/scheduler.h>
#include <core/elf64.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/interrupts.h>
#include <arch/x86_64/smp.h>
#include <gui/compositor.h>
#include <memory/pmm.h>
#include <memory/vmm.h>
#include <memory/kheap.h>
#include <runtime/serial.h>

#define IA32_EFER_MSR           0xC0000080u
#define IA32_STAR_MSR           0xC0000081u
#define IA32_LSTAR_MSR          0xC0000082u
#define IA32_FMASK_MSR          0xC0000084u
#define IA32_KERNEL_GS_BASE_MSR 0xC0000102u

#define USER_CODE_VADDR  0x0000000000400000ULL
#define USER_STACK_VADDR 0x00007FFFFFFFE000ULL
#define USER_STACK_TOP   0x00007FFFFFFFF000ULL
#define USER_ADDR_LIMIT  0x0000800000000000ULL

#define FD_STDIN  0
#define FD_STDOUT 1
#define FD_STDERR 2
#define FD_NULL   3
#define FD_ZERO   4

struct cpu_syscall_gs {
    uint64_t kernel_rsp;
    uint64_t user_rsp;
} __attribute__((packed));

static struct cpu_syscall_gs cpu_gs_data[SMP_MAX_CPUS];
static uint8_t cpu_syscall_stacks[SMP_MAX_CPUS][8192] __attribute__((aligned(16)));

static inline uint64_t rdmsr_sys(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr_sys(uint32_t msr, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

static inline void outb_sys(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb_sys(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outw_sys(uint16_t port, uint16_t val)
{
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

static bool str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *b) {
        if (*a != *b)
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

static void str_copy_safe(char *dst, const char *src, size_t max_len)
{
    size_t i = 0;
    if (src && max_len > 0) {
        while (i < max_len - 1 && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    if (max_len > 0)
        dst[i] = '\0';
}

static uint64_t sys_brk_impl(struct process *proc, uint64_t new_brk)
{
    if (!proc || proc->pml4_phys == 0)
        return (uint64_t)-1;

    if (new_brk == 0 || new_brk == proc->brk_current)
        return proc->brk_current;

    if (new_brk < proc->brk_base || new_brk >= USER_ADDR_LIMIT)
        return proc->brk_current;

    uint64_t old_page_end = (proc->brk_current + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
    uint64_t new_page_end = (new_brk + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);

    if (new_page_end > old_page_end) {
        for (uint64_t v = old_page_end; v < new_page_end; v += VMM_PAGE_SIZE) {
            uint64_t phys = pmm_alloc_page();
            if (phys == 0 ||
                !vmm_map_page(proc->pml4_phys, v, phys, VMM_FLAG_PRESENT | VMM_FLAG_USER | VMM_FLAG_WRITE)) {
                if (phys)
                    pmm_free_page(phys);
                return proc->brk_current;
            }
        }
    } else if (new_page_end < old_page_end) {
        for (uint64_t v = new_page_end; v < old_page_end; v += VMM_PAGE_SIZE) {
            uint64_t phys = vmm_virt_to_phys(proc->pml4_phys, v);
            vmm_unmap_page(proc->pml4_phys, v);
            if (phys != 0)
                pmm_free_page(phys);
        }
    }

    proc->brk_current = new_brk;
    return proc->brk_current;
}

static uint64_t sys_mmap_impl(struct process *proc, uint64_t addr, uint64_t length, uint64_t prot)
{
    if (!proc || proc->pml4_phys == 0 || length == 0)
        return (uint64_t)-1;

    uint64_t pages = (length + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    uint64_t base = (addr != 0 && (addr & 0xFFFULL) == 0 && addr < USER_ADDR_LIMIT)
                        ? addr
                        : proc->mmap_next;

    if (base + pages * VMM_PAGE_SIZE >= USER_ADDR_LIMIT)
        return (uint64_t)-1;

    uint64_t flags = VMM_FLAG_PRESENT | VMM_FLAG_USER;
    if (prot & 2ULL) /* PROT_WRITE */
        flags |= VMM_FLAG_WRITE;
    if (!(prot & 4ULL)) /* !PROT_EXEC */
        flags |= VMM_FLAG_NX;

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t phys = pmm_alloc_page();
        if (phys == 0 || !vmm_map_page(proc->pml4_phys, base + i * VMM_PAGE_SIZE, phys, flags)) {
            if (phys)
                pmm_free_page(phys);
            return (uint64_t)-1;
        }
    }

    if (base == proc->mmap_next)
        proc->mmap_next += pages * VMM_PAGE_SIZE;

    return base;
}

static uint64_t sys_munmap_impl(struct process *proc, uint64_t addr, uint64_t length)
{
    if (!proc || proc->pml4_phys == 0 || (addr & 0xFFFULL) != 0 || length == 0)
        return (uint64_t)-1;

    uint64_t pages = (length + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t v = addr + i * VMM_PAGE_SIZE;
        uint64_t phys = vmm_virt_to_phys(proc->pml4_phys, v);
        vmm_unmap_page(proc->pml4_phys, v);
        if (phys != 0)
            pmm_free_page(phys);
    }

    return 0;
}

__attribute__((used))
static uint64_t syscall_dispatch(
    uint64_t num,
    uint64_t arg1,
    uint64_t arg2,
    uint64_t arg3,
    uint64_t arg4
)
{
    pid_t pid = process_current_pid();
    struct process *proc = process_get(pid);

    switch (num) {
    case SYS_EXIT:
        vmm_switch_address_space(vmm_kernel_pml4());
        process_exit(pid, (int)arg1);
        for (;;) {
            scheduler_yield();
            __asm__ volatile("sti\n\thlt" ::: "memory");
        }

    case SYS_WRITE: {
        int fd = (int)arg1;
        const char *buf = (const char *)(uintptr_t)arg2;
        size_t len = (size_t)arg3;
        if (fd == FD_NULL)
            return len;
        if ((fd != FD_STDOUT && fd != FD_STDERR) || !buf || len > 4096)
            return (uint64_t)-1;
        for (size_t i = 0; i < len; i++) {
            char tmp[2] = { buf[i], '\0' };
            serial_write(tmp);
        }
        return len;
    }

    case SYS_READ: {
        int fd = (int)arg1;
        uint8_t *buf = (uint8_t *)(uintptr_t)arg2;
        size_t len = (size_t)arg3;
        if (!buf || len > 4096)
            return (uint64_t)-1;
        if (fd == FD_NULL)
            return 0;
        if (fd == FD_ZERO) {
            for (size_t i = 0; i < len; i++)
                buf[i] = 0;
            return len;
        }
        return 0;
    }

    case SYS_OPEN: {
        const char *path = (const char *)(uintptr_t)arg1;
        if (!path)
            return (uint64_t)-1;
        if (str_eq(path, "/dev/null"))
            return FD_NULL;
        if (str_eq(path, "/dev/zero"))
            return FD_ZERO;
        if (str_eq(path, "/dev/serial") || str_eq(path, "/dev/tty"))
            return FD_STDOUT;
        return (uint64_t)-1;
    }

    case SYS_CLOSE:
        return ((int)arg1 >= 0 && (int)arg1 <= FD_ZERO) ? 0 : (uint64_t)-1;

    case SYS_GETPID:
        return (uint64_t)pid;

    case SYS_GETPPID:
        return proc ? (uint64_t)proc->ppid : 0;

    case SYS_YIELD:
        scheduler_yield();
        return 0;

    case SYS_SLEEP_MS: {
        uint64_t ms = arg1;
        uint64_t wait_ticks = (ms + 9ULL) / 10ULL; /* PIT = 100 Hz (10ms/tick) */
        uint64_t start = interrupts_ticks();
        while (interrupts_ticks() - start < wait_ticks) {
            scheduler_yield();
            __asm__ volatile("sti\n\thlt" ::: "memory");
        }
        return 0;
    }

    case SYS_BRK:
        return sys_brk_impl(proc, arg1);

    case SYS_MMAP:
        return sys_mmap_impl(proc, arg1, arg2, arg3);

    case SYS_MUNMAP:
        return sys_munmap_impl(proc, arg1, arg2);

    case SYS_KILL: {
        pid_t target = (pid_t)arg1;
        int sig = (int)arg2;
        struct process *tproc = process_get(target);
        if (!tproc)
            return (uint64_t)-1;
        if (sig == 9 || sig == 15) {
            process_kill(target, sig);
        } else if (sig > 0 && sig < 32) {
            tproc->pending_signals |= (1u << (uint32_t)sig);
        }
        return 0;
    }

    case SYS_WAITPID: {
        pid_t target = (pid_t)arg1;
        int *status_out = (int *)(uintptr_t)arg2;
        struct process *child = process_get(target);
        if (!child)
            return (uint64_t)-1;
        while (process_is_alive(target)) {
            scheduler_yield();
            __asm__ volatile("sti\n\thlt" ::: "memory");
        }
        if (status_out)
            *status_out = child->exit_code;
        return (uint64_t)target;
    }

    case SYS_GETUID:
        return proc ? proc->uid : 0;

    case SYS_SETUID:
        if (!proc || proc->euid != 0)
            return (uint64_t)-1;
        proc->uid = (uint32_t)arg1;
        proc->euid = (uint32_t)arg1;
        return 0;

    case SYS_GETGID:
        return proc ? proc->gid : 0;

    case SYS_SETGID:
        if (!proc || proc->euid != 0)
            return (uint64_t)-1;
        proc->gid = (uint32_t)arg1;
        proc->egid = (uint32_t)arg1;
        return 0;

    case SYS_GETEUID:
        return proc ? proc->euid : 0;

    case SYS_GETEGID:
        return proc ? proc->egid : 0;

    case SYS_UNAME: {
        struct myos_utsname *u = (struct myos_utsname *)(uintptr_t)arg1;
        if (!u)
            return (uint64_t)-1;
        str_copy_safe(u->sysname, "MyOS", sizeof(u->sysname));
        str_copy_safe(u->nodename, "myos-node", sizeof(u->nodename));
        str_copy_safe(u->release, "0.1.0", sizeof(u->release));
        str_copy_safe(u->version, "SMP-VMM-ELF64", sizeof(u->version));
        str_copy_safe(u->machine, "x86_64", sizeof(u->machine));
        return 0;
    }

    case SYS_UPTIME:
        return interrupts_ticks() * 10ULL;

    case SYS_GETTIMEOFDAY: {
        struct myos_timeval *tv = (struct myos_timeval *)(uintptr_t)arg1;
        if (!tv)
            return (uint64_t)-1;
        uint64_t ms = interrupts_ticks() * 10ULL;
        tv->tv_sec = ms / 1000ULL;
        tv->tv_usec = (ms % 1000ULL) * 1000ULL;
        return 0;
    }

    case SYS_GETCWD: {
        char *buf = (char *)(uintptr_t)arg1;
        size_t size = (size_t)arg2;
        if (!proc || !buf || size == 0)
            return (uint64_t)-1;
        str_copy_safe(buf, proc->cwd, size);
        return (uint64_t)(uintptr_t)buf;
    }

    case SYS_CHDIR: {
        const char *path = (const char *)(uintptr_t)arg1;
        if (!proc || !path || path[0] != '/')
            return (uint64_t)-1;
        str_copy_safe(proc->cwd, path, sizeof(proc->cwd));
        return 0;
    }

    case SYS_UMASK: {
        if (!proc)
            return (uint64_t)-1;
        uint32_t old = proc->umask;
        proc->umask = (uint32_t)(arg1 & 0777u);
        return old;
    }

    case SYS_SYSINFO: {
        struct myos_sysinfo *info = (struct myos_sysinfo *)(uintptr_t)arg1;
        if (!info)
            return (uint64_t)-1;
        info->total_ram_bytes = pmm_total_bytes();
        info->free_ram_bytes = pmm_free_bytes();
        info->heap_used_bytes = kheap_used_bytes();
        info->cpu_count = smp_cpu_count();
        info->online_cpus = smp_online_count();
        info->active_tasks = scheduler_active_task_count();
        info->uptime_ms = interrupts_ticks() * 10ULL;
        return 0;
    }

    case SYS_GETCPU:
        return (uint64_t)smp_current_cpu_index();

    case SYS_NICE:
        if (!proc)
            return (uint64_t)-1;
        proc->nice += (int64_t)arg1;
        if (proc->nice < -20) proc->nice = -20;
        if (proc->nice > 19) proc->nice = 19;
        return (uint64_t)proc->nice;

    case SYS_SIGPENDING:
        return proc ? (uint64_t)proc->pending_signals : 0;

    case SYS_SPAWN_ELF: {
        const char *name = (const char *)(uintptr_t)arg1;
        const void *img = (const void *)(uintptr_t)arg2;
        size_t sz = (size_t)arg3;
        pid_t child = elf64_spawn(name ? name : "user_elf", img, sz);
        return (uint64_t)child;
    }

    case SYS_GUI_WIN_CREATE: {
        int x = (int)arg1;
        int y = (int)arg2;
        int w = (int)(arg3 & 0xFFFFu);
        int h = (int)((arg3 >> 16) & 0xFFFFu);
        const char *title = (const char *)(uintptr_t)arg4;
        struct comp_window *win = compositor_create_window(pid, x, y, w, h, title);
        if (!win)
            return 0;
        compositor_render_region(x, y, w, h);
        return win->id;
    }

    case SYS_GUI_WIN_DESTROY: {
        uint32_t win_id = (uint32_t)arg1;
        struct comp_window *win = compositor_get_window(win_id);
        if (!win || (win->owner_pid != pid && pid != PID_KERNEL))
            return (uint64_t)-1;
        compositor_destroy_window(win_id);
        return 0;
    }

    case SYS_GUI_WIN_MOVE: {
        uint32_t win_id = (uint32_t)arg1;
        struct comp_window *win = compositor_get_window(win_id);
        if (!win || (win->owner_pid != pid && pid != PID_KERNEL))
            return (uint64_t)-1;
        compositor_move_window(win_id, (int)arg2, (int)arg3);
        return 0;
    }

    case SYS_REBOOT:
        serial_write("[SYSCALL] Reboot requested\n");
        for (int i = 0; i < 100000; i++) {
            if ((inb_sys(0x64) & 0x02) == 0)
                break;
        }
        outb_sys(0x64, 0xFE);
        for (;;)
            __asm__ volatile("hlt");

    case SYS_SHUTDOWN:
        serial_write("[SYSCALL] Shutdown requested\n");
        outw_sys(0x604, 0x2000);
        outw_sys(0xB004, 0x2000);
        for (;;)
            __asm__ volatile("hlt");

    default:
        return (uint64_t)-1;
    }
}

__attribute__((naked))
static void syscall_entry(void)
{
    __asm__ volatile(
        "swapgs\n\t"
        "movq %%rsp, %%gs:8\n\t"
        "movq %%gs:0, %%rsp\n\t"
        "pushq %%gs:8\n\t"
        "pushq %%rcx\n\t"
        "pushq %%r11\n\t"
        "pushq %%rbx\n\t"
        "pushq %%rbp\n\t"
        "pushq %%r12\n\t"
        "pushq %%r13\n\t"
        "pushq %%r14\n\t"
        "pushq %%r15\n\t"
        /* System V ABI: rdi=num(rax), rsi=arg1(rdi), rdx=arg2(rsi), rcx=arg3(rdx), r8=arg4(r10) */
        "movq %%r10, %%r8\n\t"
        "movq %%rdx, %%rcx\n\t"
        "movq %%rsi, %%rdx\n\t"
        "movq %%rdi, %%rsi\n\t"
        "movq %%rax, %%rdi\n\t"
        "callq syscall_dispatch\n\t"
        "popq %%r15\n\t"
        "popq %%r14\n\t"
        "popq %%r13\n\t"
        "popq %%r12\n\t"
        "popq %%rbp\n\t"
        "popq %%rbx\n\t"
        "popq %%r11\n\t"
        "popq %%rcx\n\t"
        "popq %%rsp\n\t"
        "swapgs\n\t"
        "sysretq\n\t"
        ::: "memory"
    );
}

void syscall_init_cpu(uint32_t cpu_index)
{
    if (cpu_index >= SMP_MAX_CPUS)
        return;

    cpu_gs_data[cpu_index].kernel_rsp = (uint64_t)(uintptr_t)&cpu_syscall_stacks[cpu_index][8192];
    cpu_gs_data[cpu_index].user_rsp = 0;

    wrmsr_sys(IA32_KERNEL_GS_BASE_MSR, (uint64_t)(uintptr_t)&cpu_gs_data[cpu_index]);

    /* Enable SCE (System Call Extensions) in IA32_EFER. */
    uint64_t efer = rdmsr_sys(IA32_EFER_MSR);
    efer |= 1ULL;
    wrmsr_sys(IA32_EFER_MSR, efer);

    /* STAR: [47:32] = Kernel CS (0x08), [63:48] = User base (0x10 -> SS=0x1B, CS=0x23). */
    uint64_t star = ((uint64_t)0x0010u << 48) | ((uint64_t)GDT_KERNEL_CS << 32);
    wrmsr_sys(IA32_STAR_MSR, star);

    wrmsr_sys(IA32_LSTAR_MSR, (uint64_t)(uintptr_t)syscall_entry);

    /* Clear IF (bit 9) on syscall entry. */
    wrmsr_sys(IA32_FMASK_MSR, 0x200ULL);

    if (cpu_index == 0)
        serial_write("[SYSCALL] 36 Unix-like syscalls initialized\n");
}

void usermode_enter(uint64_t entry_rip, uint64_t user_rsp, uint64_t pml4_phys)
{
    if (pml4_phys != 0)
        vmm_switch_address_space(pml4_phys);

    __asm__ volatile(
        "cli\n\t"
        "movw $0x1B, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "pushq $0x1B\n\t"
        "pushq %0\n\t"
        "pushq $0x202\n\t"
        "pushq $0x23\n\t"
        "pushq %1\n\t"
        "iretq\n\t"
        :: "r"(user_rsp), "r"(entry_rip)
        : "rax", "memory"
    );
}

struct usermode_launch_args {
    pid_t pid;
    uint64_t pml4_phys;
    uint64_t entry_rip;
    uint64_t user_rsp;
};

static void usermode_task_entry(void *arg)
{
    struct usermode_launch_args *args = (struct usermode_launch_args *)arg;
    pid_t pid = args->pid;
    uint64_t pml4 = args->pml4_phys;
    uint64_t rip = args->entry_rip;
    uint64_t rsp = args->user_rsp;
    kfree(args);

    process_set_current(pid);
    usermode_enter(rip, rsp, pml4);
}

pid_t usermode_spawn(const char *name, const void *code, size_t code_size)
{
    if (!code || code_size == 0 || code_size > VMM_PAGE_SIZE)
        return PID_INVALID;

    uint64_t pml4 = vmm_create_address_space();
    if (pml4 == 0)
        return PID_INVALID;

    uint64_t code_phys = pmm_alloc_page();
    uint64_t stack_phys = pmm_alloc_page();
    if (code_phys == 0 || stack_phys == 0) {
        if (code_phys) pmm_free_page(code_phys);
        if (stack_phys) pmm_free_page(stack_phys);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    uint8_t *code_virt = (uint8_t *)(uintptr_t)(code_phys + pmm_hhdm_offset());
    const uint8_t *src = (const uint8_t *)code;
    for (size_t i = 0; i < code_size; i++)
        code_virt[i] = src[i];

    if (!vmm_map_page(pml4, USER_CODE_VADDR, code_phys, VMM_FLAG_PRESENT | VMM_FLAG_USER) ||
        !vmm_map_page(pml4, USER_STACK_VADDR, stack_phys, VMM_FLAG_PRESENT | VMM_FLAG_USER | VMM_FLAG_WRITE)) {
        pmm_free_page(code_phys);
        pmm_free_page(stack_phys);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    pid_t pid = process_create(name, false);
    if (pid == PID_INVALID) {
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    struct usermode_launch_args *args = (struct usermode_launch_args *)kmalloc(sizeof(*args));
    if (!args) {
        process_kill(pid, -1);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    args->pid = pid;
    args->pml4_phys = pml4;
    args->entry_rip = USER_CODE_VADDR;
    args->user_rsp = USER_STACK_TOP;

    if (scheduler_spawn(name, pid, usermode_task_entry, args, SCHED_ANY_CPU) < 0) {
        kfree(args);
        process_kill(pid, -1);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    return pid;
}
