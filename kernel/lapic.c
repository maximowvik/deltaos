/* kernel/lapic.c — Local APIC без I/O APIC: SVR, EOI, IPI, LAPIC timer. */

#include "lapic.h"
#include "smp.h"
#include "timer.h"
#include "printk.h"

#define LAPIC_ID          0x020u
#define LAPIC_EOI         0x0B0u
#define LAPIC_SVR         0x0F0u
#define LAPIC_ICR_LOW     0x300u
#define LAPIC_ICR_HIGH    0x310u
#define LAPIC_LVT_TIMER   0x320u
#define LAPIC_TIMER_INIT  0x380u
#define LAPIC_TIMER_CUR   0x390u
#define LAPIC_TIMER_DIV   0x3E0u

#define MSR_APIC_BASE     0x01Bu
#define APIC_BASE_ENABLE  (1ULL << 11)
#define APIC_BASE_X2APIC  (1ULL << 10)
#define MSR_X2APIC_ICR    0x830u

#define LAPIC_SVR_ENABLE  0x100u
#define LAPIC_SVR_VECTOR  0xFFu

#define LAPIC_TIMER_PERIODIC (1u << 17)
#define LAPIC_TIMER_MASKED   (1u << 16)

static volatile uint32_t *g_lapic;
static int g_x2apic;
static uint32_t g_lapic_period = 100000u;
static volatile uint32_t g_ipi_count;
static volatile uint32_t g_timer_irq_count;
static volatile int g_lapic_calibrating;

static inline uint64_t lapic_rdmsr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void lapic_wrmsr(uint32_t msr, uint64_t value)
{
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static inline void lapic_write(uint32_t reg, uint32_t value)
{
    if (g_x2apic) {
        lapic_wrmsr(0x800u + (reg >> 4), value);
        return;
    }
    if (g_lapic)
        g_lapic[reg / 4u] = value;
}

static inline uint32_t lapic_read(uint32_t reg)
{
    if (g_x2apic)
        return (uint32_t)lapic_rdmsr(0x800u + (reg >> 4));
    return g_lapic ? g_lapic[reg / 4u] : 0u;
}

static int lapic_cpu_has_x2apic(void)
{
    uint32_t eax, ebx, ecx, edx;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(1u), "c"(0u));
    (void)eax; (void)ebx; (void)edx;
    return (ecx & (1u << 21)) != 0u;
}

static void lapic_wait_icr(void)
{
    for (uint32_t i = 0; i < 1000000u; i++) {
        if ((lapic_read(LAPIC_ICR_LOW) & (1u << 12)) == 0u)
            return;
        __asm__ volatile("pause");
    }
}

static void lapic_write_icr(uint32_t apic_id, uint32_t low)
{
    if (g_x2apic) {
        uint64_t value = ((uint64_t)apic_id << 32) | low;
        lapic_wrmsr(MSR_X2APIC_ICR, value);
    } else {
        if (apic_id != 0u)
            lapic_write(LAPIC_ICR_HIGH, apic_id << 24);
        lapic_write(LAPIC_ICR_LOW, low);
    }
}

static void lapic_enable_local(void)
{
    uint64_t base = lapic_rdmsr(MSR_APIC_BASE);
    int has_x2apic = lapic_cpu_has_x2apic();

    /* Если CPU поддерживает x2APIC — включаем его (bit10) и глобальный
     * APIC enable (bit11). В x2APIC режим можно войти один раз; после
     * этого legacy MMIO 0xFEE00000 недоступен, а регистры читаются/пишутся
     * через MSR 0x800 + (offset >> 4). Сохраняем BSP bit8 и адрес из MSR. */
    if (has_x2apic) {
        base |= APIC_BASE_X2APIC;
        g_x2apic = 1;
    } else {
        g_x2apic = 0;
    }
    base |= APIC_BASE_ENABLE;
    lapic_wrmsr(MSR_APIC_BASE, base);
    if (!g_x2apic && !g_lapic) {
        uint32_t msr_base = (uint32_t)(base & 0xFFFFF000ULL);
        g_lapic = (volatile uint32_t *)(uintptr_t)(msr_base ? msr_base
                                                            : smp_apic_base());
    }
    lapic_write(LAPIC_SVR, LAPIC_SVR_ENABLE | LAPIC_SVR_VECTOR);
    /* TPR=0: разрешить все приоритеты. */
    lapic_write(0x080u, 0u);
    lapic_write(LAPIC_EOI, 0u);
}

uint32_t lapic_id(void)
{
    if (g_x2apic)
        return lapic_read(LAPIC_ID);
    if (!g_lapic)
        g_lapic = (volatile uint32_t *)(uintptr_t)smp_apic_base();
    return lapic_read(LAPIC_ID) >> 24;
}

int lapic_x2apic_mode(void)
{
    return g_x2apic;
}

void lapic_eoi(void)
{
    lapic_write(LAPIC_EOI, 0u);
}

/* 1, если вектор сейчас находится в LAPIC ISR (in-service). Позволяет
 * отличить LAPIC timer (AP) от PIC IRQ0 (BSP) на общем векторе 32 без
 * зависимости от delta_cpu_id()/GS. */
