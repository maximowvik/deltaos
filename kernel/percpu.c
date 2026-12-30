/* kernel/percpu.c — per-CPU состояние и GS.base (SMP/SYS-002). */

#include "percpu.h"

cpu_local_t g_cpu_local[SMP_MAX_CPUS];
volatile uint32_t g_spin_waiting[SMP_MAX_CPUS];

static volatile int g_percpu_active;

#if defined(__x86_64__) && !defined(SMP_HOST_TEST)

#define MSR_GS_BASE        0xC0000101u
#define MSR_KERNEL_GS_BASE 0xC0000102u

static inline void percpu_wrmsr(uint32_t msr, uint64_t value)
{
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);

    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
}

uint32_t delta_cpu_id(void)
{
    uint32_t id;

    if (!g_percpu_active)
        return 0u;
    __asm__ volatile("movl %%gs:0, %0" : "=r"(id));
    return id < SMP_MAX_CPUS ? id : 0u;
}

void percpu_init_cpu(uint32_t cpu, uint32_t apic_id)
{
    cpu_local_t *pc;

    if (cpu >= SMP_MAX_CPUS)
        return;
    pc = &g_cpu_local[cpu];
    pc->cpu_id = cpu;
    pc->apic_id = apic_id;
    pc->online = 1u;
    /* В ring0 GS.base = per-CPU блок; KERNEL_GS_BASE = 0 (user GS). */
    percpu_wrmsr(MSR_GS_BASE, (uint64_t)(uintptr_t)pc);
    percpu_wrmsr(MSR_KERNEL_GS_BASE, 0ULL);
    g_percpu_active = 1;
}

void percpu_init_bsp(void)
{
    percpu_init_cpu(0u, smp_bsp_apic_id());
}

#else /* host test / non-x86 */

#ifdef SMP_HOST_TEST
static uint32_t g_host_cpu;

void percpu_host_set_cpu(uint32_t cpu)
{
    g_host_cpu = cpu < SMP_MAX_CPUS ? cpu : 0u;
}
#endif

uint32_t delta_cpu_id(void)
{
#ifdef SMP_HOST_TEST
    return g_host_cpu;
#else
    return 0u;
#endif
}

void percpu_init_cpu(uint32_t cpu, uint32_t apic_id)
{
    if (cpu < SMP_MAX_CPUS) {
        g_cpu_local[cpu].cpu_id = cpu;
        g_cpu_local[cpu].apic_id = apic_id;
        g_cpu_local[cpu].online = 1u;
    }
}

void percpu_init_bsp(void)
{
    percpu_init_cpu(0u, 0u);
}

#endif
