#include <arch/x86_64/smp.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/interrupts.h>
#include <core/scheduler.h>
#include <core/syscall.h>
#include <core/spinlock.h>
#include <runtime/serial.h>

#define IA32_APIC_BASE_MSR     0x1Bu
#define LAPIC_EOI_OFFSET       0xB0u
#define LAPIC_SVR_OFFSET       0xF0u
#define LAPIC_SVR_ENABLE       0x1FFu
#define LAPIC_LVT_TIMER_OFFSET 0x320u
#define LAPIC_TIMER_INIT_CNT   0x380u
#define LAPIC_TIMER_DIV_CFG    0x3E0u
#define LAPIC_TIMER_PERIODIC   (1u << 17)

static struct cpu_info cpus[SMP_MAX_CPUS];
static uint32_t total_cpus = 1;
static volatile uint32_t online_cpus = 1;
static uint64_t smp_hhdm_offset;
static spinlock_t smp_log_lock = SPINLOCK_INIT;

static inline uint64_t rdmsr(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

static uint32_t read_initial_lapic_id(void)
{
    uint32_t eax = 1, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid"
                     : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    return (ebx >> 24) & 0xFFu;
}

static void lapic_enable(void)
{
    if (smp_hhdm_offset == 0)
        return;

    uint64_t apic_base = rdmsr(IA32_APIC_BASE_MSR);
    /* Enable xAPIC globally (bit 11). */
    apic_base |= (1ULL << 11);
    wrmsr(IA32_APIC_BASE_MSR, apic_base);

    uint64_t phys = apic_base & 0xFFFFF000ULL;
    volatile uint32_t *lapic_svr = (volatile uint32_t *)(uintptr_t)(phys + smp_hhdm_offset + LAPIC_SVR_OFFSET);
    *lapic_svr = LAPIC_SVR_ENABLE;

    /* Configure Local APIC periodic timer on vector 48 (0x30). */
    volatile uint32_t *div_cfg = (volatile uint32_t *)(uintptr_t)(phys + smp_hhdm_offset + LAPIC_TIMER_DIV_CFG);
    volatile uint32_t *lvt_timer = (volatile uint32_t *)(uintptr_t)(phys + smp_hhdm_offset + LAPIC_LVT_TIMER_OFFSET);
    volatile uint32_t *init_cnt = (volatile uint32_t *)(uintptr_t)(phys + smp_hhdm_offset + LAPIC_TIMER_INIT_CNT);

    *div_cfg = 0x3u; /* Divide by 16 */
    *lvt_timer = LAPIC_TIMER_VECTOR | LAPIC_TIMER_PERIODIC;
    *init_cnt = 1000000u;
}

void smp_lapic_eoi(void)
{
    if (smp_hhdm_offset == 0)
        return;

    uint64_t apic_base = rdmsr(IA32_APIC_BASE_MSR);
    uint64_t phys = apic_base & 0xFFFFF000ULL;
    volatile uint32_t *eoi = (volatile uint32_t *)(uintptr_t)(phys + smp_hhdm_offset + LAPIC_EOI_OFFSET);
    *eoi = 0;
}

static struct cpu_info *find_cpu_by_lapic(uint32_t lapic_id)
{
    for (uint32_t i = 0; i < total_cpus; i++) {
        if (cpus[i].lapic_id == lapic_id)
            return &cpus[i];
    }
    return &cpus[0];
}

static void ap_entry(struct limine_mp_info *info)
{
    __asm__ volatile("cli" ::: "memory");

    struct cpu_info *cpu = find_cpu_by_lapic(info->lapic_id);
    gdt_init_cpu(cpu->cpu_index);
    interrupts_load_idt();
    lapic_enable();
    syscall_init_cpu(cpu->cpu_index);

    cpu->current_task_id = -1;
    __atomic_store_n(&cpu->online, true, __ATOMIC_RELEASE);
    __atomic_add_fetch(&online_cpus, 1, __ATOMIC_ACQ_REL);

    uint64_t flags = spinlock_acquire_irqsave(&smp_log_lock);
    serial_write("[SMP] AP online: CPU ");
    serial_write_dec(cpu->cpu_index);
    serial_write(" (LAPIC ");
    serial_write_dec(cpu->lapic_id);
    serial_write(")\n");
    spinlock_release_irqrestore(&smp_log_lock, flags);

    scheduler_ap_idle_loop();
}

void smp_init(struct limine_mp_response *mp_resp, uint64_t hhdm_offset)
{
    smp_hhdm_offset = hhdm_offset;

    for (uint32_t i = 0; i < SMP_MAX_CPUS; i++) {
        cpus[i].cpu_index = i;
        cpus[i].processor_id = 0;
        cpus[i].lapic_id = 0;
        cpus[i].is_bsp = false;
        cpus[i].online = false;
        cpus[i].ticks = 0;
        cpus[i].current_task_id = -1;
    }

    if (!mp_resp || !mp_resp->cpus || mp_resp->cpu_count == 0) {
        total_cpus = 1;
        online_cpus = 1;
        cpus[0].cpu_index = 0;
        cpus[0].lapic_id = read_initial_lapic_id();
        cpus[0].is_bsp = true;
        cpus[0].online = true;
        lapic_enable();
        serial_write("[SMP] Limine MP response missing, running single-core (BSP only)\n");
        return;
    }

    uint64_t count = mp_resp->cpu_count;
    if (count > SMP_MAX_CPUS)
        count = SMP_MAX_CPUS;

    total_cpus = (uint32_t)count;
    online_cpus = 1;

    serial_write("[SMP] Detected CPUs/threads: ");
    serial_write_dec(total_cpus);
    serial_write("\n");

    lapic_enable();

    for (uint32_t i = 0; i < total_cpus; i++) {
        struct limine_mp_info *info = mp_resp->cpus[i];
        cpus[i].cpu_index = i;
        cpus[i].processor_id = info->processor_id;
        cpus[i].lapic_id = info->lapic_id;
        cpus[i].current_task_id = -1;

        if (info->lapic_id == mp_resp->bsp_lapic_id) {
            cpus[i].is_bsp = true;
            cpus[i].online = true;
        } else {
            cpus[i].is_bsp = false;
            cpus[i].online = false;
            __atomic_store_n(&info->goto_address, ap_entry, __ATOMIC_RELEASE);
        }
    }

    /* Wait briefly for all APs to come online. */
    for (uint64_t wait = 0; wait < 10000000ULL; wait++) {
        if (__atomic_load_n(&online_cpus, __ATOMIC_ACQUIRE) >= total_cpus)
            break;
        __asm__ volatile("pause" ::: "memory");
    }

    serial_write("[SMP] Online CPUs/threads: ");
    serial_write_dec(online_cpus);
    serial_write("/");
    serial_write_dec(total_cpus);
    serial_write("\n");
}

uint32_t smp_cpu_count(void)
{
    return total_cpus;
}

uint32_t smp_online_count(void)
{
    return __atomic_load_n(&online_cpus, __ATOMIC_ACQUIRE);
}

uint32_t smp_current_cpu_index(void)
{
    if (total_cpus <= 1)
        return 0;

    uint32_t lapic_id = read_initial_lapic_id();
    for (uint32_t i = 0; i < total_cpus; i++) {
        if (cpus[i].lapic_id == lapic_id)
            return i;
    }
    return 0;
}

struct cpu_info *smp_get_cpu(uint32_t index)
{
    if (index >= total_cpus)
        return NULL;
    return &cpus[index];
}

struct cpu_info *smp_current_cpu(void)
{
    return &cpus[smp_current_cpu_index()];
}
