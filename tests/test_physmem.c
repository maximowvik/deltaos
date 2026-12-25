/* tests/test_physmem.c — host-тест физического аллокатора (пункт 1.2.1 TODO).
 *
 * Собирает kernel/physmem.c на хосте (make test-physmem) и проверяет
 * physmem_init_regions()/alloc_page()/free_page() на фейковой карте
 * памяти: usable-регионы, дыры, резерв ядра, исчерпание, двойной free.
 * Адреса «физической памяти» здесь — просто числа, не разыменовываются. */

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kernel/physmem.h"

/* Буфер bitmap на хосте (в ядре он лежит в конце верхнего региона RAM). */
static uint8_t bitmap_buf[8192];

/* Символ линкера ядра, используемый physmem_init(); host-тест вызывает
 * только physmem_init_regions(), но объект physmem.c ссылается на него. */
char _bootstrap_stack_end;

static void test_basic_alloc_free(void);
static void test_holes_and_reserved(void);
static void test_exhaustion(void);
static void test_double_and_bogus_free(void);
static void test_reinit_and_empty(void);
static void test_bitmap_too_small(void);

/* Базовая карта: usable [0,0x9FC00) ниже 1 MiB (игнорируется),
 * usable [1 MiB, 3 MiB), reserved [3 MiB, 4 MiB), usable [4 MiB, 6 MiB).
 * Управляемая память: [1 MiB, 6 MiB) = 1280 страниц. */
static const mem_region_t basic_map[] = {
    {0x000000u, 0x9FC00u, MEM_REGION_USABLE, 0u},
    {0x100000u, 0x200000u, MEM_REGION_USABLE, 0u},
    {0x300000u, 0x100000u, MEM_REGION_RESERVED, 0u},
    {0x400000u, 0x200000u, MEM_REGION_USABLE, 0u},
};
#define BASIC_COUNT (sizeof(basic_map) / sizeof(basic_map[0]))

static void init_basic(void)
{
    memset(bitmap_buf, 0xAA, sizeof(bitmap_buf));
    /* Ядро: [1 MiB, 1 MiB + 64 KiB) = первые 16 страниц заняты. */
    physmem_init_regions(basic_map, BASIC_COUNT,
                         0x100000u, 0x110000u, 0,
                         bitmap_buf, sizeof(bitmap_buf));
}

int main(void)
{
    test_basic_alloc_free();
    test_holes_and_reserved();
    test_exhaustion();
    test_double_and_bogus_free();
    test_reinit_and_empty();
    test_bitmap_too_small();
    puts("Physmem tests passed");
    return 0;
}

static void test_basic_alloc_free(void)
{
    uint32_t p1, p2, block;

    init_basic();
    assert(physmem_ready());
    /* 1280 страниц всего; usable выше 1 MiB: 512 + 512 = 1024,
     * минус 16 страниц ядра = 1008 свободных. */
    assert(physmem_total_pages() == 1280u);
    assert(physmem_free_pages() == 1008u);
    assert(physmem_usable_pages() == 1024u);
    assert(physmem_used_pages() == 16u);

    p1 = alloc_page();
    assert(p1 == 0x110000u); /* сразу после зарезервированного ядра */
    p2 = alloc_page();
    assert(p2 == 0x111000u);
    assert(physmem_free_pages() == 1006u);

    free_page(p1);
    assert(physmem_free_pages() == 1007u);
    /* Освобождённая страница переиспользуется (первая подходящая). */
    assert(alloc_page() == p1);

    block = alloc_pages(4u);
    assert(block >= 0x100000u);
    assert(block % PHYS_PAGE_SIZE == 0u);
    assert(physmem_free_pages() == 1002u);
    free_pages(block, 4u);
    assert(physmem_free_pages() == 1006u);
    assert(alloc_pages(4u) == block);

    printf("basic alloc/free: OK (first pages 0x%lx, block 0x%lx)\n",
           (unsigned long)p1, (unsigned long)block);
}

