#include <memory/kheap.h>
#include <memory/pmm.h>
#include <core/spinlock.h>
#include <runtime/serial.h>

#define HEAP_MAGIC       0x4D594F5348454150ULL /* "MYOSHEAP" */
#define HEAP_ALIGN       16ULL
#define HEAP_MIN_GROW_PAGES 16

struct heap_block {
    uint64_t magic;
    size_t size;
    bool free;
    struct heap_block *prev;
    struct heap_block *next;
};

static struct heap_block *heap_head;
static struct heap_block *heap_tail;
static bool heap_ready;
static spinlock_t heap_lock = SPINLOCK_INIT;

static inline size_t align_up(size_t val)
{
    return (val + (HEAP_ALIGN - 1)) & ~(HEAP_ALIGN - 1);
}

static struct heap_block *heap_grow_locked(size_t min_payload_bytes)
{
    size_t needed_total = sizeof(struct heap_block) + min_payload_bytes;
    size_t pages = (needed_total + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    if (pages < HEAP_MIN_GROW_PAGES)
        pages = HEAP_MIN_GROW_PAGES;

    uint64_t phys = pmm_alloc_pages(pages);
    if (phys == 0)
        return NULL;

    uint8_t *virt = (uint8_t *)(uintptr_t)(phys + pmm_hhdm_offset());
    size_t total_bytes = pages * PMM_PAGE_SIZE;

    struct heap_block *blk = (struct heap_block *)virt;
    blk->magic = HEAP_MAGIC;
    blk->size = total_bytes - sizeof(struct heap_block);
    blk->free = true;
    blk->prev = heap_tail;
    blk->next = NULL;

    if (heap_tail) {
        heap_tail->next = blk;
    } else {
        heap_head = blk;
    }
    heap_tail = blk;

    return blk;
}

static void split_block_locked(struct heap_block *blk, size_t wanted_size)
{
    if (blk->size < wanted_size + sizeof(struct heap_block) + HEAP_ALIGN)
        return;

    uint8_t *next_addr = (uint8_t *)blk + sizeof(struct heap_block) + wanted_size;
    struct heap_block *remainder = (struct heap_block *)next_addr;

    remainder->magic = HEAP_MAGIC;
    remainder->size = blk->size - wanted_size - sizeof(struct heap_block);
    remainder->free = true;
    remainder->prev = blk;
    remainder->next = blk->next;

    if (blk->next)
        blk->next->prev = remainder;
    else
        heap_tail = remainder;

    blk->next = remainder;
    blk->size = wanted_size;
}

static bool blocks_are_adjacent(const struct heap_block *a, const struct heap_block *b)
{
    if (!a || !b)
        return false;
    uint8_t *a_end = (uint8_t *)a + sizeof(struct heap_block) + a->size;
    return a_end == (uint8_t *)b;
}

bool kheap_init(void)
{
    if (heap_ready)
        return true;

    if (!pmm_is_initialized()) {
        serial_write("[HEAP] PMM must be initialized before kheap\n");
        return false;
    }

    uint64_t flags = spinlock_acquire_irqsave(&heap_lock);
    heap_head = NULL;
    heap_tail = NULL;
    struct heap_block *initial = heap_grow_locked(PMM_PAGE_SIZE * 16);
    heap_ready = (initial != NULL);
    spinlock_release_irqrestore(&heap_lock, flags);

    if (heap_ready)
        serial_write("[HEAP] Kernel heap initialized\n");
    else
        serial_write("[HEAP] Kernel heap initialization failed\n");

    return heap_ready;
}

void *kmalloc(size_t size)
{
    if (!heap_ready || size == 0)
        return NULL;

    size_t aligned = align_up(size);
    uint64_t flags = spinlock_acquire_irqsave(&heap_lock);

    struct heap_block *curr = heap_head;
    while (curr) {
        if (curr->magic != HEAP_MAGIC) {
            spinlock_release_irqrestore(&heap_lock, flags);
            serial_write("[HEAP] Corruption detected in kmalloc!\n");
            return NULL;
        }

        if (curr->free && curr->size >= aligned) {
            split_block_locked(curr, aligned);
            curr->free = false;
            void *payload = (void *)((uint8_t *)curr + sizeof(struct heap_block));
            spinlock_release_irqrestore(&heap_lock, flags);
            return payload;
        }

        curr = curr->next;
    }

    struct heap_block *grown = heap_grow_locked(aligned);
    if (!grown) {
        spinlock_release_irqrestore(&heap_lock, flags);
        return NULL;
    }

    split_block_locked(grown, aligned);
    grown->free = false;
    void *payload = (void *)((uint8_t *)grown + sizeof(struct heap_block));
    spinlock_release_irqrestore(&heap_lock, flags);
    return payload;
}

void *kcalloc(size_t count, size_t size)
{
    if (count == 0 || size == 0)
        return NULL;

    if (count > SIZE_MAX / size)
        return NULL;

    size_t total = count * size;
    uint8_t *ptr = (uint8_t *)kmalloc(total);
    if (!ptr)
        return NULL;

    for (size_t i = 0; i < total; i++)
        ptr[i] = 0;

    return ptr;
}

void *krealloc(void *ptr, size_t new_size)
{
    if (!ptr)
        return kmalloc(new_size);

    if (new_size == 0) {
        kfree(ptr);
        return NULL;
    }

    struct heap_block *blk = (struct heap_block *)((uint8_t *)ptr - sizeof(struct heap_block));
    if (blk->magic != HEAP_MAGIC)
        return NULL;

    if (blk->size >= new_size)
        return ptr;

    void *new_ptr = kmalloc(new_size);
    if (!new_ptr)
        return NULL;

    const uint8_t *src = (const uint8_t *)ptr;
    uint8_t *dst = (uint8_t *)new_ptr;
    for (size_t i = 0; i < blk->size; i++)
        dst[i] = src[i];

    kfree(ptr);
    return new_ptr;
}

void kfree(void *ptr)
{
    if (!ptr || !heap_ready)
        return;

    uint64_t flags = spinlock_acquire_irqsave(&heap_lock);

    struct heap_block *blk = (struct heap_block *)((uint8_t *)ptr - sizeof(struct heap_block));
    if (blk->magic != HEAP_MAGIC || blk->free) {
        spinlock_release_irqrestore(&heap_lock, flags);
        return;
    }

    blk->free = true;

    /* Coalesce with next block if free and contiguous. */
    if (blk->next && blk->next->free && blocks_are_adjacent(blk, blk->next)) {
        struct heap_block *next = blk->next;
        blk->size += sizeof(struct heap_block) + next->size;
        blk->next = next->next;
        if (next->next)
            next->next->prev = blk;
        else
            heap_tail = blk;
    }

    /* Coalesce with previous block if free and contiguous. */
    if (blk->prev && blk->prev->free && blocks_are_adjacent(blk->prev, blk)) {
        struct heap_block *prev = blk->prev;
        prev->size += sizeof(struct heap_block) + blk->size;
        prev->next = blk->next;
        if (blk->next)
            blk->next->prev = prev;
        else
            heap_tail = prev;
    }

    spinlock_release_irqrestore(&heap_lock, flags);
}

size_t kheap_used_bytes(void)
{
    size_t used = 0;
    uint64_t flags = spinlock_acquire_irqsave(&heap_lock);
    struct heap_block *curr = heap_head;
    while (curr) {
        if (!curr->free)
            used += curr->size;
        curr = curr->next;
    }
    spinlock_release_irqrestore(&heap_lock, flags);
    return used;
}

size_t kheap_free_bytes(void)
{
    size_t free_b = 0;
    uint64_t flags = spinlock_acquire_irqsave(&heap_lock);
    struct heap_block *curr = heap_head;
    while (curr) {
        if (curr->free)
            free_b += curr->size;
        curr = curr->next;
    }
    spinlock_release_irqrestore(&heap_lock, flags);
    return free_b;
}
