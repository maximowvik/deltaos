/* kernel/smp.c — топология CPU: ACPI MADT + CPUID/boot_info fallback. */

#include "smp.h"

#include <stddef.h>

#ifndef SMP_HOST_TEST
#include <boot/bootinfo.h>
#endif

#define SMP_LAPIC_DEFAULT 0xFEE00000u
#define SMP_RSDP_SIG0 0x20445352u /* "RSD " */
#define SMP_RSDP_SIG1 0x20525450u /* "PTR " */
#define SMP_RSDT_SIG 0x54445352u  /* "RSDT" */
#define SMP_XSDT_SIG 0x54445358u  /* "XSDT" */
#define SMP_MADT_SIG 0x43495041u  /* "APIC" */
#define SMP_RSDP_MAX_LEN 4096u
#define SMP_SDT_MAX_LEN 0x100000u

typedef struct __attribute__((packed)) {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_addr;
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} smp_rsdp_t;

typedef struct __attribute__((packed)) {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} smp_sdt_t;

static smp_cpu_t g_smp_cpus[SMP_MAX_CPUS];
static smp_ioapic_t g_smp_ioapics[SMP_MAX_IOAPICS];
static int g_smp_ioapic_count;
static smp_iso_t g_smp_isos[SMP_MAX_ISOS];
static int g_smp_iso_count;
static int g_smp_count;
static int g_smp_present;
static int g_smp_madt_found;
static uint32_t g_smp_apic_base = SMP_LAPIC_DEFAULT;
static uint32_t g_smp_bsp_apic;

static uint32_t smp_read32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t smp_read64(const uint8_t *p)
{
    return (uint64_t)smp_read32(p) | ((uint64_t)smp_read32(p + 4) << 32);
}

static uint8_t smp_checksum(const void *data, uint32_t length)
{
    const uint8_t *p = (const uint8_t *)data;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++)
        sum = (uint8_t)(sum + p[i]);
    return sum;
}

static int smp_rsdp_valid(const uint8_t *p, uint32_t available)
{
    uint32_t len;

    if (!p || available < 20)
        return 0;
    if (smp_read32(p) != SMP_RSDP_SIG0 ||
        smp_read32(p + 4) != SMP_RSDP_SIG1)
        return 0;
    if (smp_checksum(p, 20) != 0)
        return 0;
    if (p[15] >= 2) {
        if (available < 36)
            return 0;
        len = smp_read32(p + 20);
        if (len < 36 || len > SMP_RSDP_MAX_LEN || len > available)
            return 0;
        if (smp_checksum(p, len) != 0)
            return 0;
    }
    return 1;
}

static uint64_t smp_find_madt_in_sdt(uint64_t sdt_addr)
{
    const uint8_t *base;
    uint32_t length;
    uint32_t entry_size;
    uint32_t count;
    int is_xsdt;

    if (sdt_addr == 0)
        return 0;
    base = (const uint8_t *)(uintptr_t)sdt_addr;
    if (smp_read32(base) == SMP_RSDT_SIG)
        is_xsdt = 0;
    else if (smp_read32(base) == SMP_XSDT_SIG)
        is_xsdt = 1;
    else
        return 0;
    length = smp_read32(base + 4);
    if (length < 36u || length > SMP_SDT_MAX_LEN)
        return 0;
    if (smp_checksum(base, length) != 0)
        return 0;
    entry_size = is_xsdt ? 8u : 4u;
    count = (length - 36u) / entry_size;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = base + 36u + i * entry_size;
        uint64_t addr = is_xsdt ? smp_read64(entry) :
                                   (uint64_t)smp_read32(entry);
        const uint8_t *table;
        uint32_t table_len;

        if (addr == 0)
            continue;
        table = (const uint8_t *)(uintptr_t)addr;
        table_len = smp_read32(table + 4);
        if (table_len >= 36u && table_len <= SMP_SDT_MAX_LEN &&
            smp_checksum(table, table_len) == 0 &&
            smp_read32(table) == SMP_MADT_SIG)
            return addr;
    }
    return 0;
}

uint64_t smp_rsdp_find_madt(const void *rsdp)
{
    const smp_rsdp_t *r = (const smp_rsdp_t *)rsdp;
    uint64_t madt;

    if (!rsdp || !smp_rsdp_valid((const uint8_t *)rsdp,
                                 SMP_RSDP_MAX_LEN))
        return 0;
    if (r->revision >= 2 && r->xsdt_addr != 0) {
        madt = smp_find_madt_in_sdt(r->xsdt_addr);
        if (madt != 0)
            return madt;
    }
    if (r->rsdt_addr != 0)
        return smp_find_madt_in_sdt((uint64_t)r->rsdt_addr);
    return 0;
}

static int smp_find_apic(uint32_t apic_id)
{
    for (int i = 0; i < g_smp_count; i++) {
        if (g_smp_cpus[i].apic_id == apic_id)
            return i;
    }
    return -1;
}

