#include <memory/vmm.h>
#include <memory/pmm.h>
#include <core/spinlock.h>
#include <runtime/serial.h>

static uint64_t kernel_pml4_phys;
static uint64_t vmm_hhdm;
static bool vmm_ready;
static spinlock_t vmm_lock = SPINLOCK_INIT;

static inline uint64_t read_cr3(void)
{
    uint64_t val;
    __asm__ volatile("mov %%cr3, %0" : "=r"(val));
    return val;
}

static inline void write_cr3(uint64_t val)
{
    __asm__ volatile("mov %0, %%cr3" :: "r"(val) : "memory");
}

static inline void invlpg(uint64_t virt)
{
    __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
}

static inline uint64_t *phys_to_table(uint64_t phys)
{
    return (uint64_t *)(uintptr_t)(phys + vmm_hhdm);
}

static uint64_t *get_or_alloc_next_table(uint64_t *table, uint64_t index, bool user)
{
    uint64_t entry = table[index];
    if (entry & VMM_FLAG_PRESENT) {
        if (user && !(entry & VMM_FLAG_USER))
            table[index] = entry | VMM_FLAG_USER;
        return phys_to_table(entry & VMM_ADDR_MASK);
    }

    uint64_t next_phys = pmm_alloc_page();
    if (next_phys == 0)
        return NULL;

    uint64_t flags = VMM_FLAG_PRESENT | VMM_FLAG_WRITE;
    if (user)
        flags |= VMM_FLAG_USER;

    table[index] = next_phys | flags;
    return phys_to_table(next_phys);
}

bool vmm_init(uint64_t hhdm_offset)
{
    if (vmm_ready)
        return true;

    if (!pmm_is_initialized()) {
        serial_write("[VMM] PMM must be initialized before VMM\n");
        return false;
    }

    vmm_hhdm = hhdm_offset;
    kernel_pml4_phys = read_cr3() & VMM_ADDR_MASK;
    vmm_ready = (kernel_pml4_phys != 0);

    if (vmm_ready) {
        serial_write("[VMM] Initialized, kernel PML4: ");
        serial_write_hex(kernel_pml4_phys);
        serial_write("\n");
    }

    return vmm_ready;
}

uint64_t vmm_kernel_pml4(void)
{
    return kernel_pml4_phys;
}

uint64_t vmm_create_address_space(void)
{
    if (!vmm_ready)
        return 0;

    uint64_t new_pml4_phys = pmm_alloc_page();
    if (new_pml4_phys == 0)
        return 0;

    uint64_t *new_pml4 = phys_to_table(new_pml4_phys);
    const uint64_t *k_pml4 = phys_to_table(kernel_pml4_phys);

    /* Lower half (0..255): isolated user space (zeroed by pmm_alloc_page). */
    /* Upper half (256..511): shared kernel & HHDM mappings. */
    for (uint64_t i = 256; i < 512; i++)
        new_pml4[i] = k_pml4[i];

    return new_pml4_phys;
}

static void free_table_recursive(uint64_t table_phys, int level)
{
    if (table_phys == 0)
        return;

    if (level > 1) {
        uint64_t *table = phys_to_table(table_phys);
        for (uint64_t i = 0; i < 512; i++) {
            uint64_t entry = table[i];
            if ((entry & VMM_FLAG_PRESENT) && !(entry & VMM_FLAG_HUGE))
                free_table_recursive(entry & VMM_ADDR_MASK, level - 1);
        }
    }

    pmm_free_page(table_phys);
}

void vmm_destroy_address_space(uint64_t pml4_phys)
{
    if (!vmm_ready || pml4_phys == 0 || pml4_phys == kernel_pml4_phys)
        return;

    if ((read_cr3() & VMM_ADDR_MASK) == pml4_phys)
        write_cr3(kernel_pml4_phys);

    uint64_t *pml4 = phys_to_table(pml4_phys);
    for (uint64_t i = 0; i < 256; i++) {
        uint64_t entry = pml4[i];
        if (entry & VMM_FLAG_PRESENT)
            free_table_recursive(entry & VMM_ADDR_MASK, 3);
    }

    pmm_free_page(pml4_phys);
}

void vmm_switch_address_space(uint64_t pml4_phys)
{
    if (!vmm_ready || pml4_phys == 0)
        return;

    if ((read_cr3() & VMM_ADDR_MASK) != (pml4_phys & VMM_ADDR_MASK))
        write_cr3(pml4_phys & VMM_ADDR_MASK);
}