static void test_holes_and_reserved(void)
{
    uint32_t allocated = 0;
    uint32_t p;

    init_basic();
    /* Выделяем все доступные страницы по одной: ни одна не должна
     * попасть ниже 1 MiB, в reserved-дыру [3 MiB, 4 MiB) или в ядро. */
    while ((p = alloc_page()) != 0) {
        assert(p >= PHYS_BASE_ADDR);
        assert(p % PHYS_PAGE_SIZE == 0u);
        assert(p < 0x300000u || p >= 0x400000u);
        assert(p < 0x100000u || p >= 0x110000u);
        assert(p < 0x600000u);
        allocated++;
        assert(allocated <= 1008u);
    }
    assert(allocated == 1008u);
    assert(physmem_free_pages() == 0u);
    assert(alloc_pages(1u) == 0u);
    printf("holes/reserved: OK (%lu pages handed out, none in holes)\n",
           (unsigned long)allocated);
}

static void test_exhaustion(void)
{
    uint32_t block;

    init_basic();
    /* Больше свободных страниц одним блоком нет. */
    assert(alloc_pages(1009u) == 0u);
    assert(alloc_pages(0u) == 0u);
    /* Два непрерывных отрезка по 512 страниц разделены reserved-дырой:
     * блок из 513 подряд страниц не помещается нигде. */
    assert(alloc_pages(513u) == 0u);

    block = alloc_pages(512u);
    /* В [0x110000, 3 MiB) свободно лишь 496 страниц (до reserved-дыры),
     * поэтому первый подходящий отрезок — второй регион с 4 MiB. */
    assert(block == 0x400000u);
    printf("exhaustion: OK (512-page block at 0x%lx)\n",
           (unsigned long)block);
}

static void test_double_and_bogus_free(void)
{
    uint32_t p, free_before;

    init_basic();
    p = alloc_page();
    assert(p != 0u);
    free_page(p);
    free_before = physmem_free_pages();
    /* Повторный free той же страницы — no-op, счётчик не растёт. */
    free_page(p);
    assert(physmem_free_pages() == free_before);
    /* Мусорные адреса игнорируются без падений и изменения состояния. */
    free_page(0u);
    free_page(0x1000u);                  /* ниже 1 MiB */
    free_page(0x100001u);                /* не выровнен */
    free_page(0x600000u);                /* ровно за верхом */
    free_page(0xFFFFF000u);              /* далеко за верхом */
    free_pages(0x100000u - PHYS_PAGE_SIZE, 8u); /* частично ниже базы */
    assert(physmem_free_pages() == free_before);
    assert(physmem_free_pages() == 1008u);
    printf("double/bogus free: OK\n");
}

static void test_reinit_and_empty(void)
{
    static const mem_region_t low_only[] = {
        {0x0u, 0x9FC00u, MEM_REGION_USABLE, 0u}, /* всё ниже 1 MiB */
    };
    static const mem_region_t reserved_only[] = {
        {0x100000u, 0x400000u, MEM_REGION_RESERVED, 0u},
    };

    /* Пустая карта / карта без usable выше 1 MiB: не готово, alloc = 0. */
    physmem_init_regions(basic_map, 0, 0, 0, 0,
                         bitmap_buf, sizeof(bitmap_buf));
    assert(!physmem_ready());
    assert(alloc_page() == 0u);

    physmem_init_regions(low_only, 1, 0, 0, 0,
                         bitmap_buf, sizeof(bitmap_buf));
    assert(!physmem_ready());
    assert(physmem_total_pages() == 0u);

    physmem_init_regions(reserved_only, 1, 0, 0, 0,
                         bitmap_buf, sizeof(bitmap_buf));
    assert(!physmem_ready());
    assert(alloc_pages(4u) == 0u);

    /* Повторная инициализация сбрасывает состояние полностью. */
    init_basic();
    assert(physmem_free_pages() == 1008u);
    assert(alloc_page() == 0x110000u);
    init_basic();
    assert(physmem_free_pages() == 1008u);
    printf("reinit/empty: OK\n");
}

static void test_bitmap_too_small(void)
{
    /* 1280 страниц требуют 160 байт bitmap; буфер в 8 байт управляет
     * только первыми 64 страницами (семантика physmem_init_regions:
     * память не шире буфера), остальные недоступны, но не падают. */
    physmem_init_regions(basic_map, BASIC_COUNT,
                         0x100000u, 0x110000u, 0, bitmap_buf, 8u);
    assert(physmem_ready());
    assert(physmem_total_pages() == 64u);
    /* 64 страницы минус 16 зарезервированных ядром. */
    assert(physmem_free_pages() == 48u);
    assert(alloc_page() == 0x110000u);
    printf("bitmap clamp: OK\n");
}
