/* kernel/ioapic.c — I/O APIC: MMIO redirection entries для ISA IRQ 0..15. */

#include "ioapic.h"
#include "smp.h"
#include "lapic.h"
#include "irq.h"
#include "pic.h"
#include "printk.h"

#define IOAPIC_IOREGSEL   0x00u
#define IOAPIC_IOWIN      0x10u
#define IOAPIC_REG_ID     0x00u
#define IOAPIC_REG_VER    0x01u
#define IOAPIC_REG_REDTBL 0x10u

static volatile uint32_t *g_bases[SMP_MAX_IOAPICS];
static uint32_t g_gsi_bases[SMP_MAX_IOAPICS];
static uint32_t g_entries[SMP_MAX_IOAPICS];
static uint32_t g_ids[SMP_MAX_IOAPICS];
static uint32_t g_addrs[SMP_MAX_IOAPICS];
static int g_count;
static int g_active;
static volatile uint32_t g_routed_mask;

static inline void ioapic_wr32(int index, uint32_t reg, uint32_t value)
{
    volatile uint32_t *base = g_bases[index];

    if (!base)
        return;
    base[IOAPIC_IOREGSEL / 4u] = reg;
    __asm__ volatile("mfence" ::: "memory");
    base[IOAPIC_IOWIN / 4u] = value;
    __asm__ volatile("mfence" ::: "memory");
}

static inline uint32_t ioapic_rd32(int index, uint32_t reg)
{
    volatile uint32_t *base = g_bases[index];
    uint32_t value;

    if (!base)
        return 0u;
    base[IOAPIC_IOREGSEL / 4u] = reg;
    __asm__ volatile("mfence" ::: "memory");
    value = base[IOAPIC_IOWIN / 4u];
    __asm__ volatile("mfence" ::: "memory");
    return value;
}

static int ioapic_find_gsi(uint32_t gsi, int *idx, uint32_t *pin)
{
    for (int i = 0; i < g_count; i++) {
        if (gsi >= g_gsi_bases[i] &&
            gsi < g_gsi_bases[i] + g_entries[i]) {
            if (idx)
                *idx = i;
            if (pin)
                *pin = gsi - g_gsi_bases[i];
            return 0;
        }
    }
    return -1;
}

int ioapic_active(void)
{
    return g_active;
}

uint32_t ioapic_routed_mask(void)
{
    return g_routed_mask;
}

uint32_t ioapic_entries(void)
{
    return g_count > 0 ? g_entries[0] : 0u;
}

int ioapic_route_irq(uint8_t irq)
{
    uint16_t flags = 0u;
    uint32_t gsi;
    uint32_t pin;
    int idx;
    int active_low;
    int level;
    uint8_t polys;
    uint8_t trigs;
    uint32_t dest;
    uint32_t vector;
    uint32_t low;
    uint32_t high;
    uint32_t reg;

    if (!g_active || irq >= 16u)
        return -1;
    gsi = smp_irq_gsi(irq, &flags);
    if (ioapic_find_gsi(gsi, &idx, &pin) != 0) {
        klog_print(KLOG_WARNING,
                   "[ioapic] irq=%u gsi=%u outside IOAPIC ranges\n",
                   (unsigned)irq, (unsigned)gsi);
        return -1;
    }

    /* ACPI INTI flags: polarity bits1:0 (2=active low), trigger bits3:2
     * (2=level). 0 = bus default; для ISA по умолчанию active high/edge. */
    polys = (uint8_t)(flags & 0x3u);
    trigs = (uint8_t)((flags >> 2) & 0x3u);
    active_low = (polys == 2u);
    level = (trigs == 2u);
    if (trigs == 0u) {
        int req = irq_get_trigger_level(irq);
        if (req > 0)
            level = 1;
    }
    if (polys == 0u && level && irq == 9u)
        active_low = 1; /* SCI typically active low even without ISO */

    dest = lapic_id();
    if (dest > 0xFFu) {
        /* IOAPIC redirection destination is 8-bit in xAPIC; QEMU/тестовые
         * системы используют ID <=255. Для больших x2APIC ID нужен MSI. */
        klog_print(KLOG_WARNING,
                   "[ioapic] apic_id=%u truncated to 8-bit for IOAPIC\n",
                   (unsigned)dest);
    }
    vector = 32u + (uint32_t)irq;
    low = vector;
    if (active_low)
        low |= (1u << 13);
    if (level)
        low |= (1u << 15);
    /* Маска снимается только после записи high и низкого слова. */
    high = (dest & 0xFFu) << 24;
    reg = IOAPIC_REG_REDTBL + 2u * pin;
    ioapic_wr32(idx, reg + 1u, high);
    ioapic_wr32(idx, reg, low | (1u << 16));
    ioapic_wr32(idx, reg, low);
    g_routed_mask |= (1u << irq);
    return 0;
}

