#ifndef MYOS_SPINLOCK_H
#define MYOS_SPINLOCK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

#define SPINLOCK_INIT { .locked = 0 }

static inline void spinlock_init(spinlock_t *lock)
{
    lock->locked = 0;
}

static inline uint64_t spinlock_irq_save(void)
{
    uint64_t rflags;
    __asm__ volatile("pushfq\n\tpopq %0\n\tcli" : "=r"(rflags) :: "memory");
    return rflags;
}

static inline void spinlock_irq_restore(uint64_t rflags)
{
    if (rflags & (1ULL << 9))
        __asm__ volatile("sti" ::: "memory");
}

static inline void spinlock_acquire(spinlock_t *lock)
{
    while (__atomic_test_and_set(&lock->locked, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lock->locked, __ATOMIC_RELAXED))
            __asm__ volatile("pause" ::: "memory");
    }
}

static inline void spinlock_release(spinlock_t *lock)
{
    __atomic_clear(&lock->locked, __ATOMIC_RELEASE);
}

static inline uint64_t spinlock_acquire_irqsave(spinlock_t *lock)
{
    uint64_t flags = spinlock_irq_save();
    spinlock_acquire(lock);
    return flags;
}

static inline void spinlock_release_irqrestore(spinlock_t *lock, uint64_t flags)
{
    spinlock_release(lock);
    spinlock_irq_restore(flags);
}

#endif
