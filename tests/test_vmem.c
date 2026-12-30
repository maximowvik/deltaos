/* tests/test_vmem.c — host-тест виртуальной памяти и CoW (пункт 1.2.2 TODO).
 *
 * Собирает kernel/vmem.c на хосте (make test-vmem) поверх фейковой RAM:
 * физический адрес кадра — просто индекс*4096 в статическом массиве,
 * callback'и имитируют alloc_page/free_page и identity-указатели ядра.
 * Проверяются map_memory()/unmap_memory(), их диапазоны, таблицы страниц,
 * refcount'ы и все пути copy-on-write (fork, resolve, page fault). */

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kernel/vmem.h"
#include "kernel/user_va.h"

#define FAKE_FRAMES 256u
#define FAKE_RAM_SIZE (FAKE_FRAMES * VM_PAGE_SIZE)
/* База фейковой RAM ненулевая, как PHYS_BASE_ADDR в ядре: физический
 * адрес 0 у vmem — маркер исчерпания аллокатора, кадром быть не может. */
#define FAKE_PHYS_BASE 0x100000u

typedef struct {
    uint8_t ram[FAKE_RAM_SIZE];
    uint8_t used[FAKE_FRAMES];
    uint16_t refs[FAKE_FRAMES];
    int alloc_budget; /* -1 = unlimited; 0 = fail next alloc; >0 = allow N */
} FakeRam;

static FakeRam fake;

static void *fake_frame_ptr(void *ud, uint64_t phys)
{
    FakeRam *f = (FakeRam *)ud;
    if (phys < FAKE_PHYS_BASE || phys >= FAKE_PHYS_BASE + FAKE_RAM_SIZE)
        return NULL;
    return f->ram + (phys - FAKE_PHYS_BASE);
}

static uint64_t fake_alloc_frame(void *ud)
{
    FakeRam *f = (FakeRam *)ud;
    uint32_t i;
    if (f->alloc_budget == 0)
        return 0;
    if (f->alloc_budget > 0)
        f->alloc_budget--;
    for (i = 0; i < FAKE_FRAMES; i++) {
        if (!f->used[i]) {
            f->used[i] = 1;
            return (uint64_t)FAKE_PHYS_BASE + (uint64_t)i * VM_PAGE_SIZE;
        }
    }
    return 0;
}

static void fake_free_frame(void *ud, uint64_t phys)
{
    FakeRam *f = (FakeRam *)ud;
    uint64_t idx;
    assert(phys % VM_PAGE_SIZE == 0u);
    assert(phys >= FAKE_PHYS_BASE);
    idx = (phys - FAKE_PHYS_BASE) / VM_PAGE_SIZE;
    assert(idx < FAKE_FRAMES);
    assert(f->used[idx]);
    f->used[idx] = 0;
}

static bool fake_is_used(uint64_t phys)
{
    return fake.used[(phys - FAKE_PHYS_BASE) / VM_PAGE_SIZE] != 0;
}

static uint32_t fake_used_count(void)
{
    uint32_t i, n = 0;
    for (i = 0; i < FAKE_FRAMES; i++)
        n += fake.used[i];
    return n;
}

static uint8_t *ram_ptr(uint64_t phys)
{
    return fake.ram + (size_t)(phys - FAKE_PHYS_BASE);
}

static void fill_page(uint64_t phys, uint8_t byte)
{
    memset(ram_ptr(phys), byte, VM_PAGE_SIZE);
}

static void reset_fake(void)
{
    memset(&fake, 0, sizeof(fake));
    fake.alloc_budget = -1;
}

static vm_ops_t make_ops(bool with_refs)
{
    vm_ops_t ops;
    ops.ud = &fake;
    ops.frame_ptr = fake_frame_ptr;
    ops.alloc_frame = fake_alloc_frame;
    ops.free_frame = fake_free_frame;
    ops.refcounts = with_refs ? fake.refs : NULL;
    ops.refcount_base = FAKE_PHYS_BASE;
    ops.refcount_frames = FAKE_FRAMES;
    return ops;
}

static void create_space(vm_space_t *space, bool with_refs)
{
    vm_ops_t ops = make_ops(with_refs);
    assert(vm_space_create(space, &ops) == VM_OK);
    assert(space->ready);
}

static uint64_t alloc_data(void)
{
    uint64_t phys = fake_alloc_frame(&fake);
    assert(phys != 0);
    return phys;
}

