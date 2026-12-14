/* kernel/elf.c — minimal ELF32 loader for user programs (the ELF programs in programs/).
 *
 * The whole file is read into a scratch buffer high above the program
 * area, each PT_LOAD segment is copied to its p_vaddr and the BSS tail
 * (p_memsz > p_filesz) is zeroed, then control jumps to e_entry on the
 * program stack via elf_run_entry (kernel/syscall_asm.S). There is no
 * paging and no ring separation yet: segments keep their link

 * and talk to the kernel through int 0x80 (kernel/syscall.c).
 *
 * The previous kernel/elf.c in this repository was never linked into
 * the kernel and misparsed ELF headers; this replaces it.
 */
#include "elf.h"
#include "drivers/video/vga.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/fatfs/string.h"
#include "physmem.h"
#include <stddef.h>
#include <stdint.h>

/* Program load area: 0x400000..0x800000. The top 64 KiB are stack. */
#define PROG_BASE       0x400000u
#define PROG_STACK_TOP  0x800000u
#define PROG_LOAD_LIMIT (PROG_STACK_TOP - 0x10000u)
/* Scratch area for the raw file, well clear of the program area. */
#define ELF_FILE_BUF    ((void *)(uintptr_t)0x1000000u)
#define ELF_FILE_CAP    0x200000u /* 2 MiB */

extern void elf_run_entry(unsigned int entry, unsigned int stack_top,
                          unsigned int arg);

/* Command-line tail forwarded to the user program (the shell parses the
 * "<program.elf> <args>" line). The current contract keeps `arg` as the
 * physical drive number passed in EBX; any remaining words after the
 * program name that are not a device argument are stored here and made
 * available to the program via SYS_GET_ARGS. Only one program runs at a
 * time, so a single static buffer is enough. */
#define ELF_ARGS_CAP 128
static char elf_args[ELF_ARGS_CAP];

void elf_set_prog_args(const char *s)
{
    unsigned i = 0;
    if (!s) s = "";
    while (s[i] && i + 1 < ELF_ARGS_CAP) {
        elf_args[i] = s[i];
        ++i;
    }
    elf_args[i] = '\0';
}

const char *elf_get_prog_args(void)
{
    return elf_args;
}

void elf_reserve_memory(void)
{
    physmem_reserve(PROG_BASE, PROG_STACK_TOP);
    physmem_reserve((uint32_t)(uintptr_t)ELF_FILE_BUF,
                    (uint32_t)(uintptr_t)ELF_FILE_BUF + ELF_FILE_CAP);
}

typedef struct {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} elf32_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} elf32_phdr_t;

#define ELF_ET_EXEC 2u
#define ELF_EM_386  3u
#define PT_LOAD     1u

static void elf_error(const char *what, const char *path)
{
    print_string("elf: ", VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(what, VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(": ", VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(path, VGA_LIGHTRED, COLOR_DEFAULT);
    print_string("\n", VGA_LIGHTRED, COLOR_DEFAULT);
}

int elf_load_and_run(const char *path, unsigned int arg)
{
    elf32_ehdr_t *ehdr;
    unsigned int file_len = 0;
    unsigned int i;
    int entry_ok = 0;

    if (!path || !*path) return -1;
    if (!fs_read_file_full(path, ELF_FILE_BUF, ELF_FILE_CAP, &file_len)) {
        elf_error("cannot open or read file", path);
        return -1;
    }
    if (file_len < sizeof(elf32_ehdr_t)) {
        elf_error("file too small for an ELF header", path);
        return -1;
    }
    ehdr = (elf32_ehdr_t *)ELF_FILE_BUF;
    if (ehdr->e_ident[0] != 0x7F || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F' ||
        ehdr->e_ident[4] != 1 /* ELFCLASS32 */ ||
        ehdr->e_ident[5] != 1 /* ELFDATA2LSB */) {
        elf_error("not a 32-bit little-endian ELF file", path);
        return -1;
    }
    if (ehdr->e_type != ELF_ET_EXEC || ehdr->e_machine != ELF_EM_386) {
        elf_error("unsupported ELF type or machine", path);
        return -1;
    }
    if (ehdr->e_phentsize != sizeof(elf32_phdr_t) || !ehdr->e_phnum ||
        ehdr->e_phnum > 32 ||
        ehdr->e_phoff > file_len ||
        (unsigned int)ehdr->e_phnum * sizeof(elf32_phdr_t) >
            file_len - ehdr->e_phoff) {
        elf_error("bad program header table", path);
        return -1;
    }

    for (i = 0; i < ehdr->e_phnum; ++i) {
        const elf32_phdr_t *ph =
            (const elf32_phdr_t *)((const uint8_t *)ELF_FILE_BUF +
                                   ehdr->e_phoff +
                                   i * sizeof(elf32_phdr_t));
        uint8_t *dst;
        const uint8_t *src;
        if (ph->p_type != PT_LOAD) continue;
        /* Empty segment (e.g. a program with no .data/.bss gets a
         * zero-length RW PT_LOAD at vaddr 0 from the linker): it maps
         * no bytes, so skip it before the load-area bounds check. */
        if (ph->p_memsz == 0 && ph->p_filesz == 0) continue;
        if (ph->p_filesz > ph->p_memsz ||
            ph->p_offset > file_len ||
            ph->p_filesz > file_len - ph->p_offset) {
            elf_error("segment extends past end of file", path);
            return -1;
        }
        if (ph->p_vaddr < PROG_BASE || ph->p_vaddr > PROG_LOAD_LIMIT ||
            ph->p_memsz > PROG_LOAD_LIMIT - ph->p_vaddr) {
            elf_error("segment outside the program load area", path);
            return -1;
        }
        dst = (uint8_t *)(uintptr_t)ph->p_vaddr;
        src = (const uint8_t *)ELF_FILE_BUF + ph->p_offset;
        memcpy(dst, src, ph->p_filesz);
        if (ph->p_memsz > ph->p_filesz)
            memset(dst + ph->p_filesz, 0, ph->p_memsz - ph->p_filesz);
        if (ehdr->e_entry >= ph->p_vaddr &&
            ehdr->e_entry < ph->p_vaddr + ph->p_filesz)
            entry_ok = 1;
    }
    if (!entry_ok) {
        elf_error("entry point is not inside any loaded segment", path);
        return -1;
    }

    elf_run_entry(ehdr->e_entry, PROG_STACK_TOP, arg);
    return 0;
}
