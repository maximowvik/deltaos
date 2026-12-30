/* kernel/elf_load_image.c — ELF-003: загрузка проверенного ELF64-образа.
 *
 * Все проверки выполнены elf_validate_image() до вызова этой функции.
 * Здесь только выделение/отображение страниц, копирование file-backed
 * байтов, обнуление BSS и маппинг стека/контекстной страницы. При любой
 * ошибке адресное пространство уничтожается, поэтому частично
 * замапленных кадров не остаётся. */

#include "elf_load_image.h"

#include "elf.h"

#define PF_X 1u
#define PF_W 2u

static elf_load_status_t elf_load_fail(vm_space_t *space,
                                       elf_load_status_t status)
{
    vm_space_destroy(space);
    return status;
}

static int elf_copy_bytes(vm_space_t *space, uint64_t vaddr,
                          const uint8_t *src, uint32_t len)
{
    uint32_t off = 0;

    while (off < len) {
        uint64_t va = vaddr + off;
        uint64_t phys = 0;
        uint32_t chunk;
        uint8_t *page, *dst;

        if (!vm_translate(space, (uintptr_t)va, &phys, 0))
            return -1;
        chunk = (uint32_t)(VM_PAGE_SIZE - (va & (VM_PAGE_SIZE - 1u)));
        if (chunk > len - off)
            chunk = len - off;
        page = (uint8_t *)space->ops.frame_ptr(
            space->ops.ud, phys & ~(VM_PAGE_SIZE - 1u));
        if (!page)
            return -1;
        dst = page + (uint32_t)(phys & (VM_PAGE_SIZE - 1u));
        for (uint32_t i = 0; i < chunk; i++)
            dst[i] = src ? src[off + i] : 0;
        off += chunk;
    }
    return 0;
}

elf_load_status_t elf_load_image(const uint8_t *file_buf,
                                 const elf_validated_image_t *image,
                                 vm_space_t *space)
{
    uint32_t i;

    if (!file_buf || !image || !space || !space->ready)
        return ELF_LOAD_ERR_INVALID;
    /* ELF-001: без NX нельзя гарантировать W^X для data/stack. */
    if (!vmem_nx_enabled())
        return elf_load_fail(space, ELF_LOAD_ERR_UNSUPPORTED);

    for (i = 0; i < image->segment_count; i++) {
        const elf_validated_segment_t *seg = &image->segments[i];
        uint64_t va = seg->vaddr & ~(VM_PAGE_SIZE - 1u);
        uint64_t end = seg->vaddr + seg->memsz;
        uint32_t pte_flags = VM_PAGE_USER;

        if (seg->flags & PF_W)
            pte_flags |= VM_PAGE_WRITABLE;
        if (!(seg->flags & PF_X))
            pte_flags |= (uint32_t)VM_PAGE_NX;

        while (va < end) {
            int rc = vm_user_ensure_page(space, (uintptr_t)va, pte_flags, 0);
            if (rc == VM_ERR_UNSUPPORTED)
                return elf_load_fail(space, ELF_LOAD_ERR_UNSUPPORTED);
            if (rc != VM_OK)
                return elf_load_fail(space, ELF_LOAD_ERR_MAP);
            va += VM_PAGE_SIZE;
        }
        if (seg->filesz &&
            elf_copy_bytes(space, seg->vaddr,
                           file_buf + seg->offset, (uint32_t)seg->filesz) != 0)
            return elf_load_fail(space, ELF_LOAD_ERR_COPY);
        if (seg->memsz > seg->filesz &&
            elf_copy_bytes(space, seg->vaddr + seg->filesz, 0,
                           (uint32_t)(seg->memsz - seg->filesz)) != 0)
            return elf_load_fail(space, ELF_LOAD_ERR_COPY);
    }

    for (i = 0; i < ELF_STACK_PAGES; i++) {
        uint64_t va = (uint64_t)ELF_STACK_TOP -
                      (uint64_t)(i + 1u) * VM_PAGE_SIZE;
        /* Нижняя страница (ELF_STACK_GUARD) остаётся незамапленной. */
        if (i + 1u == ELF_STACK_PAGES)
            continue;
        if (vm_user_ensure_writable_page(space, (uintptr_t)va, 0) != VM_OK)
            return elf_load_fail(space, ELF_LOAD_ERR_STACK);
    }
    if (vm_user_ensure_writable_page(space, (uintptr_t)ELF_CTX_PAGE, 0) !=
        VM_OK)
        return elf_load_fail(space, ELF_LOAD_ERR_CTX);
    return ELF_LOAD_OK;
}