static void test_basic_map_unmap(void)
{
    vm_space_t sp;
    uint64_t p1, p2, phys = 0;
    uint32_t flags = 0;

    reset_fake();
    create_space(&sp, true);
    assert(fake_used_count() == 1u); /* только PML4 */

    p1 = alloc_data();
    fill_page(p1, 0xA5);
    assert(map_memory(&sp, 0x400000u, p1,
                      VM_PAGE_WRITABLE | VM_PAGE_USER) == VM_OK);
    /* PML4 + PDPT + PD + PT + данные */
    assert(fake_used_count() == 5u);
    assert(vm_mapped_pages(&sp) == 1u);

    assert(vm_translate(&sp, 0x400000u, &phys, &flags));
    assert(phys == p1);
    assert(flags & VM_PAGE_PRESENT);
    assert(flags & VM_PAGE_WRITABLE);
    assert(flags & VM_PAGE_USER);
    /* Смещение внутри страницы добавляется к физическому адресу. */
    assert(vm_translate(&sp, 0x400123u, &phys, NULL));
    assert(phys == p1 + 0x123u);
    assert(!vm_translate(&sp, 0x401000u, NULL, NULL));
    assert(!vm_translate(&sp, 0x800000u, NULL, NULL));

    /* Повторный map той же страницы и невыровненные адреса отклоняются. */
    p2 = alloc_data();
    assert(map_memory(&sp, 0x400000u, p2, VM_PAGE_WRITABLE) == VM_ERR_EXIST);
    assert(map_memory(&sp, 0x401001u, p2, VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(map_memory(&sp, 0x402000u, p2 + 1u, VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(vm_frame_refcount(&sp, p2) == 0u); /* неудачный map ссылки не берёт */
    fake_free_frame(&fake, p2);

    /* Supervisor-страница в той же PT, что и user-страница выше. */
    p2 = alloc_data();
    assert(map_memory(&sp, 0x401000u, p2, 0) == VM_OK);
    assert(vm_translate(&sp, 0x401000u, &phys, &flags));
    assert(phys == p2 && !(flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_USER));
    assert(vm_mapped_pages(&sp) == 2u);

    /* Unmap первой: кадр освобождён, PT жив (вторая страница ещё есть). */
    assert(unmap_memory(&sp, 0x400000u) == VM_OK);
    assert(!fake_is_used(p1));
    assert(fake_used_count() == 5u); /* PML4 + PDPT + PD + PT + p2 */
    assert(!vm_translate(&sp, 0x400000u, NULL, NULL));
    assert(unmap_memory(&sp, 0x400000u) == VM_ERR_NOTFOUND);
    assert(unmap_memory(&sp, 0x400001u) == VM_ERR_INVAL);

    /* Unmap второй: PT опустела и освобождена, остался только PD. */
    assert(unmap_memory(&sp, 0x401000u) == VM_OK);
    assert(!fake_is_used(p2));
    assert(fake_used_count() == 1u);
    assert(vm_mapped_pages(&sp) == 0u);

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("basic map/unmap: OK\n");
}

static void test_no_ref_mapping(void)
{
    vm_space_t sp;
    uint64_t p;

    reset_fake();
    create_space(&sp, true);
    p = alloc_data();
    /* NO_REF: unmap только снимает страницу, кадр принадлежит вызывающему. */
    assert(map_memory(&sp, 0x400000u, p,
                      VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_OK);
    assert(vm_frame_refcount(&sp, p) == 0u);
    assert(unmap_memory(&sp, 0x400000u) == VM_OK);
    assert(fake_is_used(p));
    fake_free_frame(&fake, p);
    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("no-ref mapping: OK\n");
}

static void test_ranges(void)
{
    vm_space_t sp;
    uint64_t phys[4], extra[3], keep, phys_out;
    uint32_t i;

    reset_fake();
    create_space(&sp, true);
    for (i = 0; i < 4; i++)
        phys[i] = alloc_data();
    for (i = 1; i < 4; i++)
        assert(phys[i] == phys[0] + i * VM_PAGE_SIZE); /* подряд, как вернёт alloc */

    assert(vm_map_range(&sp, 0x800000u, phys[0], 4u, VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_mapped_pages(&sp) == 4u);
    for (i = 0; i < 4; i++) {
        assert(vm_translate(&sp, 0x800000u + i * VM_PAGE_SIZE, &phys_out, NULL));
        assert(phys_out == phys[i]);
        assert(vm_frame_refcount(&sp, phys[i]) == 1u);
    }
    /* Пересекающийся диапазон отклоняется и ничего не меняет. */
    assert(vm_map_range(&sp, 0x801000u, phys[0], 2u, VM_PAGE_WRITABLE) ==
           VM_ERR_EXIST);
    assert(vm_mapped_pages(&sp) == 4u);

    /* Откат: диапазон из трёх страниц упирается в уже замапленную середину. */
    keep = alloc_data();
    assert(map_memory(&sp, 0x900000u + VM_PAGE_SIZE, keep, VM_PAGE_WRITABLE) == VM_OK);
    for (i = 0; i < 3; i++)
        extra[i] = alloc_data();
    assert(vm_map_range(&sp, 0x900000u, extra[0], 3u, VM_PAGE_WRITABLE) ==
           VM_ERR_EXIST);
    assert(!vm_translate(&sp, 0x900000u, NULL, NULL));       /* откачено */
    assert(vm_translate(&sp, 0x901000u, &phys_out, NULL));    /* исходная цела */
    assert(phys_out == keep);
    assert(!vm_translate(&sp, 0x902000u, NULL, NULL));
    assert(!fake_is_used(extra[0])); /* кадр откаченной страницы освобождён */
    assert(fake_is_used(extra[1]) && fake_is_used(extra[2])); /* эти не мапились */
    fake_free_frame(&fake, extra[1]);
    fake_free_frame(&fake, extra[2]);

    /* Нулевой размер и переполнение 64-битного адреса недопустимы. */
    assert(vm_map_range(&sp, 0xA00000u, phys[0], 0, VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL, phys[0], 2u,
                        VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(vm_unmap_range(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL, 2u) == VM_ERR_INVAL);

    assert(vm_unmap_range(&sp, 0x800000u, 4u) == VM_OK);
    assert(vm_mapped_pages(&sp) == 1u);
    for (i = 0; i < 4; i++)
        assert(!fake_is_used(phys[i]));
    assert(vm_unmap_range(&sp, 0x800000u, 2u) == VM_ERR_NOTFOUND);

    vm_space_destroy(&sp); /* уберёт и keep-страницу */
    assert(fake_used_count() == 0u);
    printf("ranges: OK\n");
}

static void test_range_64bit_boundaries(void)
{
    vm_space_t sp;
    uint64_t pa, pb, out = 0;
    uint32_t flags = 0;

    reset_fake();
    create_space(&sp, true);

    /* Ниже 4 GiB, конец ровно на границе: 0xFFFFE000 + 2 страницы. */
    pa = alloc_data();
    pb = alloc_data();
    assert(pb == pa + VM_PAGE_SIZE);
    assert(vm_map_range(&sp, (uintptr_t)0xFFFFE000ULL, pa, 2u,
                        VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0xFFFFF000ULL, &out, &flags));
    assert(out == pb && (flags & VM_PAGE_WRITABLE));
    assert(vm_unmap_range(&sp, (uintptr_t)0xFFFFE000ULL, 2u) == VM_OK);
    assert(fake_used_count() == 1u); /* остался только корень PML4 */

    /* Диапазон начинается ровно с 4 GiB. */
    pa = alloc_data();
    pb = alloc_data();
    assert(vm_map_range(&sp, (uintptr_t)0x100000000ULL, pa, 2u,
                        VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0x100001000ULL, &out, NULL));
    assert(out == pb);
    assert(vm_unmap_range(&sp, (uintptr_t)0x100000000ULL, 2u) == VM_OK);

    /* Диапазон, пересекающий границу 4 GiB. */
    pa = alloc_data();
    pb = alloc_data();
    assert(vm_map_range(&sp, (uintptr_t)0xFFFFF000ULL, pa, 2u,
                        VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0xFFFFF000ULL, &out, NULL));
    assert(out == pa);
    assert(vm_translate(&sp, (uintptr_t)0x100000000ULL, &out, NULL));
    assert(out == pb);
    assert(vm_unmap_range(&sp, (uintptr_t)0xFFFFF000ULL, 2u) == VM_OK);

    /* Физический адрес выше 4 GiB (NO_REF, без fake refcount-буфера). */
    assert(vm_map_range(&sp, (uintptr_t)0x200000000ULL,
                        0x100000000ULL, 3u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0x200002000ULL, &out, NULL));
    assert(out == 0x100002000ULL);
    assert(vm_unmap_range(&sp, (uintptr_t)0x200000000ULL, 3u) == VM_OK);

    /* 52-битный предел физического адреса, невыравненный адрес и
     * нулевой диапазон. */
    assert(vm_map_range(&sp, (uintptr_t)0x300000000ULL,
                        VM_PAGE_MASK, 2u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, (uintptr_t)0x300000000ULL,
                        0x0010000000000000ULL, 1u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, (uintptr_t)0x300000001ULL,
                        0x100000000ULL, 1u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, (uintptr_t)0x300000000ULL,
                        0x100000000ULL, 0u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);
    assert(vm_mapped_pages(&sp) == 0u);

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("range 64-bit boundaries: OK\n");
}

static void test_canonical_addresses(void)
{
    vm_space_t sp;
    uint64_t p, out = 0;
    uint32_t flags = 0;
    const uint64_t lower_last = 0x00007FFFFFFFFFFFULL;
    uintptr_t last_page = (uintptr_t)(lower_last & ~(VM_PAGE_SIZE - 1u));
    const uint64_t upper_first = 0xFFFF800000000000ULL;

    /* Классификация 4-level (48-bit) и 5-level (57-bit) режимов. */
    assert(vm_addr_canonical_for(0x00007FFFFFFFFFFFULL, VM_CANON_BITS_4LEVEL));
    assert(vm_addr_canonical_for(0xFFFF800000000000ULL, VM_CANON_BITS_4LEVEL));
    assert(!vm_addr_canonical_for(0x0000800000000000ULL, VM_CANON_BITS_4LEVEL));
    assert(!vm_addr_canonical_for(0xFFFF7FFFFFFFFFFFULL, VM_CANON_BITS_4LEVEL));
    assert(vm_addr_canonical_for(0x0000800000000000ULL, VM_CANON_BITS_5LEVEL));
    assert(vm_addr_canonical_for(0xFF00000000000000ULL, VM_CANON_BITS_5LEVEL));
    assert(!vm_addr_canonical_for(0xFF00000000000000ULL, VM_CANON_BITS_4LEVEL));
    assert(!vm_addr_canonical_for(0x0100000000000000ULL, VM_CANON_BITS_5LEVEL));
    assert(!vm_addr_canonical_for(0x00007FFFFFFFFFFFULL, 0u));
    assert(vm_addr_canonical(0x00007FFFFFFFFFFFULL));
    assert(vm_addr_canonical(0xFFFF800000000000ULL));
    assert(!vm_addr_canonical(0x0000800000000000ULL));
    assert(!vm_addr_canonical(0xFFFF7FFFFFFFFFFFULL));

    reset_fake();
    create_space(&sp, true);

    /* Lower canonical: обычный map/translate/unmap. */
    p = alloc_data();
    assert(map_memory(&sp, (uintptr_t)0x400000ULL, p,
                      VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0x400000ULL, &out, &flags));
    assert(out == p);
    assert(unmap_memory(&sp, (uintptr_t)0x400000ULL) == VM_OK);

    /* Верхняя canonical половина (PML4 index 256+). */
    p = alloc_data();
    assert(map_memory(&sp, (uintptr_t)(upper_first + 0x1000ULL), p,
                      VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)(upper_first + 0x1000ULL),
                        &out, &flags));
    assert(out == p && (flags & VM_PAGE_WRITABLE));
    assert(unmap_memory(&sp, (uintptr_t)(upper_first + 0x1000ULL)) == VM_OK);
    assert(!vm_translate(&sp, (uintptr_t)(upper_first + 0x1000ULL), 0, 0));

    /* Non-canonical адреса отклоняются mapper'ом и translate. */
    {
        const uint64_t bad[] = {
            0x0000800000000000ULL, /* сразу над lower-half */
            0x0000FFFFFFFFFFFFULL,
            0xFFFF7FFFFFFFFFFFULL, /* сразу под upper-half */
            0x0001000000000000ULL
        };
        for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
            p = alloc_data();
            assert(map_memory(&sp, (uintptr_t)bad[i], p,
                              VM_PAGE_WRITABLE) == VM_ERR_INVAL);
            assert(unmap_memory(&sp, (uintptr_t)bad[i]) == VM_ERR_INVAL);
            assert(!vm_translate(&sp, (uintptr_t)bad[i], 0, 0));
            fake_free_frame(&fake, p);
        }
    }

    /* Последняя страница lower-half валидна, но диапазон из двух страниц
     * переходит canonical hole и отклоняется. */
    p = alloc_data();
    assert(map_memory(&sp, last_page, p, VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, last_page, &out, NULL));
    assert(out == p);
    assert(unmap_memory(&sp, last_page) == VM_OK);
    assert(vm_map_range(&sp, last_page, 0x100000ULL, 2u, VM_PAGE_WRITABLE) ==
           VM_ERR_INVAL);
    assert(vm_unmap_range(&sp, last_page, 2u) == VM_ERR_INVAL);

    /* Верхняя canonical половина как диапазон. */
    assert(vm_map_range(&sp, (uintptr_t)upper_first, 0x100000000ULL, 2u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)(upper_first + 0x1000ULL), &out,
                        NULL));
    assert(out == 0x100001000ULL);
    assert(vm_unmap_range(&sp, (uintptr_t)upper_first, 2u) == VM_OK);

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("canonical addresses: OK\n");
}

static void test_range_arithmetic(void)
{
    vm_space_t sp;
    uint32_t pages = 0;
    uint64_t bytes = 0, out = 0;
    const uint64_t max_pages_size = (uint64_t)UINT32_MAX * VM_PAGE_SIZE;

    /* Округление размера вверх до страниц и нулевые размеры. */
    assert(!vm_size_to_pages(0, &pages));
    assert(!vm_size_to_pages(0, 0));
    assert(vm_size_to_pages(1, &pages) && pages == 1u);
    assert(vm_size_to_pages(VM_PAGE_SIZE, &pages) && pages == 1u);
    assert(vm_size_to_pages(VM_PAGE_SIZE + 1u, &pages) && pages == 2u);
    assert(vm_size_to_pages(VM_PAGE_SIZE * 2u - 1u, &pages) && pages == 2u);
    assert(vm_size_to_pages(VM_PAGE_SIZE * 2u, &pages) && pages == 2u);
    assert(vm_size_to_pages(max_pages_size, &pages) &&
           pages == UINT32_MAX);
    assert(!vm_size_to_pages(max_pages_size + 1u, &pages));
    assert(!vm_size_to_pages((uint64_t)(size_t)-1, &pages));
    assert(!vm_size_to_pages(UINT64_MAX, &pages));

    /* pages * VM_PAGE_SIZE и MAX uintptr_t/size_t. */
    assert(!vm_pages_to_bytes(0, &bytes));
    assert(vm_pages_to_bytes(1, &bytes) && bytes == VM_PAGE_SIZE);
    assert(vm_pages_to_bytes(UINT32_MAX, &bytes));
    assert(bytes == max_pages_size);
    assert(bytes / VM_PAGE_SIZE == UINT32_MAX);

    /* Безопасные проверки start <= limit - size (без переполнения). */
    assert(vm_range_within_limit(10, 5, 15));
    assert(!vm_range_within_limit(10, 6, 15));
    assert(!vm_range_within_limit(11, UINT64_MAX, 10));
    assert(!vm_range_within_limit(1, UINT64_MAX, UINT64_MAX));
    assert(vm_range_within_limit(0, UINT64_MAX, UINT64_MAX));

    /* Физический диапазон в 52-битной маске и её границы. */
    assert(vm_phys_range_ok(0x100000ULL, 1u));
    assert(vm_phys_range_ok(VM_PAGE_MASK, 1u));
    assert(!vm_phys_range_ok(VM_PAGE_MASK, 2u));
    assert(!vm_phys_range_ok(VM_PAGE_MASK + VM_PAGE_SIZE, 1u));
    assert(!vm_phys_range_ok(0x0010000000000000ULL, 1u));
    assert(!vm_phys_range_ok(0x100001ULL, 1u));
    assert(!vm_phys_range_ok(0, 0u));

    reset_fake();
    create_space(&sp, true);

    /* Максимальный canonical upper адрес (последняя страница uintptr_t). */
    assert(map_memory(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL, 0x100000ULL,
                      VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL, &out, NULL));
    assert(out == 0x100000ULL);
    assert(unmap_memory(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL) == VM_OK);
    assert(vm_map_range(&sp, (uintptr_t)0xFFFFFFFFFFFFF000ULL,
                        0x100000ULL, 2u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);

    /* Максимальный физический кадр (52-bit mask) и выход за маску. */
    assert(map_memory(&sp, (uintptr_t)0x400000ULL, VM_PAGE_MASK,
                      VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0x400000ULL, &out, NULL));
    assert(out == VM_PAGE_MASK);
    assert(unmap_memory(&sp, (uintptr_t)0x400000ULL) == VM_OK);
    assert(map_memory(&sp, (uintptr_t)0x400000ULL, 0x0010000000000000ULL,
                      VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, (uintptr_t)0x400000ULL, VM_PAGE_MASK, 2u,
                        VM_PAGE_WRITABLE | VM_PAGE_NO_REF) == VM_ERR_INVAL);

    /* Нулевой диапазон unmap отклоняется. */
    assert(vm_unmap_range(&sp, (uintptr_t)0x400000ULL, 0u) == VM_ERR_INVAL);

    /* Округление адреса страницы вниз в vm_user_ensure_page. */
    assert(vm_user_ensure_page(&sp, (uintptr_t)0x400123ULL,
                               VM_PAGE_USER | VM_PAGE_WRITABLE, &out) ==
           VM_OK);
    assert(vm_translate(&sp, (uintptr_t)0x400000ULL, &bytes, NULL));
    assert(bytes == out);
    assert(unmap_memory(&sp, (uintptr_t)0x400000ULL) == VM_OK);

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("range arithmetic and boundaries: OK\n");
}

static void test_nomem_rollback(void)
{
    vm_space_t sp;
    uint64_t data[3], filler[FAKE_FRAMES];
    uint32_t nfill = 0;
    uint64_t p;

    reset_fake();
    create_space(&sp, true);
    for (p = 0; p < 3; p++)
        data[p] = alloc_data();

    /* Оставляем ровно три свободных кадра: map_range через границу PDE
     * (0x3FF000 — последняя страница PDE1, дальше нужна вторая PT)
     * замапит первую страницу (PDPT + PD + PT), а на второй упадёт из-за
     * нехватки кадра для PT; первая страница и её таблицы должны
     * откатиться. */
    while (fake_used_count() < FAKE_FRAMES - 3u) {
        uint64_t f = fake_alloc_frame(&fake);
        assert(f != 0);
        filler[nfill++] = f;
    }
    assert(vm_map_range(&sp, 0x3FF000u, data[0], 3u, VM_PAGE_WRITABLE) ==
           VM_ERR_NOMEM);
    assert(vm_mapped_pages(&sp) == 0u);
    assert(!vm_translate(&sp, 0x3FF000u, NULL, NULL));
    assert(!fake_is_used(data[0]));            /* откат освободил кадр данных */
    /* Освободились кадр данных и три откатившиеся таблицы: свободно 4 кадра. */
    assert(fake_used_count() == FAKE_FRAMES - 4u);
    assert(fake_is_used(filler[0]));

    /* Совсем без свободных кадров: одиночный map в новый регион — NOMEM. */
    while (fake_used_count() < FAKE_FRAMES) {
        uint64_t f = fake_alloc_frame(&fake);
        assert(f != 0);
        filler[nfill++] = f;
    }
    assert(map_memory(&sp, 0x800000u, data[1], VM_PAGE_WRITABLE) == VM_ERR_NOMEM);
    assert(vm_mapped_pages(&sp) == 0u);

    while (nfill > 0)
        fake_free_frame(&fake, filler[--nfill]);
    fake_free_frame(&fake, data[1]);
    fake_free_frame(&fake, data[2]);
    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("nomem rollback: OK\n");
}

static void test_cow_fork_and_faults(void)
{
    vm_space_t parent, child;
    uint64_t pa, pb, phys = 0, cphys = 0;
    uint32_t flags;
    const uint32_t va = 0x400000u, vb = 0x401000u, vc = 0x402000u;
    const uint64_t mmio = 0xFEE00000u;

    reset_fake();
    create_space(&parent, true);
    pa = alloc_data();
    pb = alloc_data();
    fill_page(pa, 0xAA);
    fill_page(pb, 0xBB);
    assert(map_memory(&parent, va, pa, VM_PAGE_WRITABLE) == VM_OK);
    assert(map_memory(&parent, vb, pb, 0) == VM_OK); /* read-only с рождения */
    assert(map_memory(&parent, vc, mmio, VM_PAGE_WRITABLE) == VM_OK);

    assert(vm_space_fork(&parent, &child) == VM_OK);
    assert(child.ready);

    /* Writable-страница стала общей RO+CoW в обеих копиях, кадр один. */
    assert(vm_translate(&parent, va, &phys, &flags));
    assert(phys == pa && (flags & VM_PAGE_COW) && !(flags & VM_PAGE_WRITABLE));
    assert(vm_translate(&child, va, &cphys, &flags));
    assert(cphys == pa && (flags & VM_PAGE_COW) && !(flags & VM_PAGE_WRITABLE));
    assert(vm_frame_refcount(&parent, pa) == 2u);
    /* Read-only страница разделяется без CoW. */
    assert(vm_translate(&child, vb, &cphys, &flags));
    assert(cphys == pb && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, pb) == 2u);
    /* MMIO вне refcount-диапазона тоже разделяется и помечается CoW. */
    assert(vm_translate(&child, vc, &cphys, &flags));
    assert(cphys == mmio && (flags & VM_PAGE_COW));

    /* vm_handle_page_fault отклоняет всё, кроме записи в CoW. */
    assert(!vm_handle_page_fault(&child, va, VM_PF_PRESENT)); /* чтение */
    assert(!vm_handle_page_fault(&child, va,
                                 VM_PF_PRESENT | VM_PF_WRITE | VM_PF_USER));
    assert(!vm_handle_page_fault(&child, vb, VM_PF_PRESENT | VM_PF_WRITE));
    assert(!vm_handle_page_fault(&child, 0x403000u,
                                 VM_PF_PRESENT | VM_PF_WRITE));
    assert(vm_cow_mark_shared(&child, vb) == VM_ERR_INVAL);
    assert(vm_cow_mark_shared(&child, 0x403000u) == VM_ERR_NOTFOUND);
    assert(vm_cow_resolve(&child, vb) == VM_ERR_INVAL); /* не CoW */

    /* Запись ребёнка через fault: копия в новый кадр, родитель не тронут. */
    assert(vm_handle_page_fault(&child, va, VM_PF_PRESENT | VM_PF_WRITE));
    assert(vm_translate(&child, va, &cphys, &flags));
    assert(cphys != pa && (flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, pa) == 1u);
    assert(vm_frame_refcount(&parent, cphys) == 1u);
    assert(ram_ptr(cphys)[0] == 0xAA); /* содержимое скопировано */
    ram_ptr(cphys)[0] = 0xCC;
    assert(ram_ptr(pa)[0] == 0xAA);

    /* Теперь у родителя refcount==1: запись разрешится на месте,
     * а запись в обе копии независима. */
    assert(vm_cow_resolve(&parent, va) == VM_OK);
    assert(vm_translate(&parent, va, &phys, &flags));
    assert(phys == pa && (flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, pa) == 1u);
    ram_ptr(pa)[0] = 0xDD;
    assert(ram_ptr(pa)[0] == 0xDD);
    assert(ram_ptr(cphys)[0] == 0xCC);

    /* Уничтожение ребёнка: его копия кадра и PT/PD освобождены,
     * родительские кадры (включая разделяемую read-only) целы. */
    vm_space_destroy(&child);
    assert(!fake_is_used(cphys));
    assert(fake_is_used(pa) && fake_is_used(pb));
    assert(vm_frame_refcount(&parent, pb) == 1u);

    vm_space_destroy(&parent);
    assert(fake_used_count() == 0u);
    printf("cow fork/faults: OK\n");
}

static void test_fork_requires_refcounts(void)
{
    vm_space_t parent, child;
    uint64_t p;

    reset_fake();
    create_space(&parent, false); /* без refcount'ов CoW запрещён */
    p = alloc_data();
    assert(map_memory(&parent, 0x400000u, p, VM_PAGE_WRITABLE) == VM_OK);
    memset(&child, 0, sizeof(child));
    assert(vm_space_fork(&parent, &child) == VM_ERR_REFCOUNT);
    assert(!child.ready);
    vm_space_destroy(&parent); /* без refcount'ов кадр не освободится */
    assert(fake_is_used(p));
    printf("fork requires refcounts: OK\n");
}

static void test_fork_rollback_on_nomem(void)
{
    vm_space_t parent, child;
    uint64_t p1, p2;
    uint32_t flags, base_used;

    reset_fake();
    create_space(&parent, true);
    p1 = alloc_data();
    p2 = alloc_data();
    fill_page(p1, 0x11);
    fill_page(p2, 0x22);
    /* Две страницы в разных PDE: fork'у нужны PML4 + PDPT + PD + две PT. */
    assert(map_memory(&parent, 0x400000u, p1, VM_PAGE_WRITABLE) == VM_OK);
    assert(map_memory(&parent, 0x800000u, p2, VM_PAGE_WRITABLE) == VM_OK);
    base_used = fake_used_count();

    /* Отказ на каждом этапе: root, PDPT, PD, первая PT и вторая PT.
     * При budget=4 первая страница уже обработана (refcount увеличен,
     * child leaf создан), но fork обязан всё откатить. */
    for (int budget = 0; budget < 5; budget++) {
        memset(&child, 0, sizeof(child));
        fake.alloc_budget = budget;
        int rc = vm_space_fork(&parent, &child);
        fake.alloc_budget = -1;
        assert(rc == VM_ERR_NOMEM);
        assert(!child.ready);
        assert(fake_used_count() == base_used);
        assert(vm_translate(&parent, 0x400000u, NULL, &flags));
        assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
        assert(vm_translate(&parent, 0x800000u, NULL, &flags));
        assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
        assert(vm_frame_refcount(&parent, p1) == 1u);
        assert(vm_frame_refcount(&parent, p2) == 1u);
        assert(ram_ptr(p1)[0] == 0x11 && ram_ptr(p2)[0] == 0x22);
    }

    vm_space_destroy(&parent);
    assert(fake_used_count() == 0u);
    printf("fork rollback on nomem: OK\n");
}

static void test_fork_refcount_overflow(void)
{
    vm_space_t parent, child;
    uint64_t p1, p2, idx2;
    uint32_t flags, base_used;

    reset_fake();
    create_space(&parent, true);
    p1 = alloc_data();
    p2 = alloc_data();
    fill_page(p1, 0x33);
    fill_page(p2, 0x44);
    assert(map_memory(&parent, 0x400000u, p1, VM_PAGE_WRITABLE) == VM_OK);
    assert(map_memory(&parent, 0x401000u, p2, VM_PAGE_WRITABLE) == VM_OK);
    idx2 = (p2 - FAKE_PHYS_BASE) / VM_PAGE_SIZE;
    assert(fake.refs[idx2] == 1u);
    fake.refs[idx2] = 0xFFFFu; /* переполнен на втором листе */
    base_used = fake_used_count();
    memset(&child, 0, sizeof(child));
    assert(vm_space_fork(&parent, &child) == VM_ERR_REFCOUNT);
    assert(!child.ready);
    assert(fake_used_count() == base_used);
    assert(vm_translate(&parent, 0x400000u, NULL, &flags));
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_translate(&parent, 0x401000u, NULL, &flags));
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, p1) == 1u);
    assert(vm_frame_refcount(&parent, p2) == 0xFFFFu);
    assert(ram_ptr(p1)[0] == 0x33 && ram_ptr(p2)[0] == 0x44);
    fake.refs[idx2] = 1u; /* восстановить валидный refcount для destroy */
    vm_space_destroy(&parent);
    assert(fake_used_count() == 0u);
    printf("fork refcount overflow: OK\n");
}

static void test_user_page_permissions(void)
{
    vm_space_t sp;
    uint64_t ro = 0, rw = 0, ex = 0, nx = 0, phys = 0;
    uint32_t flags = 0;

    reset_fake();
    create_space(&sp, true);

    /* VM-001: read-only user page не должна незаметно стать writable. */
    assert(vm_user_alloc_page(&sp, 0x400000u, VM_PAGE_USER, &ro) == VM_OK);
    assert(ro != 0);
    assert(vm_translate(&sp, 0x400000u, &phys, &flags));
    assert(phys == ro);
    assert((flags & VM_PAGE_PRESENT) && (flags & VM_PAGE_USER));
    assert(!(flags & VM_PAGE_WRITABLE));
    assert(ram_ptr(ro)[0] == 0u && ram_ptr(ro)[VM_PAGE_SIZE - 1] == 0u);
    assert(!vm_handle_page_fault(&sp, 0x400000u,
                                 VM_PF_PRESENT | VM_PF_WRITE | VM_PF_USER));

    /* Writable user page получается только по явному запросу. */
    assert(vm_user_alloc_page(&sp, 0x401000u,
                              VM_PAGE_USER | VM_PAGE_WRITABLE, &rw) == VM_OK);
    assert(vm_translate(&sp, 0x401000u, &phys, &flags));
    assert(phys == rw);
    assert((flags & VM_PAGE_USER) && (flags & VM_PAGE_WRITABLE));

    /* VM-002: ensure для существующей страницы проверяет права и не
     * меняет PTE неявно. */
    assert(vm_user_ensure_page(&sp, 0x400000u, VM_PAGE_USER, &ex) == VM_OK);
    assert(ex == ro);
    assert(vm_user_ensure_page(&sp, 0x400000u,
                               VM_PAGE_USER | VM_PAGE_WRITABLE, &ex) ==
           VM_ERR_EXIST);
    assert(vm_translate(&sp, 0x400000u, &phys, &flags));
    assert(phys == ro && !(flags & VM_PAGE_WRITABLE));
    assert(vm_user_ensure_page(&sp, 0x401000u, VM_PAGE_USER, &ex) ==
           VM_ERR_EXIST);
    assert(vm_translate(&sp, 0x401000u, &phys, &flags));
    assert(phys == rw && (flags & VM_PAGE_WRITABLE));

    /* ensure создаёт новую страницу с ровно запрошенными правами. */
    assert(vm_user_ensure_page(&sp, 0x402000u, VM_PAGE_USER, &ex) == VM_OK);
    assert(vm_translate(&sp, 0x402000u, &phys, &flags));
    assert(phys == ex);
    assert((flags & VM_PAGE_USER) && !(flags & VM_PAGE_WRITABLE));

    /* alloc на существующую страницу — EXIST даже при совпадающих правах. */
    assert(vm_user_alloc_page(&sp, 0x400000u, VM_PAGE_USER, &ex) ==
           VM_ERR_EXIST);

    /* Недопустимые комбинации флагов отклоняются. */
    assert(vm_user_alloc_page(&sp, 0x403000u, VM_PAGE_WRITABLE, &ex) ==
           VM_ERR_INVAL);
    assert(vm_user_ensure_page(&sp, 0x403000u,
                               VM_PAGE_USER | VM_PAGE_NO_REF, &ex) ==
           VM_ERR_INVAL);
    assert(vm_user_ensure_page(&sp, 0x403000u,
                               VM_PAGE_USER | VM_PAGE_COW, &ex) ==
           VM_ERR_INVAL);
    assert(!vm_translate(&sp, 0x403000u, NULL, NULL));

    /* Явная обёртка для действительно writable-страниц. */
    assert(vm_user_ensure_writable_page(&sp, 0x400000u, &ex) ==
           VM_ERR_EXIST); /* существующая RO не повышается */
    assert(vm_user_ensure_writable_page(&sp, 0x405000u, &ex) == VM_OK);
    assert(vm_translate(&sp, 0x405000u, &phys, &flags));
    assert(phys == ex && (flags & VM_PAGE_USER) &&
           (flags & VM_PAGE_WRITABLE) && (flags & VM_PAGE_NX));

    /* Явное изменение прав через vm_user_protect. */
    assert(vm_user_protect(&sp, 0x400000u,
                           VM_PAGE_USER | VM_PAGE_WRITABLE) == VM_OK);
    assert(vm_translate(&sp, 0x400000u, &phys, &flags));
    assert(phys == ro && (flags & VM_PAGE_WRITABLE));
    assert(vm_user_protect(&sp, 0x400000u, VM_PAGE_USER) == VM_OK);
    assert(vm_translate(&sp, 0x400000u, &phys, &flags));
    assert(!(flags & VM_PAGE_WRITABLE));
    assert(vm_user_protect(&sp, 0x403000u, VM_PAGE_USER) == VM_ERR_NOTFOUND);
    assert(vm_user_protect(&sp, 0x400000u, VM_PAGE_WRITABLE) == VM_ERR_INVAL);

    /* NX (ELF-001/W^X): программный флаг NX хранится в бите 63 PTE,
     * учитывается при проверке прав и снимается/ставится protect'ом. */
    assert(vm_user_alloc_page(&sp, 0x406000u,
                              VM_PAGE_USER | VM_PAGE_NX, &nx) == VM_OK);
    assert(vm_translate(&sp, 0x406000u, &phys, &flags));
    assert(phys == nx && (flags & VM_PAGE_USER) &&
           (flags & VM_PAGE_NX) && !(flags & VM_PAGE_WRITABLE));
    assert(vm_user_ensure_page(&sp, 0x406000u, VM_PAGE_USER, &ex) ==
           VM_ERR_EXIST);
    assert(vm_user_ensure_page(&sp, 0x406000u,
                               VM_PAGE_USER | VM_PAGE_NX, &ex) == VM_OK);
    assert(ex == nx);
    assert(vm_user_protect(&sp, 0x406000u, VM_PAGE_USER) == VM_OK);
    assert(vm_translate(&sp, 0x406000u, &phys, &flags));
    assert(phys == nx && !(flags & VM_PAGE_NX));
    assert(vm_user_protect(&sp, 0x406000u,
                           VM_PAGE_USER | VM_PAGE_NX) == VM_OK);
    assert(vm_translate(&sp, 0x406000u, &phys, &flags));
    assert((flags & VM_PAGE_NX) && !(flags & VM_PAGE_WRITABLE));

    /* Супервизорное отображение не отдаётся как пользовательское. */
    {
        uint64_t kp = alloc_data();
        assert(map_memory(&sp, 0x404000u, kp, 0) == VM_OK);
        assert(vm_user_ensure_page(&sp, 0x404000u, VM_PAGE_USER, &ex) ==
               VM_ERR_EXIST);
        assert(vm_translate(&sp, 0x404000u, &phys, &flags));
        assert(phys == kp && !(flags & VM_PAGE_USER));
    }

    /* protect CoW-страницы отклоняется до явного resolve. */
    {
        vm_space_t child;
        assert(vm_space_fork(&sp, &child) == VM_OK);
        assert(vm_translate(&child, 0x401000u, &phys, &flags));
        assert(flags & VM_PAGE_COW);
        assert(vm_user_protect(&child, 0x401000u,
                               VM_PAGE_USER | VM_PAGE_WRITABLE) ==
               VM_ERR_EXIST);
        /* CoW resolve сохраняет NX и выдаёт writable-страницу. */
        assert(vm_translate(&child, 0x405000u, &phys, &flags));
        assert((flags & VM_PAGE_COW) && (flags & VM_PAGE_NX) &&
               !(flags & VM_PAGE_WRITABLE));
        assert(vm_handle_page_fault(&child, 0x405000u,
                                    VM_PF_PRESENT | VM_PF_WRITE |
                                    VM_PF_USER));
        assert(vm_translate(&child, 0x405000u, &phys, &flags));
        assert((flags & VM_PAGE_WRITABLE) && (flags & VM_PAGE_NX) &&
               !(flags & VM_PAGE_COW));
        vm_space_destroy(&child);
    }

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("user page permissions: OK\n");
}

static void test_nx_unsupported_fallback(void)
{
    vm_space_t sp;
    uint64_t p = 0, out = 0;
    uint32_t flags = 0;

    reset_fake();
    create_space(&sp, true);
    vm_host_set_nx_available(false);
    assert(!vmem_nx_enabled());
    assert(vm_user_ensure_page(&sp, 0x400000u,
                               VM_PAGE_USER | VM_PAGE_NX, &p) ==
           VM_ERR_UNSUPPORTED);
    assert(vm_user_alloc_page(&sp, 0x400000u,
                              VM_PAGE_USER | VM_PAGE_NX, &p) ==
           VM_ERR_UNSUPPORTED);
    assert(vm_user_ensure_writable_page(&sp, 0x400000u, &p) ==
           VM_ERR_UNSUPPORTED);
    assert(vm_user_protect(&sp, 0x400000u, VM_PAGE_USER | VM_PAGE_NX) ==
           VM_ERR_UNSUPPORTED);
    /* Read-only user-страница без NX допустима, но writable+executable
     * обёртка выше отказана. */
    assert(vm_user_ensure_page(&sp, 0x400000u, VM_PAGE_USER, &p) == VM_OK);
    assert(vm_translate(&sp, 0x400000u, &out, &flags));
    assert(out == p && !(flags & VM_PAGE_NX) && !(flags & VM_PAGE_WRITABLE));
    assert(unmap_memory(&sp, 0x400000u) == VM_OK);

    vm_host_set_nx_available(true);
    assert(vmem_nx_enabled());
    assert(vm_user_ensure_writable_page(&sp, 0x400000u, &p) == VM_OK);
    assert(vm_translate(&sp, 0x400000u, &out, &flags));
    assert((flags & VM_PAGE_WRITABLE) && (flags & VM_PAGE_NX));
    assert(unmap_memory(&sp, 0x400000u) == VM_OK);
    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("NX unsupported fallback: OK\n");
}

typedef struct {
    const uint8_t *src;
    uint8_t *dst;
    uint32_t len;
    uint32_t page_off;
    uint32_t max_len;
} copy_cb_ctx_t;

static int vmem_read_copy_cb(void *ctx, void *page, uint32_t page_off,
                             uint32_t max_len)
{
    copy_cb_ctx_t *c = (copy_cb_ctx_t *)ctx;
    uint32_t chunk = c->len < max_len ? c->len : max_len;
    c->page_off = page_off;
    c->max_len = max_len;
    memcpy(c->dst, (const uint8_t *)page + page_off, chunk);
    return (int)chunk;
}

static int vmem_write_copy_cb(void *ctx, void *page, uint32_t page_off,
                              uint32_t max_len)
{
    copy_cb_ctx_t *c = (copy_cb_ctx_t *)ctx;
    uint32_t chunk = c->len < max_len ? c->len : max_len;
    c->page_off = page_off;
    c->max_len = max_len;
    memcpy((uint8_t *)page + page_off, c->src, chunk);
    return (int)chunk;
}

static void test_user_copy_page(void)
{
    vm_space_t parent, child;
    uint64_t pa, pc, ro, psup, cphys = 0, child_base;
    uint32_t flags = 0;
    copy_cb_ctx_t ctx;
    uint8_t buf[8];
    const uint8_t wbuf[4] = { 1, 2, 3, 4 };
    const uint32_t va = 0x400000u, vr = 0x401000u, vc = 0x402000u,
                   vs = 0x403000u;

    reset_fake();
    create_space(&parent, true);
    pa = alloc_data();
    fill_page(pa, 0xAB);
    assert(map_memory(&parent, va, pa,
                      VM_PAGE_WRITABLE | VM_PAGE_USER) == VM_OK);

    memset(&ctx, 0, sizeof(ctx));
    memset(buf, 0, sizeof(buf));
    ctx.dst = buf;
    ctx.len = (uint32_t)sizeof(buf);
    assert(vm_user_copy_page(&parent, va + 16u, 0, vmem_read_copy_cb,
                             &ctx) == (int)sizeof(buf));
    assert(ctx.page_off == 16u && ctx.max_len == VM_PAGE_SIZE - 16u);
    assert(buf[0] == 0xAB && buf[7] == 0xAB);

    memset(&ctx, 0, sizeof(ctx));
    ctx.dst = buf;
    ctx.len = (uint32_t)sizeof(buf);
    assert(vm_user_copy_page(&parent, va + VM_PAGE_SIZE - 2u, 0,
                             vmem_read_copy_cb, &ctx) == 2);
    assert(ctx.page_off == VM_PAGE_SIZE - 2u && ctx.max_len == 2u);

    memset(&ctx, 0, sizeof(ctx));
    ctx.src = wbuf;
    ctx.len = (uint32_t)sizeof(wbuf);
    assert(vm_user_copy_page(&parent, va + 8u, 1, vmem_write_copy_cb,
                             &ctx) == 4);
    assert(ram_ptr(pa)[8] == 1 && ram_ptr(pa)[11] == 4);

    assert(vm_user_copy_page(&parent, 0x404000u, 0, vmem_read_copy_cb,
                             &ctx) < 0);

    psup = alloc_data();
    assert(map_memory(&parent, vs, psup, 0) == VM_OK);
    assert(vm_user_copy_page(&parent, vs, 0, vmem_read_copy_cb, &ctx) < 0);
    assert(vm_user_copy_page(&parent, vs, 1, vmem_write_copy_cb, &ctx) < 0);

    assert(vm_user_alloc_page(&parent, vr, VM_PAGE_USER, &ro) == VM_OK);
    memset(&ctx, 0, sizeof(ctx));
    ctx.dst = buf;
    ctx.len = (uint32_t)sizeof(buf);
    assert(vm_user_copy_page(&parent, vr, 0, vmem_read_copy_cb, &ctx) ==
           (int)sizeof(buf));
    ctx.src = wbuf;
    ctx.len = (uint32_t)sizeof(wbuf);
    assert(vm_user_copy_page(&parent, vr, 1, vmem_write_copy_cb, &ctx) < 0);
    assert(ram_ptr(ro)[0] == 0u);

    pc = alloc_data();
    fill_page(pc, 0xCC);
    assert(map_memory(&parent, vc, pc,
                      VM_PAGE_WRITABLE | VM_PAGE_USER) == VM_OK);
    assert(vm_space_fork(&parent, &child) == VM_OK);
    assert(vm_translate(&child, vc, &cphys, &flags));
    assert(cphys == pc && (flags & VM_PAGE_COW) &&
           !(flags & VM_PAGE_WRITABLE));
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = wbuf;
    ctx.len = (uint32_t)sizeof(wbuf);
    assert(vm_user_copy_page(&child, vc + 8u, 1, vmem_write_copy_cb,
                             &ctx) == 4);
    assert(vm_translate(&child, vc + 8u, &cphys, &flags));
    child_base = cphys & ~(VM_PAGE_SIZE - 1u);
    assert(child_base != pc);
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(ram_ptr(pc)[8] == 0xCC);
    assert(ram_ptr(child_base)[8] == 1 && ram_ptr(child_base)[11] == 4);
    assert(vm_frame_refcount(&parent, pc) == 1u);

    vm_space_destroy(&child);
    vm_space_destroy(&parent);
    assert(fake_used_count() == 0u);
    printf("user copy page: OK\n");
}

static void test_user_va_layout(void)
{
    assert(USER_VA_PROG_BASE < USER_VA_LOAD_LIMIT);
    assert(USER_VA_LOAD_LIMIT <= USER_VA_CTX_PAGE);
    assert(USER_VA_SYSCALL_END == USER_VA_CTX_PAGE + USER_VA_PAGE_SIZE);
    assert(USER_VA_SYSCALL_END <= USER_VA_MMIO_BASE);
    assert(USER_VA_MMIO_BASE < USER_VA_MMIO_LIMIT);
    assert(USER_VA_MMIO_LIMIT == USER_VA_END);
    assert(USER_VA_STACK_TOP == USER_VA_LOAD_LIMIT);
    assert(USER_VA_STACK_GUARD >= USER_VA_PROG_BASE);
    assert(USER_VA_STACK_GUARD < USER_VA_STACK_TOP);
    assert(USER_VA_SCRATCH_BASE >= USER_VA_PROG_BASE);
    assert(USER_VA_SCRATCH_BASE + USER_VA_SCRATCH_SIZE <= USER_VA_LOAD_LIMIT);

    assert(user_va_syscall_range_valid(USER_VA_PROG_BASE, 1u));
    assert(user_va_syscall_range_valid(USER_VA_SYSCALL_END - 1u, 1u));
    assert(user_va_syscall_range_valid(USER_VA_PROG_BASE,
                                       USER_VA_SYSCALL_END -
                                       USER_VA_PROG_BASE));
    assert(user_va_syscall_range_valid(USER_VA_PROG_BASE, 0u));
    assert(!user_va_syscall_range_valid(USER_VA_PROG_BASE - 1u, 1u));
    assert(!user_va_syscall_range_valid(USER_VA_SYSCALL_END, 1u));
    assert(!user_va_syscall_range_valid(USER_VA_PROG_BASE - 1u, 0u));
    assert(!user_va_syscall_range_valid(USER_VA_PROG_BASE,
                                        USER_VA_SYSCALL_END -
                                        USER_VA_PROG_BASE + 1u));
    assert(!user_va_syscall_range_valid(USER_VA_PROG_BASE, UINT64_MAX));
    assert(!user_va_syscall_range_valid((uintptr_t)(UINT64_MAX - 3u),
                                        UINT64_MAX));
    /* MMIO/VRAM-отображения не входят в syscall-окно. */
    assert(!user_va_syscall_range_valid(USER_VA_MMIO_BASE, 1u));
    assert(!user_va_in_syscall_window(USER_VA_MMIO_BASE));
    assert(user_va_mmio_range_valid(USER_VA_MMIO_BASE,
                                    USER_VA_MMIO_LIMIT -
                                    USER_VA_MMIO_BASE));
    assert(!user_va_mmio_range_valid(USER_VA_MMIO_LIMIT, 1u));
    assert(!user_va_mmio_range_valid(USER_VA_MMIO_BASE - 1u, 1u));
    assert(user_va_mmio_size_valid(USER_VA_MMIO_LIMIT - USER_VA_MMIO_BASE));
    assert(!user_va_mmio_size_valid(USER_VA_MMIO_LIMIT -
                                    USER_VA_MMIO_BASE + 1u));

    assert(user_va_regular_range_valid(USER_VA_PROG_BASE,
                                       USER_VA_LOAD_LIMIT -
                                       USER_VA_PROG_BASE));
    assert(!user_va_regular_range_valid(USER_VA_PROG_BASE,
                                        USER_VA_LOAD_LIMIT -
                                        USER_VA_PROG_BASE + 1u));
    assert(!user_va_regular_range_valid(USER_VA_LOAD_LIMIT, 1u));
    assert(user_va_regular_size_valid(USER_VA_LOAD_LIMIT -
                                      USER_VA_PROG_BASE));
    assert(!user_va_regular_size_valid(USER_VA_LOAD_LIMIT -
                                       USER_VA_PROG_BASE + 1u));

    assert(user_va_full_range_valid(USER_VA_PROG_BASE,
                                    USER_VA_END - USER_VA_PROG_BASE));
    assert(!user_va_full_range_valid(USER_VA_END, 1u));
    assert(user_va_in_full_window(USER_VA_MMIO_LIMIT - 1u));
    assert(!user_va_in_full_window(USER_VA_END));
    assert(!user_va_full_range_valid((uintptr_t)(UINT64_MAX - 4u), 8u));
    printf("user VA layout policy: OK\n");
}

int main(void)
{
    test_basic_map_unmap();
    test_no_ref_mapping();
    test_ranges();
    test_range_64bit_boundaries();
    test_canonical_addresses();
    test_range_arithmetic();
    test_nomem_rollback();
    test_cow_fork_and_faults();
    test_fork_requires_refcounts();
    test_fork_rollback_on_nomem();
    test_fork_refcount_overflow();
    test_user_page_permissions();
    test_nx_unsupported_fallback();
    test_user_copy_page();
    test_user_va_layout();
    puts("Vmem tests passed");
    return 0;
}
