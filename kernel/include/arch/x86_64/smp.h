#ifndef MYOS_SMP_H
#define MYOS_SMP_H

#include <stdbool.h>
#include <stdint.h>
#include <boot/limine.h>

#define SMP_MAX_CPUS 64

struct cpu_info {
    uint32_t cpu_index;
    uint32_t processor_id;
    uint32_t lapic_id;
    bool is_bsp;
    volatile bool online;
    volatile uint64_t ticks;
    int32_t current_task_id;
};

void smp_init(struct limine_mp_response *mp_resp, uint64_t hhdm_offset);
void smp_lapic_eoi(void);
uint32_t smp_cpu_count(void);
uint32_t smp_online_count(void);
uint32_t smp_current_cpu_index(void);
struct cpu_info *smp_get_cpu(uint32_t index);
struct cpu_info *smp_current_cpu(void);

#endif
