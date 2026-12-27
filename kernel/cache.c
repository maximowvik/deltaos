/* kernel/cache.c — PAT и MTRR: кэширование RAM, MMIO и VRAM.
 *
 * Реальный x86_64 после сброса/без прошивки может иметь MTRRdefType.E=0,
 * то есть всю память UC. Здесь MTRR включается с default WB, variable-
 * диапазоны покрывают reserved/MMIO как UC (кроме framebuffer) и
 * framebuffer — как WC. PAT настраивается той же политикой: индекс 0 WB,
 * 1 WT, 2 UC-, 3 UC, 4 WC (PTE.PAT=1, PWT=PCD=0). */

#include <stdint.h>
#include <stdbool.h>

#include <boot/bootinfo.h>

#include "cache.h"
#include "cpu.h"
#include "printk.h"

#define MSR_MTRR_CAP        0x000000FEu
#define MSR_MTRR_DEF_TYPE   0x000002FFu
#define MSR_MTRR_PHYSBASE0  0x00000200u
#define MSR_MTRR_PHYSMASK0  0x00000201u
#define MSR_IA32_PAT        0x00000277u

#define MTRR_TYPE_UC        0u
#define MTRR_TYPE_WC        1u
#define MTRR_TYPE_WT        4u
#define MTRR_TYPE_WP        5u
#define MTRR_TYPE_WB        6u

#define MTRR_DEF_E          (1ULL << 11)
#define MTRR_DEF_FE         (1ULL << 10)
#define MTRR_PHYS_MASK_VALID (1ULL << 11)
#define MTRR_CAP_WC         (1ULL << 10)

#define CACHE_PAGE_SIZE     4096ULL
#define CACHE_MAX_VAR       64u
#define CACHE_MAX_HOLES     256u

#define CACHE_PAT_MSR_VALUE 0x0007040100070406ULL /* e7..e0: UC,UC-,WT,WC,UC,UC-,WT,WB */

typedef struct cache_hole {
    uint64_t start;
    uint64_t end;
} cache_hole_t;

static bool g_mtrr_enabled;
static bool g_pat_enabled;
static bool g_mtrr_wc_supported;
static uint32_t g_mtrr_vcnt;
static uint32_t g_mtrr_used;
static uint32_t g_mtrr_skipped;
static const mem_region_t *g_regions;
static uint32_t g_region_count;
static uint64_t g_fb_base;
static uint64_t g_fb_size;
static cache_hole_t g_holes[CACHE_MAX_HOLES];
static uint32_t g_hole_count;
/* Маска/предел физических адресов по CPUID.80000008H (MAXPHYADDR).
 * Биты MTRR выше физической разрядности CPU дают #GP на wrmsr. */
static uint64_t g_mtrr_addr_mask = 0x000FFFFFFFFFF000ULL;
static uint64_t g_mtrr_addr_limit = (1ULL << 52);
static uint64_t g_mtrr_max_range = (1ULL << 51);

static inline uint64_t cache_rdmsr(uint32_t msr)
{
    uint32_t lo, hi;

    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr) : "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline void cache_wrmsr(uint32_t msr, uint64_t value)
{
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);

    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
}

static inline uint64_t cache_read_cr0(void)
{
    uint64_t cr0;

    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    return cr0;
}

static inline void cache_write_cr0(uint64_t cr0)
{
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
}

static inline void cache_wbinvd(void)
{
    __asm__ volatile("wbinvd" : : : "memory");
}

static uint64_t page_down(uint64_t v)
{
    return v & ~(CACHE_PAGE_SIZE - 1ULL);
}

static uint64_t page_up(uint64_t v)
{
    if (v > UINT64_MAX - (CACHE_PAGE_SIZE - 1ULL))
        return UINT64_MAX & ~(CACHE_PAGE_SIZE - 1ULL);
    return (v + CACHE_PAGE_SIZE - 1ULL) & ~(CACHE_PAGE_SIZE - 1ULL);
}

/* --- PAT ----------------------------------------------------------------- */

static void cache_pat_init(void)
{
    g_pat_enabled = false;
    if (!cpu_has_pat())
        return;
    /* Отдельного бита включения PAT в CR4 нет: на CPU с CPUID.PAT таблица
     * активна при включённом страничном режиме. Программируем MSR 0x277. */
    cache_wrmsr(MSR_IA32_PAT, CACHE_PAT_MSR_VALUE);
    g_pat_enabled = true;
}

