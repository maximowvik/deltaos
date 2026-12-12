#ifndef DELTA_ELF_H
#define DELTA_ELF_H

/* Load a 32-bit x86 ELF executable (ET_EXEC, PT_LOAD segments) from the
 * filesystem and run it on a private stack (see kernel/elf.c and
 * kernel/syscall_asm.S). The argument is handed to the program in EBX
 * (the physical drive number for cfdisk); the program gets control
 * with a kernel "resume" return address on its stack and normally
 * leaves via the SYS_EXIT syscall. Returns 0 when the program ran to
 * completion, -1 when loading failed (nothing was executed). */
int elf_load_and_run(const char *path, unsigned int arg);

#endif
