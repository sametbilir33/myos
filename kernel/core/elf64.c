#include <core/elf64.h>
#include <core/scheduler.h>
#include <core/syscall.h>
#include <memory/pmm.h>
#include <memory/vmm.h>
#include <memory/kheap.h>
#include <runtime/serial.h>

#define ELF_USER_LIMIT       0x0000800000000000ULL
#define ELF_USER_STACK_PAGES 4u
#define ELF_USER_STACK_BASE  0x00007FFFFFFFC000ULL
#define ELF_USER_STACK_TOP   0x00007FFFFFFFF000ULL

bool elf64_validate(const void *image, size_t size)
{
    if (!image || size < sizeof(Elf64_Ehdr))
        return false;

    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)image;

    if (eh->e_ident[0] != ELF_MAGIC0 ||
        eh->e_ident[1] != ELF_MAGIC1 ||
        eh->e_ident[2] != ELF_MAGIC2 ||
        eh->e_ident[3] != ELF_MAGIC3)
        return false;

    if (eh->e_ident[4] != ELFCLASS64 || eh->e_ident[5] != ELFDATA2LSB)
        return false;

    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN)
        return false;

    if (eh->e_machine != EM_X86_64)
        return false;

    if (eh->e_phoff == 0 || eh->e_phnum == 0 || eh->e_phentsize < sizeof(Elf64_Phdr))
        return false;

    uint64_t ph_table_size = (uint64_t)eh->e_phnum * (uint64_t)eh->e_phentsize;
    if (eh->e_phoff > size || ph_table_size > size - eh->e_phoff)
        return false;

    if (eh->e_entry == 0 || eh->e_entry >= ELF_USER_LIMIT)
        return false;

    return true;
}

bool elf64_load_into_address_space(
    const void *image,
    size_t size,
    uint64_t pml4_phys,
    uint64_t *out_entry,
    uint64_t *out_brk
)
{
    if (!elf64_validate(image, size) || pml4_phys == 0 || !out_entry || !out_brk)
        return false;

    const uint8_t *raw = (const uint8_t *)image;
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)image;
    uint64_t hhdm = pmm_hhdm_offset();
    uint64_t highest_end = 0;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(raw + eh->e_phoff + (uint64_t)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD)
            continue;

        if (ph->p_memsz == 0)
            continue;

        if (ph->p_filesz > ph->p_memsz)
            return false;

        if (ph->p_offset > size || ph->p_filesz > size - ph->p_offset)
            return false;

        if (ph->p_vaddr >= ELF_USER_LIMIT || ph->p_memsz > ELF_USER_LIMIT - ph->p_vaddr)
            return false;

        uint64_t seg_start = ph->p_vaddr & ~(VMM_PAGE_SIZE - 1);
        uint64_t seg_end = (ph->p_vaddr + ph->p_memsz + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);

        if (seg_end > highest_end)
            highest_end = seg_end;

        uint64_t map_flags = VMM_FLAG_PRESENT | VMM_FLAG_USER;
        if (ph->p_flags & PF_W)
            map_flags |= VMM_FLAG_WRITE;
        if (!(ph->p_flags & PF_X))
            map_flags |= VMM_FLAG_NX;

        for (uint64_t vaddr = seg_start; vaddr < seg_end; vaddr += VMM_PAGE_SIZE) {
            uint64_t phys = vmm_virt_to_phys(pml4_phys, vaddr);
            if (phys == 0) {
                phys = pmm_alloc_page();
                if (phys == 0)
                    return false;
                if (!vmm_map_page(pml4_phys, vaddr, phys, map_flags)) {
                    pmm_free_page(phys);
                    return false;
                }
            } else if (ph->p_flags & PF_W) {
                /* Upgrade permissions if adjacent segment shares this page and needs write. */
                vmm_map_page(pml4_phys, vaddr, phys, map_flags);
            }
        }

        /* Copy initialized file data into mapped physical pages. */
        const uint8_t *src = raw + ph->p_offset;
        uint64_t copied = 0;
        while (copied < ph->p_filesz) {
            uint64_t curr_vaddr = ph->p_vaddr + copied;
            uint64_t page_off = curr_vaddr & (VMM_PAGE_SIZE - 1);
            uint64_t chunk = VMM_PAGE_SIZE - page_off;
            if (chunk > ph->p_filesz - copied)
                chunk = ph->p_filesz - copied;

            uint64_t phys = vmm_virt_to_phys(pml4_phys, curr_vaddr & ~(VMM_PAGE_SIZE - 1));
            if (phys == 0)
                return false;

            uint8_t *dst = (uint8_t *)(uintptr_t)(phys + hhdm + page_off);
            for (uint64_t b = 0; b < chunk; b++)
                dst[b] = src[copied + b];

            copied += chunk;
        }
    }

    *out_entry = eh->e_entry;
    *out_brk = highest_end;
    return true;
}

