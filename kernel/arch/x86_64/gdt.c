#include <arch/x86_64/gdt.h>
#include <arch/x86_64/smp.h>
#include <runtime/serial.h>
#include <stddef.h>

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_mid;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
} __attribute__((packed));

struct tss_entry_desc {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_mid;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
    uint32_t base_upper;
    uint32_t reserved;
} __attribute__((packed));

struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
} __attribute__((packed));

struct gdt_table {
    struct gdt_entry entries[5];
    struct tss_entry_desc tss_desc;
} __attribute__((packed, aligned(16)));

struct gdtr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct gdt_table cpu_gdts[SMP_MAX_CPUS];
static struct tss64 cpu_tss[SMP_MAX_CPUS];
static uint8_t cpu_tss_stacks[SMP_MAX_CPUS][4096] __attribute__((aligned(16)));

static void set_gdt_entry(
    struct gdt_entry *e,
    uint32_t base,
    uint32_t limit,
    uint8_t access,
    uint8_t gran
)
{
    e->limit_low = (uint16_t)(limit & 0xFFFFu);
    e->base_low = (uint16_t)(base & 0xFFFFu);
    e->base_mid = (uint8_t)((base >> 16) & 0xFFu);
    e->access = access;
    e->granularity = (uint8_t)(((limit >> 16) & 0x0Fu) | (gran & 0xF0u));
    e->base_high = (uint8_t)((base >> 24) & 0xFFu);
}

static void set_tss_descriptor(struct tss_entry_desc *d, uint64_t base, uint32_t limit)
{
    d->limit_low = (uint16_t)(limit & 0xFFFFu);
    d->base_low = (uint16_t)(base & 0xFFFFu);
    d->base_mid = (uint8_t)((base >> 16) & 0xFFu);
    d->access = 0x89u; /* Present, 64-bit TSS (Available) */
    d->granularity = (uint8_t)((limit >> 16) & 0x0Fu);
    d->base_high = (uint8_t)((base >> 24) & 0xFFu);
    d->base_upper = (uint32_t)(base >> 32);
    d->reserved = 0;
}

void gdt_init_cpu(uint32_t cpu_index)
{
    if (cpu_index >= SMP_MAX_CPUS)
        return;

    struct gdt_table *gdt = &cpu_gdts[cpu_index];
    struct tss64 *tss = &cpu_tss[cpu_index];

    uint8_t *t = (uint8_t *)tss;
    for (size_t i = 0; i < sizeof(*tss); i++)
        t[i] = 0;

    tss->rsp0 = (uint64_t)(uintptr_t)&cpu_tss_stacks[cpu_index][4096];
    tss->iopb_offset = sizeof(*tss);

    /* 0x00: Null */
    set_gdt_entry(&gdt->entries[0], 0, 0, 0, 0);
    /* 0x08: Kernel Code (64-bit, DPL=0) */
    set_gdt_entry(&gdt->entries[1], 0, 0xFFFFFu, 0x9Au, 0xA0u);
    /* 0x10: Kernel Data (DPL=0) */
    set_gdt_entry(&gdt->entries[2], 0, 0xFFFFFu, 0x92u, 0xC0u);
    /* 0x18: User Data (DPL=3) - placed before User Code for SYSRET */
    set_gdt_entry(&gdt->entries[3], 0, 0xFFFFFu, 0xF2u, 0xC0u);
    /* 0x20: User Code (64-bit, DPL=3) */
    set_gdt_entry(&gdt->entries[4], 0, 0xFFFFFu, 0xFAu, 0xA0u);
    /* 0x28: 64-bit TSS */
    set_tss_descriptor(&gdt->tss_desc, (uint64_t)(uintptr_t)tss, (uint32_t)(sizeof(*tss) - 1));

    struct gdtr gdtr_val = {
        .limit = (uint16_t)(sizeof(*gdt) - 1),
        .base = (uint64_t)(uintptr_t)gdt
    };

    __asm__ volatile(
        "lgdt %0\n\t"
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        :: "m"(gdtr_val)
        : "rax", "memory"
    );

    uint16_t tss_sel = GDT_TSS_SEL;
    __asm__ volatile("ltr %0" :: "r"(tss_sel) : "memory");

    if (cpu_index == 0)
        serial_write("[GDT] Per-CPU GDT and 64-bit TSS initialized\n");
}

void gdt_set_kernel_stack(uint32_t cpu_index, uint64_t rsp0)
{
    if (cpu_index >= SMP_MAX_CPUS)
        return;
    cpu_tss[cpu_index].rsp0 = rsp0;
}
