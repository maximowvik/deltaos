#ifndef DELTA_ELF_H
#define DELTA_ELF_H

/* Load a 32-bit x86 ELF executable (ET_EXEC, PT_LOAD segments) from the
 * filesystem and run it on a private stack (see kernel/elf.c and
 * kernel/syscall_asm.S). The argument is handed to the program in EBX
 * with a kernel "resume" return address on its stack and normally
 * leaves via the SYS_EXIT syscall. Returns 0 when the program ran to
 * completion, -1 when loading failed (nothing was executed). */
int elf_load_and_run(const char *path, unsigned int arg);

/* Command-line tail for the running program (see SYS_GET_ARGS). The
 * shell stores everything after "<program.elf>" that is not a device
 * argument here; the program reads it back through the syscall. */
void elf_set_prog_args(const char *s);
const char *elf_get_prog_args(void);

/* Зарезервировать в physmem область программ (0x400000..0x800000) и
 * scratch-буфер загрузчика. Вызывать после physmem_init(), но до
 * vmem_init()/heap_init(): иначе page tables или slab'ы могут попасть
 * в адреса, куда ELF-загрузчик пишет сегменты и BSS. */
void elf_reserve_memory(void);

#endif
