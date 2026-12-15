/* libdelta: user-space implementations of the kernel service names
 * used by DeltaOS programs, each a thin wrapper over int 0x80
 * (see kernel/syscall.h). The same-named block_* functions satisfy
 * reused kernel sources (e.g. drivers/filesystem/part.c) linked
 * into a program unchanged. See Documents/PROGRAMS.md. */
#include "libdelta.h"

static inline int sys_call1(int nr, uint32_t a1)
{
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(nr), "b"(a1)
                     : "memory");
    return ret;
}

static inline int sys_call2(int nr, uint32_t a1, uint32_t a2)
{
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(nr), "b"(a1), "c"(a2)
                     : "memory");
    return ret;
}

static inline int sys_call3(int nr, uint32_t a1, uint32_t a2, uint32_t a3)
{
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(nr), "b"(a1), "c"(a2), "d"(a3)
                     : "memory");
    return ret;
}

static inline int sys_call4(int nr, uint32_t a1, uint32_t a2, uint32_t a3,
                            uint32_t a4)
{
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(nr), "b"(a1), "c"(a2), "d"(a3), "S"(a4)
                     : "memory");
    return ret;
}

static inline int sys_call5(int nr, uint32_t a1, uint32_t a2, uint32_t a3,
                            uint32_t a4, uint32_t a5)
{
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(nr), "b"(a1), "c"(a2), "d"(a3), "S"(a4), "D"(a5)
                     : "memory");
    return ret;
}

void delta_exit(void)
{
    (void)sys_call1(SYS_EXIT, 0);
    for (;;) { } /* SYS_EXIT never returns; hang if it somehow does */
}

void vga_put_cell(int x, int y, char c, unsigned short fg_color,
                  unsigned short bg_color)
{
    (void)sys_call5(SYS_PUT_CELL, (uint32_t)x, (uint32_t)y, (uint32_t)(uint8_t)c,
                    fg_color, bg_color);
}

unsigned vga_screen_cols(void)
{
    return (unsigned)sys_call1(SYS_SCREEN_COLS, 0);
}

unsigned vga_screen_rows(void)
{
    return (unsigned)sys_call1(SYS_SCREEN_ROWS, 0);
}

void vga_cursor_set_visibility(int visible)
{
    (void)sys_call1(SYS_CURSOR_VISIBILITY, (uint32_t)visible);
}

void vga_clear_screen(void)
{
    (void)sys_call1(SYS_CLEAR_SCREEN, 0);
}

void delta_vga_print(const char *s)
{
    (void)sys_call1(SYS_WRITE_STRING, (uint32_t)s);
}

void delta_serial_print(const char *s)
{
    (void)sys_call1(SYS_WRITE_SERIAL, (uint32_t)s);
}

int keyboard_poll_key(void)
{
    return sys_call1(SYS_POLL_KEY, 0);
}

int keyboard_wait_key(void)
{
    return sys_call1(SYS_WAIT_KEY, 0);
}

int delta_read_dir(const char *path, struct sys_dirent *entries,
                    unsigned max_entries)
{
    return sys_call3(SYS_READ_DIR, (uint32_t)path, (uint32_t)entries,
                     max_entries);
}

int delta_mouse_state(struct sys_mouse_info *out)
{
    return sys_call1(SYS_MOUSE_STATE, (uint32_t)out);
}

int delta_get_cwd(char *buffer, unsigned capacity)
{
    return sys_call2(SYS_GET_CWD, (uint32_t)buffer, capacity);
}

/* --- block layer (declared in drivers/filesystem/block.h) --- */

void block_init(unsigned boot_kind, unsigned boot_number)
{
    (void)boot_kind;
    (void)boot_number; /* kernel enumerates devices itself */
}

int block_present(unsigned drive)
{
    return sys_call1(SYS_BLOCK_PRESENT, drive);
}

uint32_t block_sector_count(unsigned drive)
{
    return (uint32_t)sys_call1(SYS_BLOCK_SECTOR_COUNT, drive);
}

void block_model(unsigned drive, char *buffer, unsigned capacity)
{
    (void)sys_call3(SYS_BLOCK_MODEL, drive, (uint32_t)buffer, capacity);
}

int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    return sys_call3(SYS_BLOCK_READ, drive, lba, (uint32_t)buffer);
}

int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    return sys_call3(SYS_BLOCK_WRITE, drive, lba, (uint32_t)buffer);
}

int block_phys_read(unsigned drive, uint32_t lba, void *buffer)
{
    return block_read(drive, lba, buffer);
}

int block_phys_write(unsigned drive, uint32_t lba, const void *buffer)
{
    return block_write(drive, lba, buffer);
}

int block_kind(unsigned drive)
{
    (void)drive;
    return 0; /* unused by user programs / reused kernel sources */
}

void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    (void)drive;
    if (buffer && capacity) buffer[0] = '\0'; /* unused by user programs */
}

char block_letter(unsigned drive)
{
    return (char)sys_call1(SYS_BLOCK_LETTER, drive);
}

int block_drive_for_letter(char letter)
{
    return sys_call1(SYS_DRIVE_FOR_LETTER, (uint32_t)(uint8_t)letter);
}

