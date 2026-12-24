#ifndef DELTA_ELF_H
#define DELTA_ELF_H

#include <stdint.h>
#include "vmem.h"

/* User program virtual layout (private window 0x400000..ELF_VA_END):
 * code/data/BSS at 0x400000..ELF_LOAD_LIMIT, stack below ELF_STACK_TOP
 * and a dedicated fork-resume context page at ELF_CTX_PAGE. Окно 60 МиБ
 * вмещает ELF/BSS, два DRM-framebuffer'а 1280x1024x32 (double buffering
 * композитора), буферы TUI-окон клиентов (включая shell и полноэкранные
 * mc/nano) и поверхность через shm. */
#define ELF_PROG_BASE        0x400000u
#define ELF_LOAD_LIMIT       0x3FEE000u
#define ELF_STACK_TOP        0x3FFE000u
#define ELF_STACK_PAGES      16u
/* Самая нижняя страница стека не маппится (guard page): переполнение
 * стека даёт #PF по ELF_STACK_GUARD вместо тихой порчи памяти. */
#define ELF_STACK_GUARD      (ELF_STACK_TOP - ELF_STACK_PAGES * VM_PAGE_SIZE)
#define ELF_CTX_PAGE         0x3FFE000u
#define ELF_VA_END           0x4000000u
/* Scratch-буфер ELF-загрузчика лежит внутри пользовательского окна и
 * маппится ядром отдельными 4 KiB страницами (см. vmem_init). */
#define ELF_SCRATCH_BASE     0x1000000u
#define ELF_SCRATCH_SIZE     0x200000u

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
