#ifndef MYOS_VMM_H
#define MYOS_VMM_H

#include <stdbool.h>
#include <stdint.h>

#define VMM_PAGE_SIZE 4096ULL

#define VMM_FLAG_PRESENT (1ULL << 0)
#define VMM_FLAG_WRITE   (1ULL << 1)
#define VMM_FLAG_USER    (1ULL << 2)
#define VMM_FLAG_HUGE    (1ULL << 7)
#define VMM_FLAG_NX      (1ULL << 63)

#define VMM_ADDR_MASK    0x000FFFFFFFFFF000ULL

bool vmm_init(uint64_t hhdm_offset);
uint64_t vmm_kernel_pml4(void);

uint64_t vmm_create_address_space(void);
void vmm_destroy_address_space(uint64_t pml4_phys);
void vmm_switch_address_space(uint64_t pml4_phys);

bool vmm_map_page(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_unmap_page(uint64_t pml4_phys, uint64_t virt);
uint64_t vmm_virt_to_phys(uint64_t pml4_phys, uint64_t virt);

#endif