void ioapic_mask_irq(uint8_t irq)
{
    uint16_t flags = 0u;
    uint32_t gsi;
    uint32_t pin;
    int idx;
    uint32_t reg;
    uint32_t low;

    if (!g_active || irq >= 16u)
        return;
    gsi = smp_irq_gsi(irq, &flags);
    if (ioapic_find_gsi(gsi, &idx, &pin) != 0)
        return;
    reg = IOAPIC_REG_REDTBL + 2u * pin;
    low = ioapic_rd32(idx, reg);
    ioapic_wr32(idx, reg, low | (1u << 16));
    g_routed_mask &= ~(1u << irq);
}

int ioapic_init_bsp(void)
{
    uint64_t flags;
    uint16_t enabled;
    uint32_t routed = 0u;
    uint32_t first_addr = 0u;
    uint32_t first_id = 0u;
    uint32_t first_gsi = 0u;
    uint32_t first_entries = 0u;

    g_active = 0;
    g_count = 0;
    g_routed_mask = 0u;
    if (smp_ioapic_count() == 0)
        return 0;

    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    for (int i = 0; i < smp_ioapic_count() && i < SMP_MAX_IOAPICS; i++) {
        const smp_ioapic_t *io = smp_ioapic_at(i);
        uint32_t ver;
        uint32_t entries;

        if (!io || !io->addr)
            continue;
        g_bases[g_count] = (volatile uint32_t *)(uintptr_t)io->addr;
        g_gsi_bases[g_count] = io->gsi_base;
        g_ids[g_count] = io->id;
        g_addrs[g_count] = io->addr;
        ver = ioapic_rd32(g_count, IOAPIC_REG_VER);
        entries = ((ver >> 16) & 0xFFu) + 1u;
        if (entries == 0u || entries > 256u) {
            g_bases[g_count] = 0;
            continue;
        }
        g_entries[g_count] = entries;
        if (g_count == 0) {
            first_addr = io->addr;
            first_id = io->id;
            first_gsi = io->gsi_base;
            first_entries = entries;
        }
        /* Маскируем все redirection entries до настройки. */
        for (uint32_t pin = 0; pin < entries; pin++) {
            uint32_t reg = IOAPIC_REG_REDTBL + 2u * pin;
            uint32_t low = ioapic_rd32(g_count, reg);
            ioapic_wr32(g_count, reg, low | (1u << 16));
        }
        g_count++;
    }
    if (g_count == 0) {
        __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
        return -1;
    }

    /* PIC полностью маскируется; уже принятые IRQ0..15 завершаем EOI,
     * чтобы не оставить master/slave в in-service. */
    pic_disable_all();
    pic_send_eoi(0xFF);
    g_active = 1;
    enabled = irq_enabled_mask();
    for (uint8_t irq = 0; irq < 16u; irq++) {
        if ((enabled & (1u << irq)) != 0u &&
            ioapic_route_irq(irq) == 0)
            routed |= (1u << irq);
    }
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");

    klog_print(KLOG_INFO,
               "[ioapic] base=0x%x id=%u gsi=%u entries=%u count=%d routed=0x%x\n",
               first_addr, first_id, first_gsi, first_entries, g_count,
               routed);
    return 1;
}
