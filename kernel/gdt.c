/* kernel/gdt.c — собственная GDT ядра DeltaOS (TODO ring model / stacks). */

#include "gdt.h"

#include <stddef.h>

typedef uint64_t gdt_entry_t;

static gdt_entry_t g_gdt[GDT_ENTRY_COUNT] __attribute__((aligned(16)));

#ifndef GDT_HOST_TEST
typedef struct __attribute__((packed)) gdt_ptr64 {
    uint16_t limit;
    uint64_t base;
} gdt_ptr64_t;

static gdt_ptr64_t g_gdtr;
#endif

uint64_t gdt_make_code_desc(unsigned dpl)
{
    uint8_t access = (uint8_t)(0x9Au | ((dpl & 3u) << 5));
    /* base=0, limit=0xFFFFF, G=1, L=1, D=0 (flags byte 0xAF). */
    return 0x000000000000FFFFULL |
           ((uint64_t)access << 40) |
           (0xAFULL << 48);
}

uint64_t gdt_make_data_desc(unsigned dpl)
{
    uint8_t access = (uint8_t)(0x92u | ((dpl & 3u) << 5));
    /* base=0, limit=0xFFFFF, G=1, D=1, L=0 (flags byte 0xCF). */
    return 0x000000000000FFFFULL |
           ((uint64_t)access << 40) |
           (0xCFULL << 48);
}

static void gdt_make_tss_desc(uint64_t *out_lo, uint64_t *out_hi,
                              uint64_t base, uint32_t limit)
{
    uint64_t lo = 0;
    uint64_t hi = 0;

    lo |= (uint64_t)(limit & 0xFFFFu);
    lo |= (uint64_t)(base & 0xFFFFFFu) << 16;
    lo |= (uint64_t)0x89u << 40; /* present, DPL0, 64-bit TSS available */
    lo |= (uint64_t)((limit >> 16) & 0x0Fu) << 48;
    lo |= (uint64_t)((base >> 24) & 0xFFu) << 56;
    hi |= (uint64_t)((base >> 32) & 0xFFFFFFFFu);
    *out_lo = lo;
    *out_hi = hi;
}

void gdt_set_tss_descriptor(unsigned cpu, uint64_t base, uint32_t limit)
{
    gdt_entry_t lo, hi;
    unsigned idx;

    if (cpu >= GDT_TSS_MAX)
        return;
    idx = GDT_TSSABLE_INDEX + cpu * 2u;
    gdt_make_tss_desc(&lo, &hi, base, limit);
    g_gdt[idx] = lo;
    g_gdt[idx + 1u] = hi;
}

uint16_t gdt_tss_selector(unsigned cpu)
{
    if (cpu >= GDT_TSS_MAX)
        return 0;
    return (uint16_t)(GDT_SEL_TSS_BASE + cpu * 0x10u);
}

void gdt_load(void)
{
#ifndef GDT_HOST_TEST
    uint16_t data_sel = GDT_SEL_RING0_DATA;
    g_gdtr.limit = (uint16_t)(sizeof(g_gdt) - 1u);
    g_gdtr.base = (uint64_t)(uintptr_t)g_gdt;
    __asm__ volatile("lgdt %0" : : "m"(g_gdtr) : "memory");
    __asm__ volatile("movw %%ax, %%ds\n\t"
                     "movw %%ax, %%es\n\t"
                     "movw %%ax, %%fs\n\t"
                     "movw %%ax, %%gs\n\t"
                     "movw %%ax, %%ss"
                     : : "a"(data_sel) : "memory");
    /* Перезагрузить CS из новой GDT (0x08): на AP до этого CS указывал на
     * селектор 0x18 временной GDT трамплина, который в kernel GDT занят
     * ring1-кодом; иначе iretq/обработка исключений дают #GP(0x18). */
    __asm__ volatile("pushq $0x08\n\t"
                     "leaq 1f(%%rip), %%rax\n\t"
                     "pushq %%rax\n\t"
                     "lretq\n\t"
                     "1:"
                     : : : "rax", "memory");
#endif
}

void gdt_init(void)
{
    g_gdt[0] = 0; /* null */
    g_gdt[1] = gdt_make_code_desc(0); /* 0x08 ring0 code */
    g_gdt[2] = gdt_make_data_desc(0); /* 0x10 ring0 data */
    g_gdt[3] = gdt_make_code_desc(1); /* 0x18 ring1 code */
    g_gdt[4] = gdt_make_data_desc(1); /* 0x20 ring1 data */
    g_gdt[5] = gdt_make_code_desc(2); /* 0x28 ring2 code */
    g_gdt[6] = gdt_make_data_desc(2); /* 0x30 ring2 data */
    /* SYSRET: SS=base+8 (0x38), CS=base+16 (0x40). */
    g_gdt[7] = gdt_make_data_desc(3); /* 0x38 ring3 data */
    g_gdt[8] = gdt_make_code_desc(3); /* 0x40 ring3 code */
    for (unsigned i = GDT_TSSABLE_INDEX; i < GDT_ENTRY_COUNT; i++)
        g_gdt[i] = 0;
    gdt_load();
}

#ifdef GDT_HOST_TEST
uint64_t gdt_host_entry(unsigned index)
{
    if (index >= GDT_ENTRY_COUNT)
        return 0;
    return g_gdt[index];
}

uint16_t gdt_host_limit(void)
{
    return (uint16_t)(sizeof(g_gdt) - 1u);
}
#endif
