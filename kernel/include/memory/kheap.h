#ifndef MYOS_KHEAP_H
#define MYOS_KHEAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool kheap_init(void);
void *kmalloc(size_t size);
void *kcalloc(size_t count, size_t size);
void *krealloc(void *ptr, size_t new_size);
void kfree(void *ptr);

size_t kheap_used_bytes(void);
size_t kheap_free_bytes(void);

#endif