bool vmm_map_page(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags)
{
    if (!vmm_ready || pml4_phys == 0)
        return false;

    uint64_t pml4_idx = (virt >> 39) & 0x1FFu;
    uint64_t pdpt_idx = (virt >> 30) & 0x1FFu;
    uint64_t pd_idx   = (virt >> 21) & 0x1FFu;
    uint64_t pt_idx   = (virt >> 12) & 0x1FFu;

    bool is_user = (flags & VMM_FLAG_USER) != 0;

    uint64_t irq_flags = spinlock_acquire_irqsave(&vmm_lock);

    uint64_t *pml4 = phys_to_table(pml4_phys);
    uint64_t *pdpt = get_or_alloc_next_table(pml4, pml4_idx, is_user);
    if (!pdpt) {
        spinlock_release_irqrestore(&vmm_lock, irq_flags);
        return false;
    }

    uint64_t *pd = get_or_alloc_next_table(pdpt, pdpt_idx, is_user);
    if (!pd) {
        spinlock_release_irqrestore(&vmm_lock, irq_flags);
        return false;
    }

    uint64_t *pt = get_or_alloc_next_table(pd, pd_idx, is_user);
    if (!pt) {
        spinlock_release_irqrestore(&vmm_lock, irq_flags);
        return false;
    }

    pt[pt_idx] = (phys & VMM_ADDR_MASK) | flags | VMM_FLAG_PRESENT;

    if ((read_cr3() & VMM_ADDR_MASK) == (pml4_phys & VMM_ADDR_MASK))
        invlpg(virt);

    spinlock_release_irqrestore(&vmm_lock, irq_flags);
    return true;
}

void vmm_unmap_page(uint64_t pml4_phys, uint64_t virt)
{
    if (!vmm_ready || pml4_phys == 0)
        return;

    uint64_t pml4_idx = (virt >> 39) & 0x1FFu;
    uint64_t pdpt_idx = (virt >> 30) & 0x1FFu;
    uint64_t pd_idx   = (virt >> 21) & 0x1FFu;
    uint64_t pt_idx   = (virt >> 12) & 0x1FFu;

    uint64_t irq_flags = spinlock_acquire_irqsave(&vmm_lock);

    uint64_t *pml4 = phys_to_table(pml4_phys);
    if (!(pml4[pml4_idx] & VMM_FLAG_PRESENT))
        goto out;

    uint64_t *pdpt = phys_to_table(pml4[pml4_idx] & VMM_ADDR_MASK);
    if (!(pdpt[pdpt_idx] & VMM_FLAG_PRESENT) || (pdpt[pdpt_idx] & VMM_FLAG_HUGE))
        goto out;

    uint64_t *pd = phys_to_table(pdpt[pdpt_idx] & VMM_ADDR_MASK);
    if (!(pd[pd_idx] & VMM_FLAG_PRESENT) || (pd[pd_idx] & VMM_FLAG_HUGE))
        goto out;

    uint64_t *pt = phys_to_table(pd[pd_idx] & VMM_ADDR_MASK);
    pt[pt_idx] = 0;

    if ((read_cr3() & VMM_ADDR_MASK) == (pml4_phys & VMM_ADDR_MASK))
        invlpg(virt);

out:
    spinlock_release_irqrestore(&vmm_lock, irq_flags);
}

uint64_t vmm_virt_to_phys(uint64_t pml4_phys, uint64_t virt)
{
    if (!vmm_ready || pml4_phys == 0)
        return 0;

    uint64_t pml4_idx = (virt >> 39) & 0x1FFu;
    uint64_t pdpt_idx = (virt >> 30) & 0x1FFu;
    uint64_t pd_idx   = (virt >> 21) & 0x1FFu;
    uint64_t pt_idx   = (virt >> 12) & 0x1FFu;

    uint64_t *pml4 = phys_to_table(pml4_phys);
    if (!(pml4[pml4_idx] & VMM_FLAG_PRESENT))
        return 0;

    uint64_t *pdpt = phys_to_table(pml4[pml4_idx] & VMM_ADDR_MASK);
    if (!(pdpt[pdpt_idx] & VMM_FLAG_PRESENT))
        return 0;
    if (pdpt[pdpt_idx] & VMM_FLAG_HUGE)
        return (pdpt[pdpt_idx] & VMM_ADDR_MASK) + (virt & 0x3FFFFFFFULL);

    uint64_t *pd = phys_to_table(pdpt[pdpt_idx] & VMM_ADDR_MASK);
    if (!(pd[pd_idx] & VMM_FLAG_PRESENT))
        return 0;
    if (pd[pd_idx] & VMM_FLAG_HUGE)
        return (pd[pd_idx] & VMM_ADDR_MASK) + (virt & 0x1FFFFFULL);

    uint64_t *pt = phys_to_table(pd[pd_idx] & VMM_ADDR_MASK);
    if (!(pt[pt_idx] & VMM_FLAG_PRESENT))
        return 0;

    return (pt[pt_idx] & VMM_ADDR_MASK) + (virt & 0xFFFULL);
}
