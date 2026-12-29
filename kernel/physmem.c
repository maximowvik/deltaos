/* kernel/physmem.c — физический аллокатор страниц (TODO 1.2.1).
 *
 * Bitmap-аллокатор поверх 64-битной карты памяти из boot_info: каждый бит —
 * одна 4 KiB страница от PHYS_BASE_ADDR (1 MiB). Все страницы сначала
 * помечаются занятыми, затем usable-регионы карты освобождаются;
 * образ ядра и сам bitmap резервируются явно. Аллокатор не выделяет
 * страницы ниже 1 MiB и не трогает MMIO/ACPI — они не usable в карте.
 *
 * Файл не содержит обращений к железу (без asm и I/O), поэтому
 * tests/test_physmem.c собирает его на хосте как есть. */

#include "physmem.h"
#include "spinlock.h"

/* SMP-001: единый рекурсивный лок bitmap-аллокатора. */
static spinlock_t g_phys_lock = SPINLOCK_INIT;

extern char _bootstrap_stack_end;

static uint8_t *g_bitmap;
static uint32_t g_bitmap_bytes;
static uint32_t g_total_pages;
static uint32_t g_free_pages;
static uint32_t g_usable_pages;
static uint32_t g_scan_hint;
static uint64_t g_installed_bytes;
static bool g_ready;

static uint32_t bitmap_bytes_for(uint32_t total_pages)
{
    /* Округление вверх без переполнения total_pages+7 (VM-006). */
    return (total_pages / 8u) + ((total_pages % 8u) ? 1u : 0u);
}