static int smp_add_cpu(uint32_t apic_id, int present, int enabled,
                       int online, int hw_started, const char *source)
{
    int idx;

    if (g_smp_count >= SMP_MAX_CPUS)
        return -1;
    idx = g_smp_count++;
    g_smp_cpus[idx].cpu_id = idx;
    g_smp_cpus[idx].apic_id = apic_id;
    g_smp_cpus[idx].present = present;
    g_smp_cpus[idx].enabled = enabled;
    g_smp_cpus[idx].online = online;
    g_smp_cpus[idx].hw_started = hw_started;
    g_smp_cpus[idx].failed = 0;
    g_smp_cpus[idx].source = source;
    return idx;
}

void smp_reset(void)
{
    for (int i = 0; i < SMP_MAX_CPUS; i++) {
        g_smp_cpus[i] = (smp_cpu_t){ 0 };
        g_smp_cpus[i].cpu_id = (uint8_t)i;
    }
    g_smp_count = 0;
    g_smp_ioapic_count = 0;
    g_smp_iso_count = 0;
    g_smp_present = 0;
    g_smp_madt_found = 0;
    g_smp_apic_base = SMP_LAPIC_DEFAULT;
    g_smp_bsp_apic = 0;
}

void smp_set_bsp_apic(uint32_t apic_id)
{
    int idx;

    g_smp_bsp_apic = apic_id;
    idx = smp_find_apic(apic_id);
    if (idx < 0) {
        idx = smp_add_cpu(apic_id, 1, 1, 1, 1, "bsp");
        if (idx < 0)
            return;
    }
    g_smp_cpus[idx].present = 1;
    g_smp_cpus[idx].enabled = 1;
    g_smp_cpus[idx].online = 1;
    g_smp_cpus[idx].hw_started = 1;
    g_smp_cpus[idx].source = "bsp";
}

int smp_parse_madt(const void *table, uint32_t length)
{
    const uint8_t *base = (const uint8_t *)table;
    uint32_t madt_len;
    uint32_t off = 44;
    uint32_t scan;
    int added = 0;

    if (!base || length < 44)
        return 0;
    if (smp_read32(base) != SMP_MADT_SIG)
        return 0;
    madt_len = smp_read32(base + 4);
    if (madt_len < 44 || madt_len > length)
        return 0;
    if (smp_checksum(base, madt_len) != 0)
        return 0;
    scan = 44;
    while (scan < madt_len) {
        uint8_t elen;
        if (madt_len - scan < 2)
            return 0;
        elen = base[scan + 1];
        if (elen < 2 || (uint32_t)elen > madt_len - scan)
            return 0;
        scan += elen;
    }
    g_smp_madt_found = 1;
    {
        uint32_t lapic = smp_read32(base + 36);
        if (lapic != 0)
            g_smp_apic_base = lapic;
    }

    while (off < madt_len) {
        uint8_t type = base[off];
        uint8_t elen = base[off + 1];

        if ((type == 0 && elen >= 8) || (type == 9 && elen >= 16)) {
            uint32_t apic_id;
            uint32_t flags;
            if (type == 0) {
                apic_id = base[off + 3];
                flags = smp_read32(base + off + 4);
            } else {
                apic_id = smp_read32(base + off + 4);
                flags = smp_read32(base + off + 8);
            }
            g_smp_present++;
            /* bit0 Enabled; bit1 Online Capable без hotplug не включаем. */
            if ((flags & 1u) && smp_find_apic(apic_id) < 0 &&
                smp_add_cpu(apic_id, 1, 1, 0, 0, "madt") >= 0)
                added++;
        } else if (type == 1 && elen >= 12) {
            /* I/O APIC: id (2), reserved (3), address (4), gsi_base (8). */
            if (g_smp_ioapic_count < SMP_MAX_IOAPICS) {
                smp_ioapic_t *io = &g_smp_ioapics[g_smp_ioapic_count++];
                io->id = base[off + 2];
                io->addr = smp_read32(base + off + 4);
                io->gsi_base = smp_read32(base + off + 8);
            }
        } else if (type == 2 && elen >= 10) {
            /* Interrupt Source Override: bus, source irq, gsi, flags. */
            if (g_smp_iso_count < SMP_MAX_ISOS) {
                smp_iso_t *iso = &g_smp_isos[g_smp_iso_count++];
                iso->bus = base[off + 2];
                iso->irq = base[off + 3];
                iso->gsi = smp_read32(base + off + 4);
                iso->flags = (uint16_t)(base[off + 8] |
                                        ((uint16_t)base[off + 9] << 8));
            }
        } else if (type == 5 && elen >= 12) {
            uint64_t override = smp_read64(base + off + 4);
            if (override != 0 && override <= 0xFFFFFFFFULL)
                g_smp_apic_base = (uint32_t)override;
        }
        off += elen;
    }
    return added;
}

#ifndef SMP_HOST_TEST

static void smp_cpuid1(uint32_t *eax, uint32_t *ebx,
                       uint32_t *ecx, uint32_t *edx)
{
    __asm__ volatile("cpuid"
                     : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
                     : "a"(1u), "c"(0u));
}