int lapic_vector_in_service(uint32_t vector)
{
    uint32_t reg = 0x100u + (vector / 32u) * 0x10u;
    return (lapic_read(reg) & (1u << (vector & 31u))) != 0u;
}

void lapic_send_ipi(uint32_t apic_id, uint32_t vector)
{
    if (!g_x2apic && !g_lapic)
        return;
    lapic_wait_icr();
    /* Fixed delivery mode, level assert (bit14), physical destination. */
    lapic_write_icr(apic_id, 0x00004000u | (vector & 0xFFu));
    g_ipi_count++;
}

void lapic_send_ipi_all_others(uint32_t vector)
{
    if (!g_x2apic && !g_lapic)
        return;
    lapic_wait_icr();
    /* Fixed delivery, shorthand "all excluding self" (bits 19:18 = 11),
     * level assert bit14. */
    lapic_write_icr(0u, 0x000C4000u | (vector & 0xFFu));
    g_ipi_count++;
}

void lapic_send_init(uint32_t apic_id)
{
    if (!g_x2apic && !g_lapic)
        return;
    lapic_wait_icr();
    /* INIT, level-triggered, assert (bit15|bit14|DM_INIT). */
    lapic_write_icr(apic_id, 0x0000C500u);
}

void lapic_send_init_deassert(uint32_t apic_id)
{
    if (!g_x2apic && !g_lapic)
        return;
    lapic_wait_icr();
    lapic_write_icr(apic_id, 0x00008500u);
}

void lapic_send_sipi(uint32_t apic_id, uint8_t vector)
{
    if (!g_x2apic && !g_lapic)
        return;
    lapic_wait_icr();
    /* Start-Up IPI, edge, assert, vector is physical page number. */
    lapic_write_icr(apic_id, 0x00004600u | (uint32_t)vector);
}

void lapic_note_timer_irq(void)
{
    g_timer_irq_count++;
}

int lapic_calibrating(void)
{
    return g_lapic_calibrating;
}

uint32_t lapic_ipi_count(void)
{
    return g_ipi_count;
}

uint32_t lapic_timer_irq_count(void)
{
    return g_timer_irq_count;
}

/* Калибровка LAPIC timer по 10 тикам PIT IRQ0 (1 мс): LVT timer должен
 * быть unmasked (в QEMU masked timer не обновляет current count), а
 * sched_tick на время ожидания подавляется, чтобы загрузочная задача
 * не была вытеснена и интервал не исказился. Один тик = 1 мс при текущем
 * timer_init (divisor 1193). Возвращает ticks/мс при делителе /16. */
static uint32_t lapic_calibrate_ticks(void)
{
    uint64_t flags;
    uint32_t c0, c1;
    uint32_t t0;
    uint32_t guard;

    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    g_lapic_calibrating = 1;
    lapic_write(LAPIC_TIMER_DIV, 0x3u); /* divide by 16 */
    /* Unmasked one-shot на диагностический вектор: до underflow ~4 с,
     * измеряем 50 мс (шаг системного таймера 4 мс даёт ~8% точности). */
    lapic_write(LAPIC_LVT_TIMER, 0x000000FDu);
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);
    c0 = lapic_read(LAPIC_TIMER_CUR);
    t0 = timer_get_ticks();
    __asm__ volatile("sti" : : : "memory");
    for (guard = 0; guard < 50000000u; guard++) {
        if ((uint32_t)(timer_get_ticks() - t0) >= 50u)
            break;
        __asm__ volatile("pause");
    }
    __asm__ volatile("cli" : : : "memory");
    c1 = lapic_read(LAPIC_TIMER_CUR);
    g_lapic_calibrating = 0;
    lapic_write(LAPIC_LVT_TIMER, LAPIC_TIMER_MASKED);
    lapic_write(LAPIC_TIMER_INIT, 0u);
    lapic_write(LAPIC_EOI, 0u);
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");

    if (guard < 50000000u && c0 > c1) {
        uint32_t elapsed = c0 - c1;
        if (elapsed > 1000u)
            return elapsed / 50u;
    }
    return 0u;
}

void lapic_init_bsp(void)
{
    uint32_t period;

    lapic_enable_local();
    period = lapic_calibrate_ticks();
    if (period >= 100u)
        g_lapic_period = period;
    else
        g_lapic_period = 100000u;
    klog_print(KLOG_INFO, "[lapic] base=0x%x id=%u timer_period=%u mode=%s%s\n",
               smp_apic_base(), lapic_id(), g_lapic_period,
               g_x2apic ? "x2apic" : "xapic",
               period >= 100u ? "" : " (fallback)");
}

void lapic_init_ap(void)
{
    lapic_enable_local();
    lapic_write(LAPIC_TIMER_DIV, 0x3u);
    lapic_write(LAPIC_LVT_TIMER, LAPIC_TIMER_MASKED);
    lapic_write(LAPIC_TIMER_INIT, 0u);
}

void lapic_timer_start_ap(void)
{
    lapic_write(LAPIC_TIMER_DIV, 0x3u);
    lapic_write(LAPIC_LVT_TIMER,
                LAPIC_TIMER_PERIODIC | LAPIC_TIMER_VECTOR);
    lapic_write(LAPIC_TIMER_INIT, g_lapic_period * TIMER_MS_PER_TICK);
}
