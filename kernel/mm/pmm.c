#include <memory/pmm.h>
#include <core/spinlock.h>
#include <runtime/serial.h>

static uint8_t *bitmap;
static uint64_t total_pages;
static uint64_t used_pages;
static uint64_t usable_pages;
static uint64_t bitmap_size_bytes;
static uint64_t hhdm_base;
static bool pmm_ready;
static spinlock_t pmm_lock = SPINLOCK_INIT;

static inline void bitmap_set(uint64_t page)
{
    bitmap[page / 8] |= (uint8_t)(1u << (page % 8));
}

static inline void bitmap_clear(uint64_t page)
{
    bitmap[page / 8] &= (uint8_t)~(1u << (page % 8));
}

static inline bool bitmap_test(uint64_t page)
{
    return (bitmap[page / 8] & (uint8_t)(1u << (page % 8))) != 0;
}

static void zero_physical_pages(uint64_t phys, size_t count)
{
    volatile uint64_t *ptr = (volatile uint64_t *)(uintptr_t)(phys + hhdm_base);
    size_t qwords = (count * PMM_PAGE_SIZE) / sizeof(uint64_t);
    for (size_t i = 0; i < qwords; i++)
        ptr[i] = 0;
}

bool pmm_init(struct limine_memmap_response *memmap, uint64_t hhdm_offset)
{
    if (pmm_ready)
        return true;

    if (!memmap || !memmap->entries || memmap->entry_count == 0) {
        serial_write("[PMM] Memory map missing\n");
        return false;
    }

    hhdm_base = hhdm_offset;

    uint64_t highest_addr = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE)
            continue;

        uint64_t end = entry->base + entry->length;
        if (end > highest_addr)
            highest_addr = end;
    }

    if (highest_addr <= 0x100000ULL) {
        serial_write("[PMM] No usable physical memory above 1 MiB\n");
        return false;
    }

    total_pages = highest_addr / PMM_PAGE_SIZE;
    bitmap_size_bytes = (total_pages + 7) / 8;
    uint64_t bitmap_pages = (bitmap_size_bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    uint64_t bitmap_alloc_bytes = bitmap_pages * PMM_PAGE_SIZE;

    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE)
            continue;

        uint64_t base = entry->base;
        uint64_t end = entry->base + entry->length;
        if (base < 0x100000ULL)
            base = 0x100000ULL;

        base = (base + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
        end &= ~(PMM_PAGE_SIZE - 1);

        if (end > base && (end - base) >= bitmap_alloc_bytes) {
            bitmap_phys = base;
            break;
        }
    }

    if (bitmap_phys == 0) {
        serial_write("[PMM] Failed to place page bitmap\n");
        return false;
    }

    bitmap = (uint8_t *)(uintptr_t)(bitmap_phys + hhdm_base);

    /* Mark all pages as used initially. */
    for (uint64_t i = 0; i < bitmap_size_bytes; i++)
        bitmap[i] = 0xFF;

    used_pages = total_pages;
    usable_pages = 0;

    /* Free usable RAM regions above 1 MiB. */
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE)
            continue;

        uint64_t base = entry->base;
        uint64_t end = entry->base + entry->length;
        if (base < 0x100000ULL)
            base = 0x100000ULL;

        base = (base + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
        end &= ~(PMM_PAGE_SIZE - 1);

        if (end <= base)
            continue;

        uint64_t first_page = base / PMM_PAGE_SIZE;
        uint64_t last_page = end / PMM_PAGE_SIZE;
        if (last_page > total_pages)
            last_page = total_pages;

        for (uint64_t p = first_page; p < last_page; p++) {
            if (bitmap_test(p)) {
                bitmap_clear(p);
                used_pages--;
                usable_pages++;
            }
        }
    }

    /* Reserve the bitmap's own physical pages. */
    uint64_t bmp_first = bitmap_phys / PMM_PAGE_SIZE;
    for (uint64_t i = 0; i < bitmap_pages; i++) {
        if (!bitmap_test(bmp_first + i)) {
            bitmap_set(bmp_first + i);
            used_pages++;
        }
    }

    pmm_ready = true;

    serial_write("[PMM] Initialized: ");
    serial_write_dec((usable_pages * PMM_PAGE_SIZE) / (1024 * 1024));
    serial_write(" MiB usable RAM (");
    serial_write_dec(pmm_free_bytes() / (1024 * 1024));
    serial_write(" MiB free)\n");

    return true;
}

uint64_t pmm_alloc_pages(size_t count)
{
    if (!pmm_ready || count == 0 || count > total_pages)
        return 0;

    uint64_t flags = spinlock_acquire_irqsave(&pmm_lock);

    uint64_t run = 0;
    uint64_t start_page = 0;

    for (uint64_t p = 256; p < total_pages; p++) {
        if (!bitmap_test(p)) {
            if (run == 0)
                start_page = p;
            run++;
            if (run == count) {
                for (uint64_t j = 0; j < count; j++)
                    bitmap_set(start_page + j);
                used_pages += count;
                spinlock_release_irqrestore(&pmm_lock, flags);

                uint64_t phys = start_page * PMM_PAGE_SIZE;
                zero_physical_pages(phys, count);
                return phys;
            }
        } else {
            run = 0;
        }
    }

    spinlock_release_irqrestore(&pmm_lock, flags);
    serial_write("[PMM] Out of physical memory!\n");
    return 0;
}

uint64_t pmm_alloc_page(void)
{
    return pmm_alloc_pages(1);
}

void pmm_free_pages(uint64_t phys, size_t count)
{
    if (!pmm_ready || phys == 0 || count == 0)
        return;

    uint64_t start_page = phys / PMM_PAGE_SIZE;
    if (start_page < 256 || start_page >= total_pages)
        return;

    uint64_t flags = spinlock_acquire_irqsave(&pmm_lock);

    for (size_t i = 0; i < count; i++) {
        uint64_t p = start_page + i;
        if (p >= total_pages)
            break;
        if (bitmap_test(p)) {
            bitmap_clear(p);
            if (used_pages > 0)
                used_pages--;
        }
    }

    spinlock_release_irqrestore(&pmm_lock, flags);
}

void pmm_free_page(uint64_t phys)
{
    pmm_free_pages(phys, 1);
}

uint64_t pmm_total_bytes(void)
{
    return usable_pages * PMM_PAGE_SIZE;
}

uint64_t pmm_free_bytes(void)
{
    if (total_pages < used_pages)
        return 0;
    return (total_pages - used_pages) * PMM_PAGE_SIZE;
}

uint64_t pmm_used_bytes(void)
{
    uint64_t free_b = pmm_free_bytes();
    uint64_t total_b = pmm_total_bytes();
    return total_b > free_b ? total_b - free_b : 0;
}

uint64_t pmm_hhdm_offset(void)
{
    return hhdm_base;
}

bool pmm_is_initialized(void)
{
    return pmm_ready;
}