struct elf_launch_args {
    pid_t pid;
    uint64_t pml4_phys;
    uint64_t entry_rip;
    uint64_t user_rsp;
};

static void elf_task_entry(void *arg)
{
    struct elf_launch_args *args = (struct elf_launch_args *)arg;
    pid_t pid = args->pid;
    uint64_t pml4 = args->pml4_phys;
    uint64_t rip = args->entry_rip;
    uint64_t rsp = args->user_rsp;
    kfree(args);

    process_set_current(pid);
    usermode_enter(rip, rsp, pml4);
}

pid_t elf64_spawn(const char *name, const void *image, size_t size)
{
    if (!elf64_validate(image, size)) {
        serial_write("[ELF64] Invalid ELF64 image\n");
        return PID_INVALID;
    }

    uint64_t pml4 = vmm_create_address_space();
    if (pml4 == 0)
        return PID_INVALID;

    uint64_t entry = 0;
    uint64_t brk = 0;
    if (!elf64_load_into_address_space(image, size, pml4, &entry, &brk)) {
        serial_write("[ELF64] Failed to load ELF64 segments\n");
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    /* Map 16 KiB Ring 3 user stack. */
    for (uint64_t i = 0; i < ELF_USER_STACK_PAGES; i++) {
        uint64_t stack_phys = pmm_alloc_page();
        if (stack_phys == 0 ||
            !vmm_map_page(pml4,
                          ELF_USER_STACK_BASE + i * VMM_PAGE_SIZE,
                          stack_phys,
                          VMM_FLAG_PRESENT | VMM_FLAG_USER | VMM_FLAG_WRITE)) {
            if (stack_phys)
                pmm_free_page(stack_phys);
            vmm_destroy_address_space(pml4);
            return PID_INVALID;
        }
    }

    pid_t pid = process_create(name, false);
    if (pid == PID_INVALID) {
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    struct process *proc = process_get(pid);
    if (proc) {
        proc->pml4_phys = pml4;
        proc->brk_base = brk;
        proc->brk_current = brk;
    }

    struct elf_launch_args *args = (struct elf_launch_args *)kmalloc(sizeof(*args));
    if (!args) {
        process_kill(pid, -1);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    args->pid = pid;
    args->pml4_phys = pml4;
    args->entry_rip = entry;
    args->user_rsp = ELF_USER_STACK_TOP;

    if (scheduler_spawn(name, pid, elf_task_entry, args, SCHED_ANY_CPU) < 0) {
        kfree(args);
        process_kill(pid, -1);
        vmm_destroy_address_space(pml4);
        return PID_INVALID;
    }

    serial_write("[ELF64] Spawned '");
    serial_write(name ? name : "elf");
    serial_write("' PID=");
    serial_write_dec((uint64_t)pid);
    serial_write(" entry=");
    serial_write_hex(entry);
    serial_write("\n");

    return pid;
}
