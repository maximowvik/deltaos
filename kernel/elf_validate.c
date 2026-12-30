/* kernel/elf_validate.c — ELF-002: полная проверка ELF64 до загрузки.
 *
 * Проверяются фиксированные поля ELF header, таблица program headers,
 * p_align и согласованность offset/vaddr, переполнения и границы файла,
 * разрешённое окно user VA, W^X, пересечения PT_LOAD (включая общие
 * страницы с разными правами), entry point в исполняемом сегменте и
 * безопасность 64->32-битных преобразований размеров. */

#include "elf_validate.h"

#include <stdbool.h>
#include <stddef.h>

#define EV_EHDR_SIZE 64u
#define EV_PHDR_SIZE 56u
#define EV_ET_EXEC   2u
#define EV_EM_X86_64 62u
#define EV_PT_LOAD   1u
#define EV_PF_X      1u
#define EV_PF_W      2u
#define EV_PF_R      4u
#define EV_PAGE_SIZE 4096ULL

static uint16_t ev_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ev_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t ev_rd64(const uint8_t *p)
{
    return (uint64_t)ev_rd32(p) | ((uint64_t)ev_rd32(p + 4) << 32);
}

static bool ev_range_ok(uint64_t start, uint64_t size, uint64_t limit)
{
    return start <= limit && size <= limit - start;
}

static bool ev_pages_ceil(uint64_t end, uint64_t *page_end)
{
    if (end > UINT64_MAX - (EV_PAGE_SIZE - 1u))
        return false;
    *page_end = (end + (EV_PAGE_SIZE - 1u)) & ~(EV_PAGE_SIZE - 1u);
    return true;
}

static uint64_t ev_page_floor(uint64_t addr)
{
    return addr & ~(EV_PAGE_SIZE - 1u);
}

const char *elf_validate_image(const uint8_t *buf, uint64_t file_len,
                               uint64_t prog_base, uint64_t load_limit,
                               elf_validated_image_t *out)
{
    uint16_t phnum, phentsize;
    uint64_t phoff, entry;
    uint32_t count = 0;
    uint32_t i;

    if (!buf || !out)
        return "invalid ELF validation arguments";
    if (file_len < EV_EHDR_SIZE)
        return "file too small for an ELF64 header";
    if (buf[0] != 0x7F || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F' ||
        buf[4] != 2 /* ELFCLASS64 */ ||
        buf[5] != 1 /* ELFDATA2LSB */ ||
        buf[6] != 1 /* EV_CURRENT */)
        return "not a 64-bit little-endian ELF file";
    if (ev_rd16(buf + 16) != EV_ET_EXEC ||
        ev_rd16(buf + 18) != EV_EM_X86_64)
        return "unsupported ELF type or machine";
    if (ev_rd32(buf + 20) != 1u)
        return "unsupported ELF version";
    if (ev_rd16(buf + 52) != EV_EHDR_SIZE)
        return "invalid ELF header size";

    phentsize = ev_rd16(buf + 54);
    phnum = ev_rd16(buf + 56);
    if (phentsize != EV_PHDR_SIZE)
        return "bad program header entry size";
    if (phnum == 0u || phnum > ELF_VALIDATE_MAX_SEGMENTS)
        return "bad program header count";
    phoff = ev_rd64(buf + 32);
    if (phoff < EV_EHDR_SIZE)
        return "bad program header offset";
    if (!ev_range_ok(phoff, (uint64_t)phnum * EV_PHDR_SIZE, file_len))
        return "bad program header table";
    if (prog_base >= load_limit)
        return "invalid program load area";

    entry = ev_rd64(buf + 24);
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = buf + phoff + (uint64_t)i * EV_PHDR_SIZE;
        uint32_t p_type = ev_rd32(ph);
        uint32_t flags = ev_rd32(ph + 4);
        uint64_t offset = ev_rd64(ph + 8);
        uint64_t vaddr = ev_rd64(ph + 16);
        uint64_t filesz = ev_rd64(ph + 32);
        uint64_t memsz = ev_rd64(ph + 40);
        uint64_t align = ev_rd64(ph + 48);
        uint64_t seg_end;
        uint64_t first_page, last_page;
        uint32_t j;

        if (p_type != EV_PT_LOAD)
            continue;
        if (memsz == 0u && filesz == 0u)
            continue;
        if (filesz > memsz)
            return "p_filesz exceeds p_memsz";
        if (offset > file_len || filesz > file_len - offset)
            return "segment extends past end of file";
        if (vaddr < prog_base || vaddr >= load_limit ||
            !ev_range_ok(vaddr, memsz, load_limit))
            return "segment outside the program load area";
        /* 64-битные размеры далее приводятся к 32-битным в загрузчике. */
        if (memsz > UINT32_MAX || filesz > UINT32_MAX)
            return "segment size exceeds 32-bit loader limit";
        if ((flags & EV_PF_W) && (flags & EV_PF_X))
            return "W^X violation: segment has both PF_W and PF_X";
        if (align > 1u) {
            if ((align & (align - 1u)) != 0u)
                return "segment p_align is not a power of two";
            if ((vaddr % align) != (offset % align))
                return "segment p_vaddr/p_offset alignment mismatch";
        }
        seg_end = vaddr + memsz;
        if (!ev_pages_ceil(seg_end, &last_page))
            return "segment page range overflow";
        first_page = ev_page_floor(vaddr);

        for (j = 0; j < count; j++) {
            const elf_validated_segment_t *prev = &out->segments[j];
            uint64_t prev_end = prev->vaddr + prev->memsz;
            uint64_t prev_first = ev_page_floor(prev->vaddr);
            uint64_t prev_last;

            if (vaddr < prev_end && prev->vaddr < seg_end)
                return "overlapping PT_LOAD segments";
            if (!ev_pages_ceil(prev_end, &prev_last))
                return "segment page range overflow";
            if (first_page < prev_last && prev_first < last_page &&
                (flags & (EV_PF_W | EV_PF_X)) !=
                    (prev->flags & (EV_PF_W | EV_PF_X)))
                return "conflicting page permissions between PT_LOAD segments";
        }

        out->segments[count].offset = offset;
        out->segments[count].vaddr = vaddr;
        out->segments[count].filesz = filesz;
        out->segments[count].memsz = memsz;
        out->segments[count].flags = flags;
        count++;
    }

    if (count == 0u)
        return "no PT_LOAD segments";
    {
        bool entry_ok = false;
        for (i = 0; i < count; i++) {
            const elf_validated_segment_t *seg = &out->segments[i];
            if ((seg->flags & EV_PF_X) &&
                entry >= seg->vaddr &&
                entry - seg->vaddr < seg->filesz) {
                entry_ok = true;
                break;
            }
        }
        if (!entry_ok)
            return "entry point is not inside an executable PT_LOAD segment";
    }
    out->entry = entry;
    out->segment_count = count;
    return NULL;
}
