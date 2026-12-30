/* tests/test_elf_load.c — host fault-injection тесты ELF-003:
 * загрузка проверенного образа, очистка при OOM/mapping/NX-ошибках и
 * сохранность старого адресного пространства. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kernel/elf.h"
#include "kernel/elf_load_image.h"
#include "kernel/elf_validate.h"
#include "kernel/vmem.h"

#define FAKE_FRAMES 256u
#define FAKE_RAM_SIZE (FAKE_FRAMES * 4096u)
#define FAKE_PHYS_BASE 0x100000u
#define BUF_LEN 0x4000u
#define PHOFF 64u

typedef struct {
    uint8_t ram[FAKE_RAM_SIZE];
    uint8_t used[FAKE_FRAMES];
    uint16_t refs[FAKE_FRAMES];
    int alloc_budget;
} FakeRam;

static FakeRam fake;
static uint8_t g_file[BUF_LEN];

static uint8_t *ram_ptr(uint64_t phys)
{
    return fake.ram + (size_t)(phys - FAKE_PHYS_BASE);
}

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

static void reset_fake(void)
{
    memset(&fake, 0, sizeof(fake));
    fake.alloc_budget = -1;
}

static void create_space(vm_space_t *space)
{
    vm_ops_t ops;

    ops.ud = &fake;
    ops.frame_ptr = fake_frame_ptr;
    ops.alloc_frame = fake_alloc_frame;
    ops.free_frame = fake_free_frame;
    ops.refcounts = fake.refs;
    ops.refcount_base = FAKE_PHYS_BASE;
    ops.refcount_frames = FAKE_FRAMES;
    assert(vm_space_create(space, &ops) == VM_OK);
    assert(space->ready);
}

static uint64_t alloc_data(void)
{
    uint64_t phys = fake_alloc_frame(&fake);
    assert(phys != 0);
    return phys;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void set_phdr(unsigned idx, uint32_t type, uint32_t flags,
                     uint64_t offset, uint64_t vaddr, uint64_t filesz,
                     uint64_t memsz, uint64_t align)
{
    uint8_t *p = g_file + PHOFF + idx * 56u;

    put32(p + 0, type);
    put32(p + 4, flags);
    put64(p + 8, offset);
    put64(p + 16, vaddr);
    put64(p + 24, 0);
    put64(p + 32, filesz);
    put64(p + 40, memsz);
    put64(p + 48, align);
}

static void valid_fixture(void)
{
    memset(g_file, 0, sizeof(g_file));
    g_file[0] = 0x7F;
    g_file[1] = 'E';
    g_file[2] = 'L';
    g_file[3] = 'F';
    g_file[4] = 2;
    g_file[5] = 1;
    g_file[6] = 1;
    put16(g_file + 16, 2);
    put16(g_file + 18, 62);
    put32(g_file + 20, 1);
    put64(g_file + 24, ELF_PROG_BASE); /* entry */
    put64(g_file + 32, PHOFF);
    put16(g_file + 52, 64);
    put16(g_file + 54, 56);
    put16(g_file + 56, 2);
    /* RX text + BSS: [0x400000, 0x400200), file bytes 0x180. */
    set_phdr(0, 1, 1u | 4u, 0x1000, ELF_PROG_BASE,
             0x180, 0x200, 0x1000);
    memset(g_file + 0x1000, 0xA5, 0x180);
    /* RW data + BSS: [0x401000, 0x401200), file bytes 0x100. */
    set_phdr(1, 1, 2u | 4u, 0x2000, ELF_PROG_BASE + 0x1000u,
             0x100, 0x200, 0x1000);
    memset(g_file + 0x2000, 0x5A, 0x100);
}

static elf_load_status_t validate_and_load(vm_space_t *space,
                                           elf_validated_image_t *img)
{
    const char *err;

    valid_fixture();
    err = elf_validate_image(g_file, sizeof(g_file), ELF_PROG_BASE,
                             ELF_LOAD_LIMIT, img);
    assert(err == NULL);
    return elf_load_image(g_file, img, space);
}

static void test_success(void)
{
    vm_space_t sp;
    elf_validated_image_t img;
    uint64_t phys = 0, guard;
    uint32_t flags = 0;
    uint8_t *p;

    reset_fake();
    create_space(&sp);
    assert(validate_and_load(&sp, &img) == ELF_LOAD_OK);
    assert(sp.ready && img.entry == ELF_PROG_BASE);

    assert(vm_translate(&sp, ELF_PROG_BASE, &phys, &flags));
    assert((flags & VM_PAGE_USER) && !(flags & VM_PAGE_WRITABLE) &&
           !(flags & VM_PAGE_NX));
    p = ram_ptr(phys);
    for (unsigned i = 0; i < 0x180; i++)
        assert(p[i] == 0xA5);
    for (unsigned i = 0x180; i < 0x200; i++)
        assert(p[i] == 0);

    assert(vm_translate(&sp, ELF_PROG_BASE + 0x1000u, &phys, &flags));
    assert((flags & VM_PAGE_USER) && (flags & VM_PAGE_WRITABLE) &&
           (flags & VM_PAGE_NX));
    p = ram_ptr(phys);
    for (unsigned i = 0; i < 0x100; i++)
        assert(p[i] == 0x5A);
    for (unsigned i = 0x100; i < 0x200; i++)
        assert(p[i] == 0);

    assert(vm_translate(&sp, (uintptr_t)(ELF_STACK_TOP - VM_PAGE_SIZE),
                        &phys, &flags));
    assert((flags & VM_PAGE_USER) && (flags & VM_PAGE_WRITABLE) &&
           (flags & VM_PAGE_NX));
    guard = (uint64_t)ELF_STACK_TOP -
            (uint64_t)ELF_STACK_PAGES * VM_PAGE_SIZE;
    assert(!vm_translate(&sp, (uintptr_t)guard, 0, 0));
    assert(vm_translate(&sp, ELF_CTX_PAGE, &phys, &flags));
    assert((flags & VM_PAGE_USER) && (flags & VM_PAGE_WRITABLE) &&
           (flags & VM_PAGE_NX));

    vm_space_destroy(&sp);
    assert(fake_used_count() == 0u);
    printf("ELF load success and permissions: OK\n");
}