/* --- MTRR ---------------------------------------------------------------- */

static uint64_t mtrr_chunk_start(uint64_t start)
{
    if (start < CACHE_PAGE_SIZE)
        return 0;
    return page_down(start);
}

/* Размер следующего aligned power-of-two куска [start,end) для MTRR. */
static uint64_t mtrr_chunk_size(uint64_t start, uint64_t end)
{
    uint64_t len, size;

    start = mtrr_chunk_start(start);
    if (start >= end || start >= g_mtrr_addr_limit)
        return 0;
    len = end - start;
    if (len == 0)
        return 0;
    if (start == 0) {
        size = CACHE_PAGE_SIZE;
        while (size <= (len >> 1) && size < g_mtrr_max_range)
            size <<= 1;
    } else {
        size = start & (0ULL - start); /* наибольшее выравнивание базы */
        while (size > len && size > CACHE_PAGE_SIZE)
            size >>= 1;
        if (size > g_mtrr_max_range)
            size = g_mtrr_max_range;
    }
    if (size < CACHE_PAGE_SIZE)
        size = CACHE_PAGE_SIZE;
    if (size > len)
        size = len;
    return size;
}

static uint32_t mtrr_range_chunks(uint64_t start, uint64_t end)
{
    uint32_t n = 0;

    while (start < end) {
        uint64_t s = mtrr_chunk_start(start);
        uint64_t size = mtrr_chunk_size(s, end);

        if (size == 0)
            break;
        start = s + size;
        if (n < 0xFFFFFFFFu)
            n++;
    }
    return n;
}

static void add_hole(uint64_t start, uint64_t end)
{
    if (start >= end || g_hole_count >= CACHE_MAX_HOLES)
        return;
    if (end > g_mtrr_addr_limit)
        end = g_mtrr_addr_limit;
    if (start >= end)
        return;
    start = page_down(start);
    end = page_up(end);
    if (end > g_mtrr_addr_limit)
        end = g_mtrr_addr_limit;
    if (start >= end)
        return;
    g_holes[g_hole_count].start = start;
    g_holes[g_hole_count].end = end;
    g_hole_count++;
}

/* Добавить reserved/MMIO диапазон как UC, исключив из него framebuffer:
 * framebuffer кэшируется отдельно (WC), а не как MMIO/UC. */
static void add_reserved_hole(uint64_t start, uint64_t end)
{
    uint64_t fb_start, fb_end;

    if (start >= end || start >= g_mtrr_addr_limit)
        return;
    if (end < start)
        end = g_mtrr_addr_limit;
    if (end > g_mtrr_addr_limit)
        end = g_mtrr_addr_limit;

    if (g_fb_size != 0) {
        fb_start = page_down(g_fb_base);
        fb_end = page_up(g_fb_base + g_fb_size);
        if (fb_end < g_fb_base)
            fb_end = g_mtrr_addr_limit;
        if (fb_start < end && fb_end > start) {
            if (start < fb_start)
                add_hole(start, fb_start < end ? fb_start : end);
            if (fb_end < end && fb_end > start)
                add_hole(fb_end > start ? fb_end : start, end);
            return;
        }
    }
    add_hole(start, end);
}

static uint64_t hole_score(const cache_hole_t *h)
{
    uint64_t size = h->end - h->start;

    /* Сначала закрываем низкие legacy-дыры (VGA/BIOS), затем мелкие
     * диапазоны: огромные PCI/MMIO-окна (12 ГиБ и т.п.) в 8 MTRR не
     * помещаются и закрываются PAT на уровне маппинга. */
    if (h->end <= 0x100000ULL)
        return (1ULL << 62) + size;
    return (1ULL << 61) - size;
}

static void sort_holes(void)
{
    uint32_t i;

    for (i = 1; i < g_hole_count; i++) {
        cache_hole_t key = g_holes[i];
        uint64_t key_score = hole_score(&key);
        uint32_t j = i;

        while (j > 0 && hole_score(&g_holes[j - 1]) < key_score) {
            g_holes[j] = g_holes[j - 1];
            j--;
        }
        g_holes[j] = key;
    }
}

