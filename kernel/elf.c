/* kernel/elf.c — minimal ELF64 loader for isolated user programs.
 *
 * The whole file is read into a scratch buffer high above the program
 * area, each PT_LOAD segment is copied into pages of a fresh user
 * address space (mapped through vm_user_ensure_page) and the BSS tail
 * (p_memsz > p_filesz) is zeroed. User stack and fork context page are
 * mapped too. process.c then creates a scheduler task for the process;
 * its instruction fetch/data accesses use the private PDE index 1 while
 * kernel mappings stay shared for syscalls and interrupts.
 */
#include "elf.h"
#include "vmem.h"
#include "drivers/video/vga.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/fatfs/string.h"
#include "physmem.h"
#include "process.h"
#include "sched.h"
#include "printk.h"
#include <stddef.h>
#include <stdint.h>

/* Scratch area for the raw file, well clear of the program area. */
#define ELF_FILE_BUF    ((void *)(uintptr_t)ELF_SCRATCH_BASE)
#define ELF_FILE_CAP    ELF_SCRATCH_SIZE /* 2 MiB */

/* Защита scratch-буфера от одновременной загрузки двух ELF и очистка
 * после каждой загрузки (в буфере не остаются байты кода программ). */
static volatile int elf_buf_locked = 0;

static int elf_buf_acquire(void)
{
    return __sync_lock_test_and_set(&elf_buf_locked, 1) == 0 ? 0 : -1;
}

static void elf_buf_release(void)
{
    volatile uint64_t *p =
        (volatile uint64_t *)(uintptr_t)ELF_FILE_BUF;
    const uint32_t words = (uint32_t)(ELF_FILE_CAP / sizeof(uint64_t));
    for (uint32_t i = 0; i < words; i++)
        p[i] = 0;
    __sync_lock_release(&elf_buf_locked);
}

/* Command-line tail forwarded to the user program (the shell parses the
 * "<program.elf> <args>" line). The args are stored per process in
 * kernel/process.c; spawn copies them into the child before it starts. */
void elf_set_prog_args(const char *s)
{
    (void)proc_set_prog_args(proc_current_pid(), s);
}

const char *elf_get_prog_args(void)
{
    return proc_get_prog_args(proc_current_pid());
}

void elf_reserve_memory(void)
{
    /* Keep kernel frames out of the user VA window (0x400000..ELF_VA_END) so
     * identity accesses to physical frames never alias user virtual pages. */
    physmem_reserve((uint64_t)ELF_PROG_BASE, (uint64_t)ELF_VA_END);
    physmem_reserve((uint64_t)(uintptr_t)ELF_FILE_BUF,
                    (uint64_t)(uintptr_t)ELF_FILE_BUF + ELF_FILE_CAP);
    /* Временные загрузочные таблицы, GDT и переходник (boot/longmode.asm,
     * boot/efi/pm32.S) на 0x100000..0x107FFF используются до переключения
     * CR3 в vmem_init() — не отдаём их аллокатору заранее. */
    physmem_reserve(0x100000u, 0x108000u);
}

typedef struct {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} elf64_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} elf64_phdr_t;

#define ELF_ET_EXEC 2u
#define ELF_EM_X86_64 62u
#define PT_LOAD     1u
#define PF_X        1u
#define PF_W        2u
#define PF_R        4u