static void test_alloc_failure_cleanup(void)
{
    int failures = 0;
    int success = 0;

    for (int budget = 0; budget < 64; budget++) {
        vm_space_t sp;
        elf_validated_image_t img;
        elf_load_status_t st;

        reset_fake();
        create_space(&sp);
        valid_fixture();
        assert(elf_validate_image(g_file, sizeof(g_file), ELF_PROG_BASE,
                                  ELF_LOAD_LIMIT, &img) == NULL);
        fake.alloc_budget = budget;
        st = elf_load_image(g_file, &img, &sp);
        fake.alloc_budget = -1;
        if (st == ELF_LOAD_OK) {
            success++;
            assert(sp.ready);
            assert(fake_used_count() > 0u);
            vm_space_destroy(&sp);
            assert(fake_used_count() == 0u);
            break;
        }
        failures++;
        assert(!sp.ready);
        assert(fake_used_count() == 0u);
    }
    assert(failures > 0 && success == 1);
    printf("ELF load fault injection: %d allocation failures cleaned: OK\n",
           failures);
}

static void test_mapping_conflict_cleanup(void)
{
    vm_space_t sp;
    elf_validated_image_t img;
    uint64_t p;

    reset_fake();
    create_space(&sp);
    valid_fixture();
    assert(elf_validate_image(g_file, sizeof(g_file), ELF_PROG_BASE,
                              ELF_LOAD_LIMIT, &img) == NULL);
    p = alloc_data();
    assert(map_memory(&sp, ELF_PROG_BASE, p,
                      VM_PAGE_USER | VM_PAGE_WRITABLE) == VM_OK);
    assert(elf_load_image(g_file, &img, &sp) == ELF_LOAD_ERR_MAP);
    assert(!sp.ready);
    assert(fake_used_count() == 0u);
    printf("ELF load mapping-conflict cleanup: OK\n");
}

static void test_nx_unsupported_cleanup(void)
{
    vm_space_t sp;
    elf_validated_image_t img;

    reset_fake();
    create_space(&sp);
    valid_fixture();
    assert(elf_validate_image(g_file, sizeof(g_file), ELF_PROG_BASE,
                              ELF_LOAD_LIMIT, &img) == NULL);
    vm_host_set_nx_available(false);
    assert(elf_load_image(g_file, &img, &sp) ==
           ELF_LOAD_ERR_UNSUPPORTED);
    assert(!sp.ready);
    assert(fake_used_count() == 0u);
    vm_host_set_nx_available(true);
    printf("ELF load NX-unsupported cleanup: OK\n");
}

static void test_failed_load_keeps_old_space(void)
{
    vm_space_t old_sp, new_sp;
    elf_validated_image_t img;
    uint64_t old_phys, out = 0;

    reset_fake();
    create_space(&old_sp);
    old_phys = alloc_data();
    assert(map_memory(&old_sp, ELF_PROG_BASE, old_phys,
                      VM_PAGE_USER | VM_PAGE_WRITABLE | VM_PAGE_NX) ==
           VM_OK);
    create_space(&new_sp);
    valid_fixture();
    assert(elf_validate_image(g_file, sizeof(g_file), ELF_PROG_BASE,
                              ELF_LOAD_LIMIT, &img) == NULL);
    fake.alloc_budget = 0; /* mapping/alloc в новом пространстве падает */
    assert(elf_load_image(g_file, &img, &new_sp) == ELF_LOAD_ERR_MAP);
    fake.alloc_budget = -1;
    assert(!new_sp.ready);
    assert(old_sp.ready);
    assert(vm_translate(&old_sp, ELF_PROG_BASE, &out, NULL));
    assert(out == old_phys);
    assert(fake_is_used(old_phys));
    vm_space_destroy(&old_sp);
    assert(fake_used_count() == 0u);
    printf("failed load keeps old address space: OK\n");
}

int main(void)
{
    test_success();
    test_alloc_failure_cleanup();
    test_mapping_conflict_cleanup();
    test_nx_unsupported_cleanup();
    test_failed_load_keeps_old_space();
    puts("ELF load-image tests passed");
    return 0;
}