static void cache_schedule_holes(void)
{
    uint32_t i;

    g_hole_count = 0;
    if (g_regions && g_region_count != 0) {
        for (i = 0; i < g_region_count; i++) {
            uint64_t start, len, end;

            if (g_regions[i].type == MEM_REGION_USABLE)
                continue;
            start = g_regions[i].base;
            len = g_regions[i].length;
            if (start >= g_mtrr_addr_limit || len == 0)
                continue;
            if (len > g_mtrr_addr_limit - start)
                end = g_mtrr_addr_limit;
            else
                end = start + len;
            add_reserved_hole(start, end);
        }
    } else {
        /* Без карты памяти всё равно закрываем legacy VGA/BIOS как UC. */
        add_reserved_hole(0xA0000ULL, 0x100000ULL);
    }
    sort_holes();
}

/* Записать диапазон [start,end) в следующие variable-MTRR слоты.
 * Диапазон раскладывается на aligned power-of-two куски. */
static uint32_t mtrr_emit_range(uint64_t start, uint64_t end, uint32_t type,
                                uint32_t slot, bool *truncated)
{
    while (start < end) {
        uint64_t s = mtrr_chunk_start(start);
        uint64_t size = mtrr_chunk_size(s, end);
        uint32_t base_msr, mask_msr;

        if (size == 0)
            break;
        if (slot >= g_mtrr_vcnt) {
            if (truncated)
                *truncated = true;
            break;
        }
        base_msr = MSR_MTRR_PHYSBASE0 + 2u * slot;
        mask_msr = MSR_MTRR_PHYSMASK0 + 2u * slot;
        cache_wrmsr(base_msr, (s & g_mtrr_addr_mask) | (uint64_t)type);
        cache_wrmsr(mask_msr,
                    (~(size - 1ULL) & g_mtrr_addr_mask) |
                    MTRR_PHYS_MASK_VALID);
        start = s + size;
        slot++;
    }
    return slot;
}

static void mtrr_reprogram(void)
{
    uint64_t flags, cr0, cr0_cached;
    uint32_t i, slot;
    bool truncated = false;
    uint64_t fb_start = 0, fb_end = 0;

    if (!g_mtrr_enabled)
        return;

    cache_schedule_holes();

    if (g_fb_size != 0) {
        fb_start = page_down(g_fb_base);
        fb_end = page_up(g_fb_base + g_fb_size);
        if (fb_end < g_fb_base || fb_end > g_mtrr_addr_limit)
            fb_end = g_mtrr_addr_limit;
    }

    __asm__ volatile("pushfq; popq %0" : "=r"(flags));
    __asm__ volatile("cli" : : : "memory");

    cr0 = cache_read_cr0();
    cr0_cached = cr0;
    /* Отключаем кэш и сбрасываем строки перед сменой MTRR (SDM 11.11). */
    cache_write_cr0((cr0 | (1ULL << 30)) & ~(1ULL << 29)); /* CD=1, NW=0 */
    cache_wbinvd();

    cache_wrmsr(MSR_MTRR_DEF_TYPE, 0ULL); /* E=0, FE=0, default UC */
    for (i = 0; i < g_mtrr_vcnt; i++) {
        cache_wrmsr(MSR_MTRR_PHYSBASE0 + 2u * i, 0ULL);
        cache_wrmsr(MSR_MTRR_PHYSMASK0 + 2u * i, 0ULL);
    }

    slot = 0;
    g_mtrr_skipped = 0;
    if (fb_end > fb_start && g_mtrr_wc_supported) {
        uint32_t need = mtrr_range_chunks(fb_start, fb_end);
        if (need <= g_mtrr_vcnt) {
            slot = mtrr_emit_range(fb_start, fb_end, MTRR_TYPE_WC, slot,
                                   &truncated);
        } else {
            truncated = true;
        }
    }
    for (i = 0; i < g_hole_count; i++) {
        uint32_t need;

        if (slot >= g_mtrr_vcnt)
            break;
        need = mtrr_range_chunks(g_holes[i].start, g_holes[i].end);
        if (need == 0)
            continue;
        if (need > g_mtrr_vcnt - slot) {
            g_mtrr_skipped++;
            continue;
        }
        slot = mtrr_emit_range(g_holes[i].start, g_holes[i].end,
                               MTRR_TYPE_UC, slot, &truncated);
    }
    g_mtrr_used = slot;

    cache_wrmsr(MSR_MTRR_DEF_TYPE, (uint64_t)MTRR_TYPE_WB | MTRR_DEF_E);
    cache_wbinvd();

    cache_write_cr0(cr0_cached);
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory", "cc");

    if (truncated)
        klog_print(KLOG_WARNING,
                   "[cache] MTRR: variable ranges exhausted (%u/%u)\n",
                   g_mtrr_used, g_mtrr_vcnt);
}

