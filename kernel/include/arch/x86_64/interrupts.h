
#ifndef MYOS_INTERRUPTS_H
#define MYOS_INTERRUPTS_H

#include <stdint.h>

#define PIT_IRQ_VECTOR     32u
#define LAPIC_TIMER_VECTOR 48u
#define SCHED_YIELD_VECTOR 49u

void interrupts_init(void);
void interrupts_load_idt(void);
void interrupts_set_gate(uint8_t vector, uintptr_t address);
void interrupts_pit_tick_eoi(void);
void interrupts_enable(void);
uint64_t interrupts_ticks(void);

#endif
