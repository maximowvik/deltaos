#ifndef DELTA_ELF_H
#define DELTA_ELF_H

#include <stdint.h>
#include "vmem.h"
#include "user_va.h"

/* User program virtual layout (private window ELF_PROG_BASE..ELF_VA_END):
 * regular region [ELF_PROG_BASE, ELF_LOAD_LIMIT) holds the ELF image, heap,
 * stack and the fork context page; large MMIO/VRAM mappings go into a
 * dedicated region [ELF_MMIO_BASE, ELF_MMIO_LIMIT) — the naive layout mapped
 * the whole reported VRAM inside the same window and could not fit.
 * Окно 60 МиБ вмещает ELF/BSS, стек, fork context page и scratch-буфер
 * загрузчика; свободная область резервируется под large-MMIO (VRAM/FB).
 * Источник истины для констант и валидаторов — kernel/user_va.h (SYS-005). */
#define ELF_PROG_BASE        USER_VA_PROG_BASE
#define ELF_LOAD_LIMIT       USER_VA_LOAD_LIMIT
#define ELF_STACK_TOP        USER_VA_STACK_TOP
#define ELF_STACK_PAGES      USER_VA_STACK_PAGES
/* Самая нижняя страница стека не маппится (guard page): переполнение
 * стека даёт #PF по ELF_STACK_GUARD вместо тихой порчи памяти. */
#define ELF_STACK_GUARD      USER_VA_STACK_GUARD
#define ELF_CTX_PAGE         USER_VA_CTX_PAGE
#define ELF_MMIO_BASE        USER_VA_MMIO_BASE
#define ELF_MMIO_LIMIT       USER_VA_MMIO_LIMIT
#define ELF_VA_END           USER_VA_END
/* Scratch-буфер ELF-загрузчика (kernel-only), внутри регулярной области. */
#define ELF_SCRATCH_BASE     USER_VA_SCRATCH_BASE
#define ELF_SCRATCH_SIZE     USER_VA_SCRATCH_SIZE

/* Ограничение на размер одного large-MMIO маппинга. Вся VRAM не маппится:
 * система резервирует только нужный объём (кадр + double-buffering +
 * cursor/overlay), адаптер может иметь и 2 GiB, и 512 MiB. */
#define ELF_MMIO_MAP_MAX     USER_VA_MMIO_MAP_MAX

/* Load ELF32 PT_LOAD segments into a fresh user vm_space (allocating and
 * mapping every page); also maps the user stack and fork context page.
 * Returns 0 and the entry point, or -1 with an error printed. */
int elf_load_into_space(const char *path, vm_space_t *space,
                        uint64_t *entry_out);

/* Spawn an isolated user process for an ELF file, wait for its exit and
 * reap it. Returns 0 when the program ran to completion, -1 on load error. */
int elf_load_and_run(const char *path, unsigned int arg);

/* Jump into a prepared user frame in a new address space (does not return):
 * loads CR3, switches to the vm_space and iret's into the frame. */
void elf_enter_user_frame(uint64_t frame_esp, uint64_t cr3, void *space);

/* Command-line tail for the running program (see SYS_GET_ARGS). The
 * shell stores everything after "<program.elf>" that is not a device
 * argument here; the program reads it back through the syscall. */
void elf_set_prog_args(const char *s);
const char *elf_get_prog_args(void);

/* Зарезервировать в physmem область программ (0x400000..0x1000000) и
 * scratch-буфер загрузчика. Вызывать после physmem_init(), но до
 * vmem_init()/heap_init(): иначе page tables или slab'ы могут попасть
 * в адреса, куда ELF-загрузчик пишет сегменты и BSS. */
void elf_reserve_memory(void);

#endif