unsigned block_boot_slot(void)
{
    return (unsigned)sys_call1(SYS_GET_CUR_DRIVE, 0);
}

int block_register_virtual(int kind, unsigned sub_index, uint32_t sectors,
                           const char *model, const char *name)
{
    (void)kind; (void)sub_index; (void)sectors; (void)model; (void)name;
    return -1; /* RAID assembly is a kernel job */
}

/* --- filesystem cache (declared in drivers/filesystem/fs.h) --- */

void fs_invalidate_drive(unsigned drive)
{
    (void)sys_call1(SYS_FS_INVALIDATE, drive);
}

unsigned fs_get_cur_drive(void)
{
    return (unsigned)sys_call1(SYS_GET_CUR_DRIVE, 0);
}

int fs_file_read(const char *path, void *buffer, unsigned capacity,
                 unsigned *out_len)
{
    return sys_call4(SYS_FILE_READ, (uint32_t)path, (uint32_t)buffer,
                     capacity, (uint32_t)out_len);
}

int fs_file_write(const char *path, const void *buffer, unsigned length)
{
    return sys_call3(SYS_FILE_WRITE, (uint32_t)path, (uint32_t)buffer, length);
}

unsigned keyboard_mods(void)
{
    return (unsigned)sys_call1(SYS_GET_MODS, 0);
}

unsigned delta_prog_args(char *buffer, unsigned capacity)
{
    return (unsigned)sys_call2(SYS_GET_ARGS, (uint32_t)buffer, capacity);
}

uint32_t delta_time(void)
{
    return (uint32_t)sys_call1(SYS_GET_TIME, 0);
}

int delta_datetime(struct sys_datetime *out)
{
    return sys_call1(SYS_GET_DATETIME, (uint32_t)out);
}

int delta_getpid(void)
{
    return sys_call1(SYS_GETPID, 0);
}

int delta_getppid(void)
{
    return sys_call1(SYS_GETPPID, 0);
}

int delta_setpgid(int pid, int pgid)
{
    return sys_call2(SYS_SETPGID, (uint32_t)pid, (uint32_t)pgid);
}

int delta_getpgid(int pid)
{
    return sys_call1(SYS_GETPGID, (uint32_t)pid);
}

int delta_fork(void)
{
    return sys_call1(SYS_FORK, 0);
}

int delta_exec(const char *path)
{
    return sys_call1(SYS_EXEC, (uint32_t)path);
}

int delta_wait(int pid, int *status)
{
    return sys_call2(SYS_WAIT, (uint32_t)pid, (uint32_t)status);
}

void delta_sleep(unsigned milliseconds)
{
    (void)sys_call1(SYS_SLEEP, milliseconds);
}

void delta_yield(void)
{
    (void)sys_call1(SYS_YIELD, 0);
}

void *delta_alloc(unsigned size)
{
    return (void *)(uintptr_t)sys_call1(SYS_MEM_ALLOC, size);
}

void delta_free(void *ptr)
{
    (void)sys_call1(SYS_MEM_FREE, (uint32_t)(uintptr_t)ptr);
}

void *delta_realloc(void *ptr, unsigned size)
{
    return (void *)(uintptr_t)sys_call2(SYS_MEM_REALLOC,
                                        (uint32_t)(uintptr_t)ptr, size);
}

int fs_open(const char *path, int flags)
{
    return sys_call2(SYS_OPEN, (uint32_t)path, (uint32_t)flags);
}

int fs_read(int fd, void *buffer, unsigned count)
{
    return sys_call3(SYS_READ, (uint32_t)fd, (uint32_t)buffer, count);
}

int fs_write(int fd, const void *buffer, unsigned count)
{
    return sys_call3(SYS_WRITE, (uint32_t)fd, (uint32_t)buffer, count);
}

int fs_close(int fd)
{
    return sys_call1(SYS_CLOSE, (uint32_t)fd);
}

int fs_seek(int fd, int offset, int whence)
{
    return sys_call3(SYS_LSEEK, (uint32_t)fd, (uint32_t)offset,
                     (uint32_t)whence);
}

int fs_stat(const char *path, unsigned *size, int *is_dir)
{
    return sys_call3(SYS_STAT, (uint32_t)path, (uint32_t)size,
                     (uint32_t)is_dir);
}

int fs_unlink(const char *path)
{
    return sys_call1(SYS_UNLINK, (uint32_t)path);
}

int fs_mkdir(const char *path)
{
    return sys_call1(SYS_MKDIR, (uint32_t)path);
}

int fs_rename(const char *old_path, const char *new_path)
{
    return sys_call2(SYS_RENAME, (uint32_t)old_path, (uint32_t)new_path);
}

void delta_set_cursor(int x, int y)
{
    (void)sys_call2(SYS_SET_CURSOR, (uint32_t)x, (uint32_t)y);
}

void delta_screen_save(void)
{
    (void)sys_call1(SYS_SCREEN_SAVE, 0);
}

void delta_screen_restore(void)
{
    (void)sys_call1(SYS_SCREEN_RESTORE, 0);
}
