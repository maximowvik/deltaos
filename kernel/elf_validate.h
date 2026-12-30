#ifndef DELTA_ELF_VALIDATE_H
#define DELTA_ELF_VALIDATE_H

#include <stdint.h>

/* ELF-002: чистая валидация ELF64-образа до выделения страниц.
 * Модуль не зависит от ядра/VM и покрыт host-тестом tests/test_elf.c.
 * Возвращает NULL при успехе и текст ошибки при отказе. */
#define ELF_VALIDATE_MAX_SEGMENTS 32u

typedef struct elf_validated_segment {
    uint64_t offset;
    uint64_t vaddr;
    uint64_t filesz;
    uint64_t memsz;
    uint32_t flags; /* ELF PF_R/PF_W/PF_X */
} elf_validated_segment_t;

typedef struct elf_validated_image {
    uint64_t entry;
    uint32_t segment_count;
    elf_validated_segment_t segments[ELF_VALIDATE_MAX_SEGMENTS];
} elf_validated_image_t;

const char *elf_validate_image(const uint8_t *buf, uint64_t file_len,
                               uint64_t prog_base, uint64_t load_limit,
                               elf_validated_image_t *out);

#endif /* DELTA_ELF_VALIDATE_H */
