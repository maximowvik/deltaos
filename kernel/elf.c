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
#include "elf_load_image.h"
#include "elf_validate.h"
#include "vmem.h"
#include "drivers/video/vga.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/fatfs/string.h"
#include "heap.h"
#include "physmem.h"
#include "process.h"
#include "sched.h"
#include "printk.h"
#include <stddef.h>
#include <stdint.h>

/* Сериализация загрузки ELF: файл читается во временный heap-буфер
 * точного размера, без фиксированного лимита 2 МиБ. */
static volatile int elf_buf_locked = 0;

static int elf_buf_acquire(void)
{
    return __sync_lock_test_and_set(&elf_buf_locked, 1) == 0 ? 0 : -1;
}

static void elf_buf_release(void)
{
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
    /* Keep kernel frames out of the user VA window (USER_VA_PROG_BASE..USER_VA_END)
     * so page tables/slabs cannot land where ELF loader writes segments/BSS. */
    physmem_reserve((uint64_t)USER_VA_PROG_BASE, (uint64_t)USER_VA_END);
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

static const char *elf_load_status_message(elf_load_status_t status)
{
    switch (status) {
    case ELF_LOAD_ERR_UNSUPPORTED:
        return "NX unsupported: cannot enforce W^X";
    case ELF_LOAD_ERR_MAP:
        return "out of memory or conflicting segment permissions";
    case ELF_LOAD_ERR_COPY:
        return "segment copy failed";
    case ELF_LOAD_ERR_STACK:
        return "out of memory mapping stack";
    case ELF_LOAD_ERR_CTX:
        return "out of memory mapping context page";
    case ELF_LOAD_ERR_INVALID:
        return "invalid ELF load arguments";
    default:
        return "ELF load failed";
    }
}

static void elf_scrub_free(uint8_t *buf, uint32_t len)
{
    if (!buf)
        return;
    for (uint32_t i = 0; i < len; i++)
        buf[i] = 0;
    kfree(buf);
}

static int elf_load_into_space_locked(const char *path, vm_space_t *space,
                                      uint64_t *entry_out)
{
    elf_validated_image_t image;
    const char *verr;
    elf_load_status_t st;
    unsigned int file_len = 0;
    uint32_t file_size = 0;
    int is_dir = 0;
    uint8_t *file_buf;

    if (!path || !*path || !space || !entry_out)
        return -1;
    if (!fs_stat_path(path, &file_size, &is_dir) || is_dir ||
        file_size == 0) {
        elf_error("cannot stat file", path);
        return -1;
    }
    file_buf = (uint8_t *)kmalloc(file_size);
    if (!file_buf) {
        elf_error("out of memory reading file", path);
        return -1;
    }
    if (!fs_read_file_full(path, file_buf, file_size, &file_len) ||
        file_len > file_size) {
        elf_error("cannot open or read file", path);
        elf_scrub_free(file_buf, file_len);
        return -1;
    }
    /* ELF-002: весь образ проверяется до первого map/alloc. Некорректный
     * ELF не создаёт ни одной страницы адресного пространства. */
    verr = elf_validate_image(file_buf, file_len,
                              (uint64_t)ELF_PROG_BASE,
                              (uint64_t)ELF_LOAD_LIMIT, &image);
    if (verr) {
        elf_error(verr, path);
        elf_scrub_free(file_buf, file_len);
        return -1;
    }
    /* ELF-003: фактическая загрузка вынесена в elf_load_image(); при
     * ошибке она сама освобождает все ресурсы OOM/mapping/cleanup. */
    st = elf_load_image(file_buf, &image, space);
    if (st != ELF_LOAD_OK) {
        elf_error(elf_load_status_message(st), path);
        elf_scrub_free(file_buf, file_len);
        return -1;
    }
    *entry_out = image.entry;
    /* В heap не остаются байты кода/данных загруженной программы. */
    elf_scrub_free(file_buf, file_len);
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
    if (ret != 0)
        vm_space_destroy(space); /* ELF-002: не оставлять частичный space */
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
