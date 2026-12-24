#ifndef MYOS_PMM_H
#define MYOS_PMM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <boot/limine.h>

#define PMM_PAGE_SIZE 4096ULL

bool pmm_init(struct limine_memmap_response *memmap, uint64_t hhdm_offset);
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_pages(size_t count);
void pmm_free_page(uint64_t phys);
void pmm_free_pages(uint64_t phys, size_t count);

uint64_t pmm_total_bytes(void);
uint64_t pmm_free_bytes(void);
uint64_t pmm_used_bytes(void);
uint64_t pmm_hhdm_offset(void);
bool pmm_is_initialized(void);

#endif
