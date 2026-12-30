#ifndef DELTA_ELF_LOAD_IMAGE_H
#define DELTA_ELF_LOAD_IMAGE_H

#include <stdint.h>

#include "elf_validate.h"
#include "vmem.h"

/* ELF-003: загрузка уже проверенного образа в свежее адресное
 * пространство. При любой ошибке освобождает все ресурсы (включая
 * уничтожение переданного vm_space), чтобы не оставлять частично
 * замапленное пространство. Не зависит от ФС/процессов и тестируется на
 * хосте через fake vm_ops_t (tests/test_elf_load.c). */
typedef enum elf_load_status {
    ELF_LOAD_OK = 0,
    ELF_LOAD_ERR_INVALID,
    ELF_LOAD_ERR_UNSUPPORTED,
    ELF_LOAD_ERR_MAP,
    ELF_LOAD_ERR_COPY,
    ELF_LOAD_ERR_STACK,
    ELF_LOAD_ERR_CTX
} elf_load_status_t;

elf_load_status_t elf_load_image(const uint8_t *file_buf,
                                 const elf_validated_image_t *image,
                                 vm_space_t *space);

#endif /* DELTA_ELF_LOAD_IMAGE_H */
