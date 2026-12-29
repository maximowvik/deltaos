/* kernel/tss.c — TSS64 и RSP0 (этап ring model). */

#include "tss.h"

#include "gdt.h"
#ifndef TSS_HOST_TEST
#include "percpu.h"
#endif

static tss64_t g_tss[TSS_MAX_CPUS] __attribute__((aligned(16)));

/* Зеркало TSS.RSP0 CPU0 для asm-входа syscall: SYSCALL не переключает
 * стек, поэтому syscall_entry загружает этот верх kernel-стека вручную. */
volatile uint64_t syscall_kernel_rsp0;

typedef char tss_gdt_max_check[(TSS_MAX_CPUS <= GDT_TSS_MAX) ? 1 : -1];

static void tss_zero(tss64_t *t)
{
    uint8_t *p = (uint8_t *)t;
    unsigned i;

    for (i = 0; i < sizeof(*t); i++)
        p[i] = 0;
}

void tss_init_cpu(unsigned cpu, uint64_t rsp0)
{
    if (cpu >= TSS_MAX_CPUS)
        return;
    tss_zero(&g_tss[cpu]);
    g_tss[cpu].iomap_base = (uint16_t)sizeof(tss64_t);
    g_tss[cpu].rsp0 = rsp0;
    if (cpu == 0)
        syscall_kernel_rsp0 = rsp0;
#ifndef TSS_HOST_TEST
    if (cpu < SMP_MAX_CPUS)
        g_cpu_local[cpu].syscall_kernel_rsp0 = rsp0;
#endif
    gdt_set_tss_descriptor(cpu, (uint64_t)(uintptr_t)&g_tss[cpu],
                           (uint32_t)(sizeof(tss64_t) - 1u));
#ifndef TSS_HOST_TEST
    if (cpu == 0)
        gdt_load();
    {
        uint16_t sel = gdt_tss_selector(cpu);
        __asm__ volatile("ltr %w0" : : "r"(sel) : "memory");
    }
#endif
}

void tss_init(uint64_t boot_rsp0)
{
    tss_init_cpu(0, boot_rsp0);
}

int tss_set_rsp0(unsigned cpu, uint64_t rsp0)
{
    if (cpu >= TSS_MAX_CPUS)
        return -1;
    g_tss[cpu].rsp0 = rsp0;
    if (cpu == 0)
        syscall_kernel_rsp0 = rsp0;
#ifndef TSS_HOST_TEST
    if (cpu < SMP_MAX_CPUS)
        g_cpu_local[cpu].syscall_kernel_rsp0 = rsp0;
#endif
    return 0;
}

uint64_t tss_get_rsp0(unsigned cpu)
{
    if (cpu >= TSS_MAX_CPUS)
        return 0;
    return g_tss[cpu].rsp0;
}

int tss_set_ist(unsigned cpu, unsigned ist, uint64_t top)
{
    if (cpu >= TSS_MAX_CPUS || ist < 1u || ist > 7u)
        return -1;
    g_tss[cpu].ist[ist - 1u] = top;
    return 0;
}

uint64_t tss_get_ist(unsigned cpu, unsigned ist)
{
    if (cpu >= TSS_MAX_CPUS || ist < 1u || ist > 7u)
        return 0;
    return g_tss[cpu].ist[ist - 1u];
}

uint16_t tss_selector(unsigned cpu)
{
    return gdt_tss_selector(cpu);
}

const tss64_t *tss_at(unsigned cpu)
{
    if (cpu >= TSS_MAX_CPUS)
        return 0;
    return &g_tss[cpu];
}
