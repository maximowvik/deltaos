/* kernel/physmem.c — физический аллокатор страниц (TODO 1.2.1).
 *
 * Bitmap-аллокатор поверх карты памяти из boot_info: каждый бит —
 * одна 4 KiB страница от PHYS_BASE_ADDR (1 MiB). Все страницы сначала
 * помечаются занятыми, затем usable-регионы карты освобождаются;
 * образ ядра и сам bitmap резервируются явно. Аллокатор не выделяет
 * страницы ниже 1 MiB и не трогает MMIO/ACPИ — они не usable в карте.
 *
 * Файл не содержит обращений к железу (без asm и I/O), поэтому
 * tests/test_physmem.c собирает его на хосте как есть. */

#include "physmem.h"

static uint8_t *g_bitmap;
static uint32_t g_bitmap_bytes;
static uint32_t g_total_pages;
static uint32_t g_free_pages;
static uint32_t g_scan_hint;
static bool g_ready;

static uint32_t bitmap_bytes_for(uint32_t total_pages)
{
    return (total_pages + 7u) / 8u;
}

/* Конец региона в 64 битах с обрезкой до 4 GiB (адреса обрезал загрузчик,
 * но base+length может переполнить 32 бита). */
static uint64_t region_end(const mem_region_t *r)
{
    uint64_t end = (uint64_t)r->base + (uint64_t)r->length;
    if (end > 0x100000000ULL)
        end = 0x100000000ULL;
    return end;
}