static void elf_error(const char *what, const char *path)
{
    print_string("elf: ", VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(what, VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(": ", VGA_LIGHTRED, COLOR_DEFAULT);
    print_string(path, VGA_LIGHTRED, COLOR_DEFAULT);
    print_string("\n", VGA_LIGHTRED, COLOR_DEFAULT);
    klog_print(KLOG_WARNING, "[elf] %s: %s\n",
               what ? what : "error", path ? path : "?");
}

static int elf_ensure_segment_pages(vm_space_t *space, uint64_t start,
                                    uint64_t end, uint32_t flags)
{
    uint64_t va = start & VM_PAGE_MASK;

    while (va < end) {
        int rc = vm_user_ensure_page(space, (uintptr_t)va, flags, 0);
        if (rc == VM_ERR_UNSUPPORTED)
            return -2;
        if (rc != VM_OK)
            return -1;
        va += VM_PAGE_SIZE;
    }
    return 0;
}

static int elf_copy_to_space(vm_space_t *space, uint64_t vaddr,
                             const uint8_t *src, uint32_t len)
{
    uint32_t off = 0;

    while (off < len) {
        uint64_t va = vaddr + off;
        uint64_t phys = 0; uint32_t chunk;
        uint8_t *dst;

        if (!vm_translate(space, (uintptr_t)va, &phys, 0))
            return -1;
        chunk = VM_PAGE_SIZE - (unsigned)(va & (VM_PAGE_SIZE - 1u));
        if (chunk > len - off)
            chunk = len - off;
        dst = (uint8_t *)(uintptr_t)phys;
        for (uint32_t i = 0; i < chunk; i++)
            dst[i] = src ? src[off + i] : 0;
        off += chunk;
    }
    return 0;
}

static int elf_load_into_space_locked(const char *path, vm_space_t *space,
                                      uint64_t *entry_out)
{
    elf64_ehdr_t *ehdr;
    unsigned int file_len = 0;
    unsigned int i;
    int entry_ok = 0;

    if (!path || !*path || !space || !entry_out)
        return -1;
    if (!fs_read_file_full(path, ELF_FILE_BUF, ELF_FILE_CAP, &file_len)) {
        elf_error("cannot open or read file", path);
        return -1;
    }
    if (file_len < sizeof(elf64_ehdr_t)) {
        elf_error("file too small for an ELF64 header", path);
        return -1;
    }
    ehdr = (elf64_ehdr_t *)ELF_FILE_BUF;
    if (ehdr->e_ident[0] != 0x7F || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F' ||
        ehdr->e_ident[4] != 2 /* ELFCLASS64 */ ||
        ehdr->e_ident[5] != 1 /* ELFDATA2LSB */) {
        elf_error("not a 64-bit little-endian ELF file", path);
        return -1;
    }
    if (ehdr->e_type != ELF_ET_EXEC || ehdr->e_machine != ELF_EM_X86_64) {
        elf_error("unsupported ELF type or machine", path);
        return -1;
    }
    /* Безопасная политика fallback (ELF-001): без аппаратного NX
     * невозможно гарантировать W^X (стек/heap/data не исполняемые),
     * поэтому ELF-программы не запускаются, а ошибка выводится явно. */
    if (!vmem_nx_enabled()) {
        elf_error("NX unsupported: cannot enforce W^X", path);
        return -1;
    }
    if (ehdr->e_phentsize != sizeof(elf64_phdr_t) || !ehdr->e_phnum ||
        ehdr->e_phnum > 32 ||
        ehdr->e_phoff > (uint64_t)file_len ||
        (uint64_t)ehdr->e_phnum * sizeof(elf64_phdr_t) >
            (uint64_t)file_len - ehdr->e_phoff) {
        elf_error("bad program header table", path);
        return -1;
    }

    for (i = 0; i < ehdr->e_phnum; ++i) {
        const elf64_phdr_t *ph =
            (const elf64_phdr_t *)((const uint8_t *)ELF_FILE_BUF +
                                   ehdr->e_phoff +
                                   i * sizeof(elf64_phdr_t));
        const uint8_t *src;
        uint64_t seg_end;
        uint32_t pte_flags;

        if (ph->p_type != PT_LOAD) continue;
        if (ph->p_memsz == 0 && ph->p_filesz == 0) continue;
        if (ph->p_filesz > ph->p_memsz ||
            ph->p_offset > (uint64_t)file_len ||
            ph->p_filesz > (uint64_t)file_len - ph->p_offset) {
            elf_error("segment extends past end of file", path);
            return -1;
        }
        if (ph->p_vaddr < (uint64_t)ELF_PROG_BASE ||
            ph->p_vaddr >= (uint64_t)ELF_LOAD_LIMIT ||
            ph->p_memsz > (uint64_t)ELF_LOAD_LIMIT - ph->p_vaddr) {
            elf_error("segment outside the program load area", path);
            return -1;
        }
        if (ph->p_memsz == 0)
            continue;
        seg_end = ph->p_vaddr + ph->p_memsz;
        if ((ph->p_flags & PF_W) && (ph->p_flags & PF_X)) {
            elf_error("W^X violation: segment has both PF_W and PF_X", path);
            return -1;
        }
        pte_flags = VM_PAGE_USER;
        if (ph->p_flags & PF_W)
            pte_flags |= VM_PAGE_WRITABLE;
        if (!(ph->p_flags & PF_X))
            pte_flags |= (uint32_t)VM_PAGE_NX;
        if ((pte_flags & (uint32_t)VM_PAGE_NX) && !vmem_nx_enabled()) {
            elf_error("NX unsupported: cannot enforce W^X", path);
            return -1;
        }
        {
            int rc = elf_ensure_segment_pages(space, ph->p_vaddr, seg_end,
                                              pte_flags);
            if (rc == -2) {
                elf_error("NX unsupported: cannot enforce W^X", path);
                return -1;
            }
            if (rc != 0) {
                elf_error("out of memory or conflicting segment permissions",
                          path);
                return -1;
            }
        }
        src = (const uint8_t *)ELF_FILE_BUF + ph->p_offset;
        if (ph->p_filesz &&
            elf_copy_to_space(space, ph->p_vaddr, src,
                              (uint32_t)ph->p_filesz) != 0) {
            elf_error("segment copy failed", path);
            return -1;
        }
        if (ph->p_memsz > ph->p_filesz &&
            elf_copy_to_space(space, ph->p_vaddr + ph->p_filesz, 0,
                              (uint32_t)(ph->p_memsz - ph->p_filesz)) != 0) {
            elf_error("bss zeroing failed", path);
            return -1;
        }
        if ((ph->p_flags & PF_X) && ehdr->e_entry >= ph->p_vaddr &&
            ehdr->e_entry < ph->p_vaddr + ph->p_filesz)
            entry_ok = 1;
    }
    if (!entry_ok) {
        elf_error("entry point is not inside an executable PT_LOAD segment",
                  path);
        return -1;
    }

    for (i = 0; i < ELF_STACK_PAGES; i++) {
        uint32_t va = ELF_STACK_TOP - (i + 1u) * VM_PAGE_SIZE;
        /* i == ELF_STACK_PAGES-1 — самая нижняя страница (ELF_STACK_GUARD):
         * оставляем её незамапленной для детекции stack overflow. */
        if (i + 1u == ELF_STACK_PAGES)
            continue;
        if (vm_user_ensure_writable_page(space, va, 0) != VM_OK) {
            elf_error("out of memory mapping stack", path);
            return -1;
        }
    }
    if (vm_user_ensure_writable_page(space, ELF_CTX_PAGE, 0) != VM_OK) {
        elf_error("out of memory mapping context page", path);
        return -1;
    }
    *entry_out = ehdr->e_entry;
    return 0;
}

int elf_load_into_space(const char *path, vm_space_t *space,
                        uint64_t *entry_out)
{
    int ret;

    if (!path || !*path || !space || !entry_out)
        return -1;
    while (elf_buf_acquire() != 0)
        sched_yield();
    ret = elf_load_into_space_locked(path, space, entry_out);
    elf_buf_release();
    return ret;
}

int elf_load_and_run(const char *path, unsigned int arg)
{
    int pid;
    int parent = proc_current_pid();

    if (parent <= 0)
        parent = PROC_PID_INIT;
    if (!vmem_paging_enabled()) {
        elf_error("paging is required to run programs", path ? path : "?");
        return -1;
    }
    pid = proc_spawn_elf_from(parent, path, arg);
    if (pid < 0)
        return -1;
    for (;;) {
        int status = 0;
        int r = proc_wait(parent, pid, &status);
        if (r == pid)
            return 0;
        if (r < 0)
            return -1;
        if (!sched_block_wait(SCHED_WAIT_PROC, parent, (uint32_t)pid, 0u))
            sched_yield();
    }
}
