#ifndef MYOS_GDT_H
#define MYOS_GDT_H

#include <stdint.h>

#define GDT_KERNEL_CS 0x08u
#define GDT_KERNEL_DS 0x10u
#define GDT_USER_DS   0x1Bu /* 0x18 | 3 */
#define GDT_USER_CS   0x23u /* 0x20 | 3 */
#define GDT_TSS_SEL   0x28u

void gdt_init_cpu(uint32_t cpu_index);
void gdt_set_kernel_stack(uint32_t cpu_index, uint64_t rsp0);

#endif
