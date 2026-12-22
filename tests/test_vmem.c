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

#define FAKE_FRAMES 256u
#define FAKE_RAM_SIZE (FAKE_FRAMES * VM_PAGE_SIZE)
/* База фейковой RAM ненулевая, как PHYS_BASE_ADDR в ядре: физический
 * адрес 0 у vmem — маркер исчерпания аллокатора, кадром быть не может. */
#define FAKE_PHYS_BASE 0x100000u

typedef struct {
    uint8_t ram[FAKE_RAM_SIZE];
    uint8_t used[FAKE_FRAMES];
    uint16_t refs[FAKE_FRAMES];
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

    /* Диапазоны нулевой длины и за границей 4 GiB недопустимы. */
    assert(vm_map_range(&sp, 0xA00000u, phys[0], 0, VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(vm_map_range(&sp, 0xFFFFF000u, phys[0], 2u, VM_PAGE_WRITABLE) == VM_ERR_INVAL);
    assert(vm_unmap_range(&sp, 0xFFFFF000u, 2u) == VM_ERR_INVAL);

    assert(vm_unmap_range(&sp, 0x800000u, 4u) == VM_OK);
    assert(vm_mapped_pages(&sp) == 1u);
    for (i = 0; i < 4; i++)
        assert(!fake_is_used(phys[i]));
    assert(vm_unmap_range(&sp, 0x800000u, 2u) == VM_ERR_NOTFOUND);

    vm_space_destroy(&sp); /* уберёт и keep-страницу */
    assert(fake_used_count() == 0u);
    printf("ranges: OK\n");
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

    /* Теперь у родителя refcount==1: запись разрешится на месте. */
    assert(vm_cow_resolve(&parent, va) == VM_OK);
    assert(vm_translate(&parent, va, &phys, &flags));
    assert(phys == pa && (flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, pa) == 1u);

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
    uint64_t p1, p2, filler[FAKE_FRAMES];
    uint32_t nfill = 0, flags;

    reset_fake();
    create_space(&parent, true);
    p1 = alloc_data();
    p2 = alloc_data();
    /* Две страницы в разных PDE: fork'у нужны PD + две PT на ребёнка. */
    assert(map_memory(&parent, 0x400000u, p1, VM_PAGE_WRITABLE) == VM_OK);
    assert(map_memory(&parent, 0x800000u, p2, VM_PAGE_WRITABLE) == VM_OK);

    /* Оставляем ровно два свободных кадра: PD и первую PT ребёнка
     * хватит, на вторую PT — нет. Родитель обязан остаться как был. */
    while (fake_used_count() < FAKE_FRAMES - 2u) {
        uint64_t f = fake_alloc_frame(&fake);
        assert(f != 0);
        filler[nfill++] = f;
    }
    memset(&child, 0, sizeof(child));
    assert(vm_space_fork(&parent, &child) == VM_ERR_NOMEM);
    assert(!child.ready);
    assert(vm_translate(&parent, 0x400000u, NULL, &flags));
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_translate(&parent, 0x800000u, NULL, &flags));
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, p1) == 1u);
    assert(vm_frame_refcount(&parent, p2) == 1u);

    while (nfill > 0)
        fake_free_frame(&fake, filler[--nfill]);
    vm_space_destroy(&parent);
    assert(fake_used_count() == 0u);
    printf("fork rollback on nomem: OK\n");
}

static void test_fork_refcount_overflow(void)
{
    vm_space_t parent, child;
    uint64_t p;
    uint32_t flags;

    reset_fake();
    create_space(&parent, true);
    p = alloc_data();
    assert(map_memory(&parent, 0x400000u, p, VM_PAGE_WRITABLE) == VM_OK);
    fake.refs[(p - FAKE_PHYS_BASE) / VM_PAGE_SIZE] = 0xFFFFu; /* переполнен */
    memset(&child, 0, sizeof(child));
    assert(vm_space_fork(&parent, &child) == VM_ERR_REFCOUNT);
    assert(!child.ready);
    assert(vm_translate(&parent, 0x400000u, NULL, &flags));
    assert((flags & VM_PAGE_WRITABLE) && !(flags & VM_PAGE_COW));
    assert(vm_frame_refcount(&parent, p) == 0xFFFFu);
    printf("fork refcount overflow: OK\n");
}

int main(void)
{
    test_basic_map_unmap();
    test_no_ref_mapping();
    test_ranges();
    test_nomem_rollback();
    test_cow_fork_and_faults();
    test_fork_requires_refcounts();
    test_fork_rollback_on_nomem();
    test_fork_refcount_overflow();
    puts("Vmem tests passed");
    return 0;
}