static uint32_t smp_hw_bsp_apic_id(void)
{
    uint32_t eax, ebx, ecx, edx;
    smp_cpuid1(&eax, &ebx, &ecx, &edx);
    (void)eax;
    (void)ecx;
    (void)edx;
    return (ebx >> 24) & 0xFFu;
}

static uint32_t smp_scan_rsdp(void)
{
    uint32_t starts[2] = { 0xE0000u, 0x9FC00u };
    uint32_t ends[2] = { 0x100000u, 0xA0000u };

    for (int r = 0; r < 2; r++) {
        for (uint32_t addr = starts[r]; addr + 20 <= ends[r]; addr += 16) {
            const uint8_t *p = (const uint8_t *)(uintptr_t)addr;
            if (smp_rsdp_valid(p, ends[r] - addr))
                return addr;
        }
    }
    return 0;
}

int smp_init(void)
{
    const boot_info_t *bi = (const boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
    uint32_t bsp = smp_hw_bsp_apic_id();
    uint32_t rsdp_addr = 0;
    uint64_t madt_addr = 0;

    smp_reset();
    smp_set_bsp_apic(bsp);

    if (bi->magic == BOOTINFO_MAGIC && bi->rsdp_addr != 0)
        rsdp_addr = bi->rsdp_addr;
    if (rsdp_addr != 0)
        madt_addr = smp_rsdp_find_madt((const void *)(uintptr_t)rsdp_addr);
    if (madt_addr == 0) {
        uint32_t scan = smp_scan_rsdp();
        if (scan != 0)
            madt_addr = smp_rsdp_find_madt(
                (const void *)(uintptr_t)scan);
    }
    if (madt_addr != 0) {
        const uint8_t *madt = (const uint8_t *)(uintptr_t)madt_addr;
        uint32_t len = smp_read32(madt + 4);
        (void)smp_parse_madt(madt, len);
    }
    /* Без валидной MADT остаётся BSP-only: APIC ID не синтезируем. */

    if (g_smp_present < g_smp_count)
        g_smp_present = g_smp_count;
    return g_smp_count;
}

#else /* SMP_HOST_TEST */

int smp_init(void)
{
    return g_smp_count;
}

#endif

int smp_cpu_count(void)
{
    return g_smp_count;
}

int smp_present_count(void)
{
    return g_smp_present;
}

int smp_online_count(void)
{
    int count = 0;
    for (int i = 0; i < g_smp_count; i++)
        if (g_smp_cpus[i].online)
            count++;
    return count;
}

int smp_hw_count(void)
{
    int count = 0;
    for (int i = 0; i < g_smp_count; i++)
        if (g_smp_cpus[i].hw_started)
            count++;
    return count;
}

uint32_t smp_online_mask(void)
{
    uint32_t mask = 0;
    for (int i = 0; i < g_smp_count && i < 32; i++)
        if (g_smp_cpus[i].online)
            mask |= 1u << i;
    return mask;
}

int smp_madt_found(void)
{
    return g_smp_madt_found;
}

uint32_t smp_apic_base(void)
{
    return g_smp_apic_base;
}

uint32_t smp_bsp_apic_id(void)
{
    return g_smp_bsp_apic;
}

const smp_cpu_t *smp_cpu_at(int index)
{
    if (index < 0 || index >= g_smp_count)
        return 0;
    return &g_smp_cpus[index];
}

int smp_ioapic_count(void)
{
    return g_smp_ioapic_count;
}

const smp_ioapic_t *smp_ioapic_at(int index)
{
    if (index < 0 || index >= g_smp_ioapic_count)
        return 0;
    return &g_smp_ioapics[index];
}

int smp_iso_count(void)
{
    return g_smp_iso_count;
}

const smp_iso_t *smp_iso_at(int index)
{
    if (index < 0 || index >= g_smp_iso_count)
        return 0;
    return &g_smp_isos[index];
}

uint32_t smp_irq_gsi(uint8_t irq, uint16_t *flags_out)
{
    for (int i = 0; i < g_smp_iso_count; i++) {
        const smp_iso_t *iso = &g_smp_isos[i];
        if (iso->bus == 0u && iso->irq == irq) {
            if (flags_out)
                *flags_out = iso->flags;
            return iso->gsi;
        }
    }
    if (flags_out)
        *flags_out = 0u;
    return (uint32_t)irq;
}

void smp_mark_cpu_started(int cpu_index)
{
    if (cpu_index < 0 || cpu_index >= g_smp_count)
        return;
    if (g_smp_cpus[cpu_index].failed)
        return;
    g_smp_cpus[cpu_index].online = 1;
    g_smp_cpus[cpu_index].hw_started = 1;
}

void smp_mark_cpu_failed(int cpu_index)
{
    if (cpu_index < 0 || cpu_index >= g_smp_count)
        return;
    g_smp_cpus[cpu_index].failed = 1;
    g_smp_cpus[cpu_index].online = 0;
    g_smp_cpus[cpu_index].hw_started = 0;
}