static void cache_mtrr_init(void)
{
    uint64_t cap;
    boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;

    g_mtrr_enabled = false;
    g_mtrr_wc_supported = false;
    g_mtrr_vcnt = 0;
    g_mtrr_used = 0;
    g_mtrr_skipped = 0;
    g_regions = 0;
    g_region_count = 0;
    g_fb_base = 0;
    g_fb_size = 0;

    if (!cpu_has_mtrr())
        return;
    {
        uint32_t bits = cpu_phys_addr_bits();

        if (bits < 32u)
            bits = 32u;
        if (bits > 52u)
            bits = 52u;
        g_mtrr_addr_mask = ((1ULL << bits) - 1ULL) & ~0xFFFULL;
        g_mtrr_addr_limit = 1ULL << bits;
        g_mtrr_max_range = 1ULL << (bits - 1u);
    }
    cap = cache_rdmsr(MSR_MTRR_CAP);
    g_mtrr_vcnt = (uint32_t)(cap & 0xFFu);
    if (g_mtrr_vcnt > CACHE_MAX_VAR)
        g_mtrr_vcnt = CACHE_MAX_VAR;
    g_mtrr_wc_supported = (cap & MTRR_CAP_WC) != 0;
    if (g_mtrr_vcnt == 0 && !g_mtrr_wc_supported) {
        /* MTRR есть, но нет переменных диапазонов: всё равно включаем
         * default WB (исправляет состояние E=0 после сброса). */
        g_mtrr_vcnt = 0;
    }

    if (bi->magic == BOOTINFO_MAGIC) {
        if (bi->memmap_version == MEMMAP_VERSION &&
            bi->memmap_addr != 0 && bi->memmap_count > 0 &&
            bi->memmap_count <= MEMMAP_MAX_ENTRIES) {
            g_regions = (const mem_region_t *)(uintptr_t)bi->memmap_addr;
            g_region_count = bi->memmap_count;
        }
        if (bi->fb.pitch != 0 && bi->fb.height != 0 &&
            (bi->fb.addr != 0 || bi->fb_addr_hi != 0)) {
            uint64_t base = (uint64_t)bi->fb.addr |
                            ((uint64_t)bi->fb_addr_hi << 32);
            uint64_t size = (uint64_t)bi->fb.pitch * (uint64_t)bi->fb.height;
            if (base != 0 && size != 0) {
                g_fb_base = base;
                g_fb_size = size;
            }
        }
    }

    g_mtrr_enabled = true;
    mtrr_reprogram();
    if (g_mtrr_enabled)
        klog_print(KLOG_INFO,
                   "[cache] MTRR enabled: default=WB ranges=%u/%u skipped=%u fb=%s\n",
                   g_mtrr_used, g_mtrr_vcnt, g_mtrr_skipped,
                   (g_fb_size != 0 && g_mtrr_wc_supported) ? "WC" :
                   (g_fb_size != 0 ? "PAT-WC" : "none"));
}

void cache_init(void)
{
    cache_pat_init();
    if (g_pat_enabled)
        klog_print(KLOG_INFO,
                   "[cache] PAT configured: WB/WT/UC-/UC, WC index4\n");
    else
        klog_print(KLOG_WARNING, "[cache] PAT unsupported\n");
    cache_mtrr_init();
}

void cache_set_framebuffer(uint64_t base, uint64_t size)
{
    if (base == 0 || size == 0)
        return;
    g_fb_base = base;
    g_fb_size = size;
    if (!g_mtrr_enabled)
        return;
    mtrr_reprogram();
    klog_print(KLOG_INFO,
               "[cache] MTRR updated for framebuffer 0x%llx+0x%llx (%s)\n",
               (unsigned long long)base, (unsigned long long)size,
               g_mtrr_wc_supported ? "WC" : "PAT-WC");
}

bool cache_mtrr_enabled(void)
{
    return g_mtrr_enabled;
}

bool cache_pat_enabled(void)
{
    return g_pat_enabled;
}

uint32_t cache_mtrr_var_count(void)
{
    return g_mtrr_vcnt;
}