/* Конец региона в 64 битах (без 32-битной обрезки; защита от переполнения). */
static uint64_t region_end(const mem_region_t *r)
{
    if (r->length > UINT64_MAX - r->base)
        return UINT64_MAX;
    return r->base + r->length;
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

static void reserve_range(uint64_t start, uint64_t end)
{
    uint64_t managed_end;
    uint32_t first, last, i;

    if (end <= start || end <= PHYS_BASE_ADDR)
        return;
    managed_end = PHYS_BASE_ADDR + (uint64_t)g_total_pages * PHYS_PAGE_SIZE;
    if (start >= managed_end)
        return;
    if (start < PHYS_BASE_ADDR)
        start = PHYS_BASE_ADDR;

    first = (uint32_t)((start - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
    if ((start - PHYS_BASE_ADDR) % PHYS_PAGE_SIZE != 0 && first > 0)
        first--;
    if (end > managed_end)
        end = managed_end;
    {
        uint64_t delta = end - PHYS_BASE_ADDR;
        /* last = ceil(delta / PAGE) без переполнения delta+PAGE-1. */
        last = (uint32_t)(delta / PHYS_PAGE_SIZE);
        if (delta % PHYS_PAGE_SIZE != 0u)
            last++;
    }
    if (last > g_total_pages)
        last = g_total_pages;
    for (i = first; i < last; i++)
        page_set_used(i);
}

void physmem_init_regions(const mem_region_t *regions, uint32_t count,
                          uint64_t kernel_start, uint64_t kernel_end,
                          uint64_t bitmap_phys,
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
    g_usable_pages = 0;
    g_scan_hint = 0;
    g_installed_bytes = 0;

    if (!regions || !bitmap)
        return;

    /* Верх управляемой памяти — конец самого верхнего usable-региона
     * не ниже 1 MiB. Регионы ниже 1 MiB игнорируются целиком. */
    for (i = 0; i < count; i++) {
        uint64_t end;
        if (regions[i].type != MEM_REGION_USABLE)
            continue;
        if (regions[i].length > UINT64_MAX - g_installed_bytes)
            g_installed_bytes = UINT64_MAX;
        else
            g_installed_bytes += regions[i].length;
        end = region_end(&regions[i]);
        if (end <= PHYS_BASE_ADDR)
            continue;
        any_usable = true;
        if (end > top)
            top = end;
    }
    if (!any_usable || top <= PHYS_BASE_ADDR)
        return;

    {
        uint64_t span_pages = (top - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE;
        if (span_pages > 0xFFFFFFFFULL)
            span_pages = 0xFFFFFFFFULL;
        g_total_pages = (uint32_t)span_pages;
    }
    /* Управляемая память не шире буфера bitmap: вызывающий мог положить
     * bitmap в регион ниже самого верхнего (physmem_init), тогда верх
     * здесь выше, но страниц всё равно не больше, чем влезает в буфер. */
    {
        uint64_t cap_pages = (uint64_t)bitmap_capacity * 8u;
        if ((uint64_t)g_total_pages > cap_pages)
            g_total_pages = cap_pages > 0xFFFFFFFFULL
                                ? 0xFFFFFFFFu
                                : (uint32_t)cap_pages;
    }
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
        if ((start - PHYS_BASE_ADDR) % PHYS_PAGE_SIZE != 0 && first > 0)
            first--;
        last = (uint32_t)((end - PHYS_BASE_ADDR + PHYS_PAGE_SIZE - 1u) /
                          PHYS_PAGE_SIZE);
        if (last > g_total_pages)
            last = g_total_pages;
        for (p = first; p < last; p++)
            page_set_free_raw(p);
    }

    g_usable_pages = 0;
    for (i = 0; i < g_total_pages; i++)
        if (!page_is_used(i))
            g_usable_pages++;

    /* Ядро и сам bitmap никогда не отдаём аллокатором. */
    if (kernel_end > kernel_start)
        reserve_range(kernel_start, kernel_end);
    if (bitmap_phys != 0)
        reserve_range(bitmap_phys,
                      bitmap_phys + (uint64_t)g_bitmap_bytes);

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
    uint64_t kernel_start = 0, kernel_end = 0;
    uint64_t total_memory = 0;
    uint64_t top = PHYS_BASE_ADDR;
    uint32_t total_pages, bitmap_bytes, i;
    uint64_t bitmap_phys = 0;
    bool placed = false;

    if (info->magic != BOOTINFO_MAGIC)
        return false;

    kernel_start = info->kernel_mem_start;
    kernel_end = info->kernel_mem_end;
    {
        uint64_t link_end = (uint64_t)(uintptr_t)&_bootstrap_stack_end;
        if (link_end > kernel_end)
            kernel_end = link_end;
    }
    total_memory = (uint64_t)info->total_memory |
                   ((uint64_t)info->total_memory_hi << 32);

    if (info->memmap_version == MEMMAP_VERSION &&
        info->memmap_addr != 0 && info->memmap_count > 0 &&
        info->memmap_count <= MEMMAP_MAX_ENTRIES)
    {
        regions = (const mem_region_t *)(uintptr_t)info->memmap_addr;
        count = info->memmap_count;
    }
    else if (total_memory > 2048u) /* хоть что-то выше 1 MiB */
    {
        /* Fallback для загрузчиков без карты памяти: считаем память
         * одним континуумом от 1 MiB (сумма usable из E820/GetMemoryMap
         * может слегка завышать верх — приемлемо только как запасной путь). */
        fallback_region.base = PHYS_BASE_ADDR;
        fallback_region.length = total_memory;
        fallback_region.type = MEM_REGION_USABLE;
        fallback_region.reserved = 0;
        regions = &fallback_region;
        count = 1;
    }
    else
    {
        return false;
    }

    /* Самый верхний usable-регион и его конец (для полного размера RAM). */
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

    {
        uint64_t span_pages = (top - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE;
        if (span_pages > 0xFFFFFFFFULL)
            span_pages = 0xFFFFFFFFULL;
        total_pages = (uint32_t)span_pages;
    }
    bitmap_bytes = bitmap_bytes_for(total_pages);
    if (bitmap_bytes == 0)
        return false;

    /* Bitmap кладём в конец самого высокого usable-региона ниже 4 GiB:
     * boot-таблицы страниц identity-картируют первые 4 GiB, а полная
     * карта RAM (включая >4 GiB) строится уже после physmem_init() в
     * vmem_init(). Если региона ниже 4 GiB нет — пробуем верхний регион
     * (он должен быть уже отображён загрузчиком). */
    for (int pass = 0; pass < 2 && !placed; pass++) {
        uint64_t best_top = 0, best_start = 0;
        for (i = 0; i < count; i++) {
            uint64_t start, end, cand;
            if (regions[i].type != MEM_REGION_USABLE)
                continue;
            end = region_end(&regions[i]);
            if (end <= PHYS_BASE_ADDR)
                continue;
            if (pass == 0 && end > 0x100000000ULL)
                continue;
            start = regions[i].base;
            if (start < PHYS_BASE_ADDR)
                start = PHYS_BASE_ADDR;
            cand = (end - bitmap_bytes) & ~(uint64_t)(PHYS_PAGE_SIZE - 1u);
            if (cand < start ||
                cand + bitmap_bytes > end)
                continue;
            if (end > best_top) {
                best_top = end;
                best_start = start;
                bitmap_phys = cand;
            }
        }
        (void)best_start;
        if (best_top != 0)
            placed = true;
    }
    if (!placed)
        return false;

    physmem_init_regions(regions, count, kernel_start, kernel_end,
                         bitmap_phys, (uint8_t *)(uintptr_t)bitmap_phys,
                         bitmap_bytes);
    /* RAM-диск с образом загрузочного ISO (BIOS/Ventoy): его страницы
     * должны оставаться занятыми до конца работы системы. */
    if (g_ready && info->ramdisk_size != 0 &&
        (info->ramdisk_addr_lo != 0 || info->ramdisk_addr_hi != 0)) {
        uint64_t rd_base = (uint64_t)info->ramdisk_addr_lo |
                           ((uint64_t)info->ramdisk_addr_hi << 32);
        uint64_t rd_size = info->ramdisk_size;
        if (rd_base != 0 && rd_size <= UINT64_MAX - rd_base)
            reserve_range(rd_base, rd_base + rd_size);
    }
    return g_ready;
}

bool physmem_ready(void)
{
    return g_ready;
}

static uint64_t alloc_pages_locked(uint32_t count)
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
            return alloc_pages_locked(count);
        }
        return 0;
    }

    for (i = run_start; i < run_start + count; i++)
        page_set_used(i);
    g_free_pages -= count;
    g_scan_hint = run_start + count;
    if (g_scan_hint > g_total_pages)
        g_scan_hint = g_total_pages;
    return PHYS_BASE_ADDR + (uint64_t)run_start * PHYS_PAGE_SIZE;
}

uint64_t alloc_pages(uint32_t count)
{
    uint32_t lf = spin_lock_irqsave(&g_phys_lock);
    uint64_t p = alloc_pages_locked(count);
    spin_unlock_irqrestore(&g_phys_lock, lf);
    return p;
}

uint64_t alloc_page(void)
{
    return alloc_pages(1u);
}

static void free_pages_locked(uint64_t phys, uint32_t count)
{
    uint32_t first, i;

    if (!g_ready || phys < PHYS_BASE_ADDR)
        return;
    if (((phys - PHYS_BASE_ADDR) % PHYS_PAGE_SIZE) != 0)
        return;
    if ((phys - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE > 0xFFFFFFFFULL)
        return;
    first = (uint32_t)((phys - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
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

void free_pages(uint64_t phys, uint32_t count)
{
    uint32_t lf = spin_lock_irqsave(&g_phys_lock);
    free_pages_locked(phys, count);
    spin_unlock_irqrestore(&g_phys_lock, lf);
}

void free_page(uint64_t phys)
{
    free_pages(phys, 1u);
}

static void physmem_reserve_locked(uint64_t start, uint64_t end)
{
    uint64_t managed_end;
    uint32_t first, last, i;

    if (!g_ready || end <= start)
        return;
    managed_end = PHYS_BASE_ADDR + (uint64_t)g_total_pages * PHYS_PAGE_SIZE;
    if (end <= PHYS_BASE_ADDR || start >= managed_end)
        return;
    if (start < PHYS_BASE_ADDR)
        start = PHYS_BASE_ADDR;
    if (end > managed_end)
        end = managed_end;
    first = (uint32_t)((start - PHYS_BASE_ADDR) / PHYS_PAGE_SIZE);
    {
        uint64_t delta = end - PHYS_BASE_ADDR;
        last = (uint32_t)(delta / PHYS_PAGE_SIZE);
        if (delta % PHYS_PAGE_SIZE != 0u)
            last++;
    }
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

void physmem_reserve(uint64_t start, uint64_t end)
{
    uint32_t lf = spin_lock_irqsave(&g_phys_lock);
    physmem_reserve_locked(start, end);
    spin_unlock_irqrestore(&g_phys_lock, lf);
}

uint32_t physmem_total_pages(void)
{
    return g_total_pages;
}

uint64_t physmem_installed_bytes(void)
{
    return g_ready ? g_installed_bytes : 0;
}

uint32_t physmem_free_pages(void)
{
    return g_ready ? g_free_pages : 0;
}

uint32_t physmem_usable_pages(void)
{
    return g_ready ? g_usable_pages : 0;
}

uint32_t physmem_used_pages(void)
{
    return g_ready ? (g_usable_pages >= g_free_pages
                          ? g_usable_pages - g_free_pages
                          : 0u) : 0u;
}