static void page_set_used(uint32_t idx)
{
    g_bitmap[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
}

static void page_set_free_raw(uint32_t idx)
{
    g_bitmap[idx >> 3] &= (uint8_t)~(1u << (idx & 7u));
}

static bool page_is_used(uint32_t idx)
{
    return (g_bitmap[idx >> 3] >> (idx & 7u)) & 1u;
}

/* Пометить диапазон [start, end) занятым (страницы, пересекающиеся
 * с диапазоном; start/end выравниваются наружу к границам страниц).
 * end — 64-битный: bitmap у верха RAM может кончаться ровно в 4 GiB. */
static void reserve_range(uint32_t start, uint64_t end)
{
    uint32_t first, last, i;
    uint64_t managed_end = (uint64_t)PHYS_BASE_ADDR +
                           (uint64_t)g_total_pages * PHYS_PAGE_SIZE;

    if (end <= start || end <= PHYS_BASE_ADDR || (uint64_t)start >= managed_end)
        return;
    if (start < PHYS_BASE_ADDR)
        start = PHYS_BASE_ADDR;
    first = (start - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE;
    if (start % PHYS_PAGE_SIZE != 0 && first > 0)
        first--; /* диапазон начался не с границы страницы */
    last = (uint32_t)((end - PHYS_BASE_ADDR + PHYS_PAGE_SIZE - 1u) /
                      PHYS_PAGE_SIZE);
    if (last > g_total_pages)
        last = g_total_pages;
    for (i = first; i < last; i++)
        page_set_used(i);
}

void physmem_init_regions(const mem_region_t *regions, uint32_t count,
                            uint32_t kernel_start, uint32_t kernel_end,
                            uint32_t bitmap_phys,
                            uint8_t *bitmap, uint32_t bitmap_capacity)
{
    uint64_t top = PHYS_BASE_ADDR;
    uint32_t i;
    bool any_usable = false;

    g_ready = false;
    g_bitmap = 0;
    g_bitmap_bytes = 0;
    g_total_pages = 0;
    g_free_pages = 0;
    g_scan_hint = 0;

    if (!regions || !bitmap)
        return;

    /* Верх управляемой памяти — конец самого верхнего usable-региона
     * не ниже 1 MiB. Регионы ниже 1 MiB игнорируются целиком. */
    for (i = 0; i < count; i++) {
        uint64_t end;
        if (regions[i].type != MEM_REGION_USABLE)
            continue;
        end = region_end(&regions[i]);
        if (end <= PHYS_BASE_ADDR)
            continue;
        any_usable = true;
        if (end > top)
            top = end;
    }
    if (!any_usable || top <= PHYS_BASE_ADDR)
        return;

    g_total_pages = (uint32_t)((top - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
    /* Управляемая память не шире буфера bitmap: вызывающий мог положить
     * bitmap в регион ниже самого верхнего (physmem_init), тогда верх
     * здесь выше, но страниц всё равно не больше, чем влезает в буфер. */
    if (g_total_pages > bitmap_capacity * 8u)
        g_total_pages = bitmap_capacity * 8u;
    g_bitmap_bytes = bitmap_bytes_for(g_total_pages);
    if (g_bitmap_bytes == 0 || g_bitmap_bytes > bitmap_capacity)
        return; /* буфер bitmap слишком мал: оставаться не готовым */

    g_bitmap = bitmap;
    for (i = 0; i < g_bitmap_bytes; i++)
        g_bitmap[i] = 0xFFu; /* всё занято по умолчанию */

    /* Освободить usable-регионы выше 1 MiB. */
    for (i = 0; i < count; i++) {
        uint64_t start, end;
        uint32_t first, last, p;

        if (regions[i].type != MEM_REGION_USABLE)
            continue;
        start = regions[i].base;
        end = region_end(&regions[i]);
        if (end <= PHYS_BASE_ADDR)
            continue;
        if (start < PHYS_BASE_ADDR)
            start = PHYS_BASE_ADDR;
        first = (uint32_t)((start - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
        if (start % PHYS_PAGE_SIZE != 0 && first > 0)
            first--;
        last = (uint32_t)((end - PHYS_BASE_ADDR + PHYS_PAGE_SIZE - 1u) /
                          PHYS_PAGE_SIZE);
        if (last > g_total_pages)
            last = g_total_pages;
        for (p = first; p < last; p++)
            page_set_free_raw(p);
    }

    /* Ядро и сам bitmap никогда не отдаём аллокатором. */
    if (kernel_end > kernel_start)
        reserve_range(kernel_start, kernel_end);
    if (bitmap_phys != 0)
        reserve_range(bitmap_phys,
                      (uint64_t)bitmap_phys + g_bitmap_bytes);

    g_free_pages = 0;
    for (i = 0; i < g_total_pages; i++)
        if (!page_is_used(i))
            g_free_pages++;

    g_ready = true;
}

bool physmem_init(void)
{
    boot_info_t *info = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
    static mem_region_t fallback_region;
    const mem_region_t *regions = 0;
    uint32_t count = 0;
    uint32_t kernel_start = 0, kernel_end = 0;
    uint64_t top = PHYS_BASE_ADDR;
    uint32_t total_pages, bitmap_bytes, bitmap_phys, i;
    bool placed = false;

    if (info->magic != BOOTINFO_MAGIC)
        return false;

    kernel_start = info->kernel_mem_start;
    kernel_end = info->kernel_mem_end;

    if (info->memmap_version == MEMMAP_VERSION &&
        info->memmap_addr != 0 && info->memmap_count > 0 &&
        info->memmap_count <= MEMMAP_MAX_ENTRIES)
    {
        regions = (const mem_region_t *)(uintptr_t)info->memmap_addr;
        count = info->memmap_count;
    }
    else if (info->total_memory > 2048u) /* хоть что-то выше 1 MiB */
    {
        /* Fallback для загрузчиков без карты памяти: считаем память
         * одним континуумом от 1 MiB (сумма usable из E820/GetMemoryMap
         * может слегка завышать верх — приемлемо только как запасной путь). */
        fallback_region.base = PHYS_BASE_ADDR;
        fallback_region.length =
            info->total_memory > 0xFFFFF000u ? 0xFFFFF000u :
                                               info->total_memory;
        fallback_region.type = MEM_REGION_USABLE;
        regions = &fallback_region;
        count = 1;
    }
    else
    {
        return false;
    }

    /* Самы верхний usable-регион и его конец. */
    for (i = 0; i < count; i++) {
        uint64_t end;
        if (regions[i].type != MEM_REGION_USABLE)
            continue;
        end = region_end(&regions[i]);
        if (end > top)
            top = end;
    }
    if (top <= PHYS_BASE_ADDR)
        return false;

    /* Bitmap кладём в конец самого верхнего usable-региона. Если туда
     * не помещается (регион слишком мал), опускаем верх до конца
     * следующего usable-региона ниже и повторяем. */
    while (!placed && top > PHYS_BASE_ADDR) {
        uint64_t region_start = 0;
        uint64_t next_top = PHYS_BASE_ADDR;
        bool found = false;

        for (i = 0; i < count; i++) {
            uint64_t start, end;
            if (regions[i].type != MEM_REGION_USABLE)
                continue;
            end = region_end(&regions[i]);
            if (end == top) {
                start = regions[i].base;
                if (start < PHYS_BASE_ADDR)
                    start = PHYS_BASE_ADDR;
                region_start = start;
                found = true;
            }
            else if (end > PHYS_BASE_ADDR && end < top && end > next_top)
            {
                next_top = end; /* кандидат на следующий верх */
            }
        }
        if (!found)
            return false;

        total_pages = (uint32_t)((top - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
        bitmap_bytes = bitmap_bytes_for(total_pages);
        if (bitmap_bytes == 0)
            return false;
        /* bitmap_phys: выровнять вниз конец региона под размер bitmap. */
        bitmap_phys = (uint32_t)(top - bitmap_bytes) &
                      ~(PHYS_PAGE_SIZE - 1u);
        if (bitmap_phys >= region_start &&
            (uint64_t)bitmap_phys + bitmap_bytes <= top)
        {
            placed = true;
        }
        else
        {
            top = next_top; /* пробуем следующий регион ниже */
        }
    }
    if (!placed)
        return false;

    physmem_init_regions(regions, count, kernel_start, kernel_end,
                         bitmap_phys, (uint8_t *)(uintptr_t)bitmap_phys,
                         bitmap_bytes);
    return g_ready;
}

bool physmem_ready(void)
{
    return g_ready;
}

uint32_t alloc_pages(uint32_t count)
{
    uint32_t i, run_start = 0, run_len = 0;

    if (!g_ready || count == 0 || count > g_free_pages)
        return 0;

    for (i = g_scan_hint; i < g_total_pages; i++) {
        if (!page_is_used(i)) {
            if (run_len == 0)
                run_start = i;
            if (++run_len == count)
                break;
        }
        else
        {
            run_len = 0;
        }
    }
    if (run_len != count) {
        /* Скан с подсказки не дал результата — попробовать сначала. */
        if (g_scan_hint != 0) {
            g_scan_hint = 0;
            return alloc_pages(count);
        }
        return 0;
    }

    for (i = run_start; i < run_start + count; i++)
        page_set_used(i);
    g_free_pages -= count;
    g_scan_hint = run_start + count;
    if (g_scan_hint > g_total_pages)
        g_scan_hint = g_total_pages;
    return PHYS_BASE_ADDR + run_start * PHYS_PAGE_SIZE;
}

uint32_t alloc_page(void)
{
    return alloc_pages(1u);
}

void free_pages(uint32_t phys, uint32_t count)
{
    uint32_t first, i;

    if (!g_ready || phys < PHYS_BASE_ADDR)
        return;
    if ((phys - PHYS_BASE_ADDR) % PHYS_PAGE_SIZE != 0)
        return;
    first = (phys - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE;
    if (first >= g_total_pages)
        return;
    if (count > g_total_pages - first)
        count = g_total_pages - first;

    for (i = first; i < first + count; i++) {
        if (page_is_used(i)) {
            page_set_free_raw(i);
            g_free_pages++;
        }
    }
    if (first < g_scan_hint)
        g_scan_hint = first;
}

void free_page(uint32_t phys)
{
    free_pages(phys, 1u);
}

void physmem_reserve(uint32_t start, uint32_t end)
{
    uint32_t first, last, i;
    uint64_t managed_end;

    if (!g_ready || end <= start)
        return;
    managed_end = (uint64_t)PHYS_BASE_ADDR +
                  (uint64_t)g_total_pages * PHYS_PAGE_SIZE;
    if (end <= PHYS_BASE_ADDR || (uint64_t)start >= managed_end)
        return;
    if (start < PHYS_BASE_ADDR)
        start = PHYS_BASE_ADDR;
    first = (start - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE;
    last = (uint32_t)(((uint64_t)end - PHYS_BASE_ADDR + PHYS_PAGE_SIZE - 1u) /
                      PHYS_PAGE_SIZE);
    if (last > g_total_pages)
        last = g_total_pages;
    for (i = first; i < last; i++) {
        if (!page_is_used(i)) {
            page_set_used(i);
            if (g_free_pages > 0)
                g_free_pages--;
        }
    }
}

uint32_t physmem_total_pages(void)
{
    return g_total_pages;
}

uint32_t physmem_free_pages(void)
{
    return g_ready ? g_free_pages : 0;
}

uint32_t physmem_used_pages(void)
{
    return g_ready ? (g_total_pages - g_free_pages) : 0;
}
