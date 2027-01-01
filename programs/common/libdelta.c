/* libdelta: user-space implementations of the kernel service names
 * used by DeltaOS programs, each a thin wrapper over syscall/sysret
 * (see kernel/syscall.h and kernel/syscall_asm.S). The same-named
 * block_* functions satisfy reused kernel sources (e.g. drivers/
 * filesystem/part.c) linked into a program unchanged. See Documents/PROGRAMS.md. */
#include "libdelta.h"
#ifndef DELTAOS_USE_MUSL
#include "pthread.h"
#include "semaphore.h"
#endif

extern void __delta_thread_start(void);

static inline int sys_call1(int nr, uint32_t a1)
{
    int ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static inline int sys_call2(int nr, uint32_t a1, uint32_t a2)
{
    int ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1),
                       "S"((uint64_t)a2)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static inline int sys_call3(int nr, uint32_t a1, uint32_t a2, uint32_t a3)
{
    int ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1),
                       "S"((uint64_t)a2), "d"((uint64_t)a3)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static inline int sys_call4(int nr, uint32_t a1, uint32_t a2, uint32_t a3,
                            uint32_t a4)
{
    int ret;
    register uint64_t r10 __asm__("r10") = (uint64_t)a4;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1),
                       "S"((uint64_t)a2), "d"((uint64_t)a3), "r"(r10)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static inline int sys_call5(int nr, uint32_t a1, uint32_t a2, uint32_t a3,
                            uint32_t a4, uint32_t a5)
{
    int ret;
    register uint64_t r10 __asm__("r10") = (uint64_t)a4;
    register uint64_t r8 __asm__("r8") = (uint64_t)a5;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1),
                       "S"((uint64_t)a2), "d"((uint64_t)a3), "r"(r10),
                       "r"(r8)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

/* 64-bit pointer-returning wrappers (x86_64 long mode). */
static inline uintptr_t sys_call_ptr1(int nr, uint32_t a1)
{
    uintptr_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static inline uintptr_t sys_call_ptr2(int nr, uint32_t a1, uint32_t a2)
{
    uintptr_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"((uint64_t)(uint32_t)nr), "D"((uint64_t)a1),
                       "S"((uint64_t)a2)
                     : "rcx", "r11", "memory", "cc");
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

void vga_put_cell_cp(int x, int y, unsigned int cp,
                     unsigned short fg_color, unsigned short bg_color)
{
    (void)sys_call5(SYS_PUT_CELL_CP, (uint32_t)x, (uint32_t)y, (uint32_t)cp,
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
    (void)sys_call1(SYS_WRITE_STRING, (uint32_t)(uintptr_t)s);
}

void delta_serial_print(const char *s)
{
    (void)sys_call1(SYS_WRITE_SERIAL, (uint32_t)(uintptr_t)s);
}

int delta_serial_read(uint8_t *buf, uint32_t capacity)
{
    return sys_call2(SYS_SERIAL_READ, (uint32_t)(uintptr_t)buf, capacity);
}

void delta_serial_write_raw(const char *s)
{
    (void)sys_call1(SYS_SERIAL_WRITE_RAW, (uint32_t)(uintptr_t)s);
}

int keyboard_poll_key(void)
{
    return sys_call1(SYS_POLL_KEY, 0);
}

int keyboard_wait_key(void)
{
    return sys_call1(SYS_WAIT_KEY, 0);
}

int delta_key_inject(int key, unsigned mods)
{
    return sys_call2(SYS_KEY_INJECT, (uint32_t)key, mods);
}

int delta_read_dir(const char *path, struct sys_dirent *entries,
                    unsigned max_entries)
{
    return sys_call3(SYS_READ_DIR, (uint32_t)(uintptr_t)path, (uint32_t)(uintptr_t)entries,
                     max_entries);
}

int delta_mouse_state(struct sys_mouse_info *out)
{
    return sys_call1(SYS_MOUSE_STATE, (uint32_t)(uintptr_t)out);
}

int delta_get_cwd(char *buffer, unsigned capacity)
{
    return sys_call2(SYS_GET_CWD, (uint32_t)(uintptr_t)buffer, capacity);
}

int delta_get_cwd_locator(char *buffer, unsigned capacity)
{
    return sys_call2(SYS_GET_CWD_LOCATOR, (uint32_t)(uintptr_t)buffer, capacity);
}

void delta_get_cursor(int *x, int *y)
{
    unsigned packed = (unsigned)sys_call1(SYS_GET_CURSOR, 0);
    if (x) *x = (int)(packed & 0xFFFFu);
    if (y) *y = (int)((packed >> 16) & 0xFFFFu);
}

int delta_shell_init(void)
{
    return sys_call1(SYS_SHELL_INIT, 0);
}

int delta_shell_cmd(const char *line)
{
    return sys_call1(SYS_SHELL_CMD, (uint32_t)(uintptr_t)line);
}

int delta_ui_poll(void)
{
    return sys_call1(SYS_UI_POLL, 0);
}

int delta_scroll(int lines)
{
    return sys_call1(SYS_SCROLL, (uint32_t)lines);
}

int delta_shell_info(const char *cmd)
{
    return sys_call1(SYS_SHELL_INFO, (uint32_t)(uintptr_t)cmd);
}

uint32_t delta_screen_snapshot(void *buf, uint32_t capacity)
{
    return (uint32_t)sys_call2(SYS_SCREEN_SNAPSHOT, (uint32_t)(uintptr_t)buf, capacity);
}

int delta_vt_create(unsigned cols, unsigned rows)
{
    return (int)sys_call2(SYS_VT_CREATE, cols, rows);
}

int delta_vt_attach(int vt_id)
{
    return (int)sys_call1(SYS_VT_ATTACH, (uint32_t)vt_id);
}

int delta_vt_resize(unsigned cols, unsigned rows)
{
    return (int)sys_call2(SYS_VT_RESIZE, cols, rows);
}

uint32_t delta_vt_snapshot(void *buf, uint32_t capacity)
{
    return (uint32_t)sys_call2(SYS_VT_SNAPSHOT, (uint32_t)(uintptr_t)buf, capacity);
}

int delta_vt_scroll(int lines)
{
    return (int)sys_call1(SYS_VT_SCROLL, (uint32_t)lines);
}

void delta_vt_destroy(int vt_id)
{
    (void)sys_call1(SYS_VT_DESTROY, (uint32_t)vt_id);
}

void delta_vga_shadow_mode(int enable)
{
    (void)sys_call1(SYS_VGA_SHADOW_MODE, (uint32_t)(enable ? 1 : 0));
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
    (void)sys_call3(SYS_BLOCK_MODEL, drive, (uint32_t)(uintptr_t)buffer, capacity);
}

int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    return sys_call3(SYS_BLOCK_READ, drive, lba, (uint32_t)(uintptr_t)buffer);
}

int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    return sys_call3(SYS_BLOCK_WRITE, drive, lba, (uint32_t)(uintptr_t)buffer);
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
    return sys_call1(SYS_BLOCK_KIND, drive);
}

void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    (void)sys_call3(SYS_BLOCK_NAME, drive, (uint32_t)(uintptr_t)buffer, capacity);
}

void block_part_name(unsigned drive, unsigned part, char *buffer,
                     unsigned capacity)
{
    (void)sys_call4(SYS_BLOCK_PART_NAME, drive, part, (uint32_t)(uintptr_t)buffer,
                    capacity);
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
    return sys_call4(SYS_FILE_READ, (uint32_t)(uintptr_t)path, (uint32_t)(uintptr_t)buffer,
                     capacity, (uint32_t)(uintptr_t)out_len);
}

int fs_file_write(const char *path, const void *buffer, unsigned length)
{
    return sys_call3(SYS_FILE_WRITE, (uint32_t)(uintptr_t)path, (uint32_t)(uintptr_t)buffer, length);
}

unsigned keyboard_mods(void)
{
    return (unsigned)sys_call1(SYS_GET_MODS, 0);
}

unsigned delta_prog_args(char *buffer, unsigned capacity)
{
    return (unsigned)sys_call2(SYS_GET_ARGS, (uint32_t)(uintptr_t)buffer, capacity);
}

static int cfg_append(char *dst, unsigned cap, unsigned *pos, const char *s)
{
    if (!dst || cap == 0 || !pos)
        return 0;
    while (s && *s) {
        if (*pos + 1u >= cap)
            return 0;
        dst[(*pos)++] = *s++;
    }
    dst[*pos] = '\0';
    return 1;
}

static int cfg_try_file(const char *path, char *buffer, unsigned capacity,
                        unsigned *out_len)
{
    unsigned size = 0, len = 0;
    int is_dir = 0;
    if (!path || !buffer || capacity == 0)
        return 0;
    if (!fs_stat(path, &size, &is_dir) || is_dir || size == 0u)
        return 0;
    if (!fs_file_read(path, buffer, capacity, &len) || len == 0u)
        return 0;
    if (capacity && len >= capacity)
        len = capacity - 1u;
    buffer[len] = '\0';
    if (out_len)
        *out_len = len;
    return 1;
}

int delta_config_read(const char *program, const char *user,
                      char *buffer, unsigned capacity, unsigned *out_len)
{
    char path[160];
    unsigned pos;
    if (!program || !program[0] || !buffer || capacity == 0u)
        return 0;
    if (user && user[0]) {
        pos = 0;
        cfg_append(path, sizeof(path), &pos, "/user/");
        cfg_append(path, sizeof(path), &pos, user);
        cfg_append(path, sizeof(path), &pos, "/config/");
        cfg_append(path, sizeof(path), &pos, program);
        cfg_append(path, sizeof(path), &pos, ".conf");
        if (cfg_try_file(path, buffer, capacity, out_len))
            return 1;
        pos = 0;
        cfg_append(path, sizeof(path), &pos, "/user/");
        cfg_append(path, sizeof(path), &pos, user);
        cfg_append(path, sizeof(path), &pos, "/config/");
        cfg_append(path, sizeof(path), &pos, program);
        if (cfg_try_file(path, buffer, capacity, out_len))
            return 1;
    }
    pos = 0;
    cfg_append(path, sizeof(path), &pos, "/etc/");
    cfg_append(path, sizeof(path), &pos, program);
    cfg_append(path, sizeof(path), &pos, ".conf");
    if (cfg_try_file(path, buffer, capacity, out_len))
        return 1;
    pos = 0;
    cfg_append(path, sizeof(path), &pos, "/etc/");
    cfg_append(path, sizeof(path), &pos, program);
    return cfg_try_file(path, buffer, capacity, out_len);
}


uint32_t delta_time(void)
{
    return (uint32_t)sys_call1(SYS_GET_TIME, 0);
}

int delta_datetime(struct sys_datetime *out)
{
    return sys_call1(SYS_GET_DATETIME, (uint32_t)(uintptr_t)out);
}

int delta_getpid(void)
{
    return sys_call1(SYS_GETPID, 0);
}

int delta_find_process(const char *name)
{
    return sys_call1(SYS_FIND_PROCESS, (uint32_t)(uintptr_t)name);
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
    return sys_call1(SYS_EXEC, (uint32_t)(uintptr_t)path);
}

int delta_wait(int pid, int *status)
{
    return sys_call2(SYS_WAIT, (uint32_t)pid, (uint32_t)(uintptr_t)status);
}

int delta_try_wait(int pid, int *status)
{
    return sys_call2(SYS_WAIT_NOHANG, (uint32_t)pid,
                     (uint32_t)(uintptr_t)status);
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
    return (void *)sys_call_ptr1(SYS_MEM_ALLOC, size);
}

void delta_free(void *ptr)
{
    (void)sys_call1(SYS_MEM_FREE, (uint32_t)(uintptr_t)ptr);
}

void *delta_realloc(void *ptr, unsigned size)
{
    return (void *)sys_call_ptr2(SYS_MEM_REALLOC,
                                 (uint32_t)(uintptr_t)ptr, size);
}

int fs_open(const char *path, int flags)
{
    return sys_call2(SYS_OPEN, (uint32_t)(uintptr_t)path, (uint32_t)flags);
}

int fs_read(int fd, void *buffer, unsigned count)
{
    return sys_call3(SYS_READ, (uint32_t)fd, (uint32_t)(uintptr_t)buffer, count);
}

int fs_write(int fd, const void *buffer, unsigned count)
{
    return sys_call3(SYS_WRITE, (uint32_t)fd, (uint32_t)(uintptr_t)buffer, count);
}

int fs_close(int fd)
{
    return sys_call1(SYS_CLOSE, (uint32_t)fd);
}

int delta_dup2(int oldfd, int newfd)
{
    return (int)sys_call2(SYS_DUP2, (uint32_t)oldfd, (uint32_t)newfd);
}

int delta_chdir(const char *path)
{
    return (int)sys_call1(SYS_CHDIR, (uint32_t)(uintptr_t)path);
}

int fs_seek(int fd, int offset, int whence)
{
    return sys_call3(SYS_LSEEK, (uint32_t)fd, (uint32_t)offset,
                     (uint32_t)whence);
}

int fs_stat(const char *path, unsigned *size, int *is_dir)
{
    return sys_call3(SYS_STAT, (uint32_t)(uintptr_t)path, (uint32_t)(uintptr_t)size,
                     (uint32_t)(uintptr_t)is_dir);
}

/* --- POSIX compatibility wrappers (TODO 1.8.1) ------------------------- */

int delta_posix_open(const char *path, int flags)
{
    int kflags = flags & 3;
    unsigned size = 0;
    int is_dir = 0;

    if ((flags & (DELTA_O_CREAT | DELTA_O_EXCL)) ==
        (DELTA_O_CREAT | DELTA_O_EXCL)) {
        if (fs_stat(path, &size, &is_dir))
            return -1;
    }
    if (flags & DELTA_O_CREAT) kflags |= SYS_O_CREAT;
    if (flags & DELTA_O_TRUNC) kflags |= SYS_O_TRUNC;
    if (flags & DELTA_O_APPEND) kflags |= SYS_O_APPEND;
    if ((flags & 3) == DELTA_O_RDONLY) kflags |= SYS_O_RDONLY;
    else if ((flags & 3) == DELTA_O_WRONLY) kflags |= SYS_O_WRONLY;
    else if ((flags & 3) == DELTA_O_RDWR) kflags |= SYS_O_RDWR;
    else return -1;
    return fs_open(path, kflags);
}

int delta_posix_read(int fd, void *buffer, unsigned count)
{
    return fs_read(fd, buffer, count);
}

int delta_posix_write(int fd, const void *buffer, unsigned count)
{
    return fs_write(fd, buffer, count);
}

int delta_posix_close(int fd)
{
    return fs_close(fd);
}

int delta_posix_lseek(int fd, int offset, int whence)
{
    return fs_seek(fd, offset, whence);
}

int delta_posix_fork(void)
{
    return delta_fork();
}

int delta_posix_exec(const char *path)
{
    return delta_exec(path);
}

int delta_posix_wait(int pid, int *status)
{
    return delta_wait(pid, status);
}

int delta_posix_waitpid(int pid, int *status, int options)
{
    (void)options;
    return delta_wait(pid < 0 ? 0 : pid, status);
}

void delta_posix_exit(int status)
{
    (void)sys_call1(SYS_EXIT, (uint32_t)status);
    for (;;) { }
}

void *delta_mmap(void *addr, unsigned length, int prot, int flags,
                 int fd, unsigned offset)
{
    struct sys_mmap_args args;
    uint32_t ret;

    args.addr = (uint32_t)(uintptr_t)addr;
    args.length = length;
    args.prot = (uint32_t)prot;
    args.flags = (uint32_t)flags;
    args.fd = (int32_t)fd;
    args.offset = offset;
    ret = (uint32_t)sys_call_ptr1(SYS_MMAP, (uint32_t)(uintptr_t)&args);
    if (ret == 0)
        return DELTA_MAP_FAILED;
    return (void *)(uintptr_t)ret;
}

int delta_munmap(void *addr, unsigned length)
{
    return sys_call2(SYS_MUNMAP, (uint32_t)(uintptr_t)addr, length);
}

int delta_ioctl(int fd, int request, void *arg)
{
    return sys_call3(SYS_IOCTL, (uint32_t)fd, (uint32_t)request,
                     (uint32_t)(uintptr_t)arg);
}


static object_info_t g_delta_stat_info;

int delta_stat_into(const char *path, object_info_t *out)
{
    if (!path || !out)
        return 0;
    return sys_call2(SYS_DELTA_STAT, (uint32_t)(uintptr_t)path,
                     (uint32_t)(uintptr_t)out) == 1 ? 1 : 0;
}

object_info_t *delta_stat(const char *path)
{
    if (!delta_stat_into(path, &g_delta_stat_info))
        return 0;
    return &g_delta_stat_info;
}

object_type_t delta_get_type(const char *path)
{
    int r = sys_call1(SYS_DELTA_GET_TYPE, (uint32_t)(uintptr_t)path);
    if (r < 0 || r > OBJ_TYPE_PIPE)
        return OBJ_TYPE_UNKNOWN;
    return (object_type_t)r;
}

int delta_is_file(const char *path)
{
    return delta_get_type(path) == OBJ_TYPE_FILE;
}

int delta_is_directory(const char *path)
{
    return delta_get_type(path) == OBJ_TYPE_DIRECTORY;
}

int delta_is_device(const char *path)
{
    return delta_get_type(path) == OBJ_TYPE_DEVICE;
}

int delta_is_blockdev(const char *path)
{
    return delta_get_type(path) == OBJ_TYPE_BLOCKDEV;
}

int fs_unlink(const char *path)
{
    return sys_call1(SYS_UNLINK, (uint32_t)(uintptr_t)path);
}

int fs_mkdir(const char *path)
{
    return sys_call1(SYS_MKDIR, (uint32_t)(uintptr_t)path);
}

int fs_rename(const char *old_path, const char *new_path)
{
    return sys_call2(SYS_RENAME, (uint32_t)(uintptr_t)old_path, (uint32_t)(uintptr_t)new_path);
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

/* --- User threads, pthreads and TLS (TODO 1.5.2) ----------------------- */

int delta_thread_create(unsigned start, unsigned arg, unsigned trampoline)
{
    return sys_call3(SYS_THREAD_CREATE, start, arg, trampoline);
}

void delta_thread_exit(int status)
{
    (void)sys_call1(SYS_THREAD_EXIT, (uint32_t)status);
    for (;;) { }
}

int delta_thread_join(int tid, int *status)
{
    return sys_call2(SYS_THREAD_JOIN, (uint32_t)tid, (uint32_t)(uintptr_t)status);
}

int delta_thread_self(void)
{
    return sys_call1(SYS_THREAD_SELF, 0);
}

int delta_tls_get(int key)
{
    return sys_call1(SYS_TLS_GET, (uint32_t)key);
}

int delta_tls_set(int key, unsigned value)
{
    return sys_call2(SYS_TLS_SET, (uint32_t)key, value);
}

#ifndef DELTAOS_USE_MUSL
int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg)
{
    int tid;
    (void)attr;
    if (!start_routine)
        return -1;
    tid = sys_call3(SYS_THREAD_CREATE,
                    (uint32_t)(uintptr_t)start_routine,
                    (uint32_t)(uintptr_t)arg,
                    (uint32_t)(uintptr_t)__delta_thread_start);
    if (tid < 0)
        return -1;
    if (thread)
        *thread = tid;
    return 0;
}

void pthread_exit(void *retval)
{
    (void)sys_call1(SYS_THREAD_EXIT, (uint32_t)(uintptr_t)retval);
    for (;;) { }
}

int pthread_join(pthread_t thread, void **retval)
{
    int status = 0;
    if (sys_call2(SYS_THREAD_JOIN, (uint32_t)thread,
                  (uint32_t)(uintptr_t)&status) != 0)
        return -1;
    if (retval)
        *retval = (void *)(uintptr_t)status;
    return 0;
}

int pthread_detach(pthread_t thread)
{
    return sys_call1(SYS_THREAD_DETACH, (uint32_t)thread) == 0 ? 0 : -1;
}

pthread_t pthread_self(void)
{
    return (pthread_t)sys_call1(SYS_THREAD_SELF, 0);
}

int pthread_equal(pthread_t t1, pthread_t t2)
{
    return t1 == t2;
}

int pthread_attr_init(pthread_attr_t *attr)
{
    if (!attr)
        return -1;
    attr->stack_size = 0;
    return 0;
}

int pthread_attr_destroy(pthread_attr_t *attr)
{
    (void)attr;
    return 0;
}

int pthread_attr_setstacksize(pthread_attr_t *attr, size_t stacksize)
{
    if (!attr || stacksize == 0)
        return -1;
    attr->stack_size = (unsigned)stacksize;
    return 0;
}

static int pthread_mutex_handle(pthread_mutex_t *mutex)
{
    int handle;
    if (!mutex)
        return -1;
    if (mutex->handle > 0)
        return mutex->handle;
    handle = sys_call1(SYS_MUTEX_CREATE, 0);
    if (handle < 0)
        return -1;
    mutex->handle = handle;
    return handle;
}

int pthread_mutex_init(pthread_mutex_t *mutex, const void *attr)
{
    int handle;
    (void)attr;
    if (!mutex)
        return -1;
    handle = sys_call1(SYS_MUTEX_CREATE, 0);
    if (handle < 0)
        return -1;
    mutex->handle = handle;
    return 0;
}

int pthread_mutex_lock(pthread_mutex_t *mutex)
{
    int handle = pthread_mutex_handle(mutex);
    if (handle < 0)
        return -1;
    return sys_call1(SYS_MUTEX_LOCK, (uint32_t)handle) == 0 ? 0 : -1;
}

int pthread_mutex_trylock(pthread_mutex_t *mutex)
{
    int handle = pthread_mutex_handle(mutex);
    if (handle < 0)
        return -1;
    return sys_call1(SYS_MUTEX_TRYLOCK, (uint32_t)handle) == 0 ? 0 : -1;
}

int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
    if (!mutex || mutex->handle <= 0)
        return -1;
    return sys_call1(SYS_MUTEX_UNLOCK,
                     (uint32_t)mutex->handle) == 0 ? 0 : -1;
}

int pthread_mutex_destroy(pthread_mutex_t *mutex)
{
    int r;
    if (!mutex || mutex->handle <= 0)
        return 0;
    r = sys_call1(SYS_MUTEX_DESTROY, (uint32_t)mutex->handle);
    mutex->handle = 0;
    return r == 0 ? 0 : -1;
}

static int g_pthread_next_key;

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    (void)destructor;
    if (!key || g_pthread_next_key >= PTHREAD_KEYS_MAX)
        return -1;
    *key = g_pthread_next_key++;
    return 0;
}

int pthread_key_delete(pthread_key_t key)
{
    return (key >= 0 && key < PTHREAD_KEYS_MAX) ? 0 : -1;
}

int pthread_setspecific(pthread_key_t key, const void *value)
{
    if (key < 0 || key >= PTHREAD_KEYS_MAX)
        return -1;
    return sys_call2(SYS_TLS_SET, (uint32_t)key,
                     (uint32_t)(uintptr_t)value) == 0 ? 0 : -1;
}

void *pthread_getspecific(pthread_key_t key)
{
    int v;
    if (key < 0 || key >= PTHREAD_KEYS_MAX)
        return 0;
    v = sys_call1(SYS_TLS_GET, (uint32_t)key);
    return (void *)(uintptr_t)(uint32_t)v;
}

int sem_init(sem_t *sem, int pshared, unsigned value)
{
    int handle;
    (void)pshared;
    if (!sem)
        return -1;
    handle = sys_call1(SYS_SEM_CREATE, value);
    if (handle < 0)
        return -1;
    sem->handle = handle;
    return 0;
}

int sem_destroy(sem_t *sem)
{
    int r;
    if (!sem || sem->handle <= 0)
        return -1;
    r = sys_call1(SYS_SEM_DESTROY, (uint32_t)sem->handle);
    sem->handle = 0;
    return r == 0 ? 0 : -1;
}

int sem_wait(sem_t *sem)
{
    if (!sem || sem->handle <= 0)
        return -1;
    return sys_call1(SYS_SEM_WAIT, (uint32_t)sem->handle) == 0 ? 0 : -1;
}

int sem_trywait(sem_t *sem)
{
    if (!sem || sem->handle <= 0)
        return -1;
    return sys_call1(SYS_SEM_TRYWAIT, (uint32_t)sem->handle) == 0 ? 0 : -1;
}

int sem_post(sem_t *sem)
{
    if (!sem || sem->handle <= 0)
        return -1;
    return sys_call1(SYS_SEM_POST, (uint32_t)sem->handle) == 0 ? 0 : -1;
}
#endif /* !DELTAOS_USE_MUSL */

/* --- IPC (TODO 1.6.1) -------------------------------------------------- */

int delta_pipe(int fds[2])
{
    if (!fds)
        return -1;
    return sys_call1(SYS_PIPE, (uint32_t)(uintptr_t)fds) == 0 ? 0 : -1;
}

int delta_signal(int sig, void (*handler)(int))
{
    return sys_call2(SYS_SIGNAL, (uint32_t)sig,
                     (uint32_t)(uintptr_t)handler) == 0 ? 0 : -1;
}

int delta_kill(int pid, int sig)
{
    return sys_call2(SYS_KILL, (uint32_t)pid, (uint32_t)sig) == 0 ? 0 : -1;
}

int delta_dmem_call(void *call)
{
    return sys_call1(SYS_DELTA_MEM, (uint32_t)(uintptr_t)call);
}

int delta_shm_create(unsigned key, unsigned size)
{
    return sys_call2(SYS_SHM_CREATE, key, size);
}

void *delta_shm_attach(int id)
{
    int r = sys_call1(SYS_SHM_ATTACH, (uint32_t)id);
    if (r < 0)
        return 0;
    return (void *)(uintptr_t)(uint32_t)r;
}

int delta_shm_detach(void *addr)
{
    return sys_call1(SYS_SHM_DETACH, (uint32_t)(uintptr_t)addr) == 0 ? 0 : -1;
}

int delta_shm_destroy(int id)
{
    return sys_call1(SYS_SHM_DESTROY, (uint32_t)id) == 0 ? 0 : -1;
}

int delta_mq_create(unsigned key)
{
    return sys_call1(SYS_MQ_CREATE, key);
}

int delta_mq_send(int id, unsigned type, const void *data, unsigned len)
{
    return sys_call4(SYS_MQ_SEND, (uint32_t)id, type,
                     (uint32_t)(uintptr_t)data, len) == 0 ? 0 : -1;
}

int delta_mq_recv(int id, unsigned type, void *data, unsigned capacity)
{
    return sys_call4(SYS_MQ_RECV, (uint32_t)id, type,
                     (uint32_t)(uintptr_t)data, capacity);
}

int delta_mq_destroy(int id)
{
    return sys_call1(SYS_MQ_DESTROY, (uint32_t)id) == 0 ? 0 : -1;
}

/* --- DeltaOS-specific calls (TODO 1.8.2) ------------------------------- */

int delta_spawn(const char *path, unsigned drive)
{
    return sys_call2(SYS_DELTA_SPAWN, (uint32_t)(uintptr_t)path, drive);
}

int delta_ipc_send(int pid, unsigned type, const void *data, unsigned len)
{
    return sys_call4(SYS_DELTA_IPC_SEND, (uint32_t)pid, type,
                     (uint32_t)(uintptr_t)data, len) == 0 ? 0 : -1;
}

int delta_log_send(const char *component, const char *msg)
{
    char buf[IPC_MSG_MAX];
    unsigned n = 0, i;
    int pid;

    if (!component)
        component = "?";
    if (!msg)
        msg = "";
    while (component[n] && n + 2u < sizeof(buf)) {
        buf[n] = component[n];
        n++;
    }
    if (n + 1u < sizeof(buf))
        buf[n++] = ':';
    if (n + 1u < sizeof(buf))
        buf[n++] = ' ';
    for (i = 0; msg[i] && n + 1u < sizeof(buf); i++)
        buf[n++] = msg[i];
    buf[n] = '\0';
    pid = delta_find_process("log_system.elf");
    if (pid <= 0)
        return -1;
    return delta_ipc_send(pid, DELTA_LOG_IPC_TYPE, buf, n) == 0 ? 0 : -1;
}

int delta_ipc_recv(unsigned type, void *data, unsigned capacity)
{
    return sys_call3(SYS_DELTA_IPC_RECV, type, (uint32_t)(uintptr_t)data,
                     capacity);
}

int delta_ipc_recv_from(unsigned type, void *data, unsigned capacity,
                        int *sender_pid_out)
{
    return sys_call4(SYS_DELTA_IPC_RECV_FROM, type,
                     (uint32_t)(uintptr_t)data, capacity,
                     (uint32_t)(uintptr_t)sender_pid_out);
}

int delta_ipc_wait(unsigned type, unsigned timeout_ms)
{
    return (int)sys_call2(SYS_DELTA_IPC_WAIT, type, timeout_ms);
}

int delta_ipc_watch_exit(int enable)
{
    return sys_call1(SYS_DELTA_IPC_WATCH_EXIT, enable ? 1u : 0u) == 0 ? 0 : -1;
}

int delta_ipc_send_zc(int dst_pid, unsigned type, int shm_id,
                      unsigned offset, unsigned len)
{
    struct sys_ipc_zc_msg z;
    unsigned i;

    for (i = 0u; i < (unsigned)sizeof(z); i++)
        ((uint8_t *)&z)[i] = 0;
    z.size = (uint32_t)sizeof(z);
    z.flags = 0u;
    z.dst_pid = dst_pid;
    z.type = type;
    z.shm_id = (uint32_t)shm_id;
    z.offset = offset;
    z.length = len;
    return sys_call1(SYS_IPC_SEND_ZC, (uint32_t)(uintptr_t)&z) == 0 ? 0 : -1;
}

int delta_ipc_recv_zc(unsigned type, struct sys_ipc_zc_msg *out)
{
    if (!out)
        return -1;
    return sys_call2(SYS_IPC_RECV_ZC, type, (uint32_t)(uintptr_t)out);
}

static void delta_sqe_zero(ipc_ring_sqe_t *s)
{
    uint8_t *p = (uint8_t *)s;
    unsigned i;

    for (i = 0u; i < (unsigned)sizeof(*s); i++)
        p[i] = 0u;
}

static int delta_ring_submit(delta_ipc_ring_t *ring,
                             const ipc_ring_sqe_t *sqe)
{
    uint32_t head, tail, idx;

    if (!ring || !ring->hdr || !ring->sq || !sqe)
        return -1;
    head = ipc_ring_load32(&ring->hdr->sq_head);
    tail = ipc_ring_load32(&ring->hdr->sq_tail);
    if (tail - head >= ring->entries)
        return -1;
    idx = tail & ring->mask;
    ring->sq[idx] = *sqe;
    ipc_ring_barrier();
    ipc_ring_store32(&ring->hdr->sq_tail, tail + 1u);
    return 0;
}

int delta_ipc_ring_setup(delta_ipc_ring_t *ring, unsigned entries)
{
    uint32_t virt = 0u;
    int rid;
    unsigned i;

    if (!ring || entries == 0u)
        return -1;
    for (i = 0u; i < (unsigned)sizeof(*ring); i++)
        ((uint8_t *)ring)[i] = 0;
    rid = sys_call3(SYS_IPC_RING_SETUP, entries, 0u,
                    (uint32_t)(uintptr_t)&virt);
    if (rid <= 0 || virt == 0u)
        return -1;
    ring->id = rid;
    ring->hdr = (ipc_ring_hdr_t *)(uintptr_t)virt;
    if (ring->hdr->magic != IPC_RING_MAGIC ||
        ring->hdr->version != IPC_RING_VERSION ||
        ring->hdr->entries == 0u || ring->hdr->cq_entries == 0u) {
        (void)sys_call1(SYS_IPC_RING_DESTROY, (uint32_t)rid);
        for (i = 0u; i < (unsigned)sizeof(*ring); i++)
            ((uint8_t *)ring)[i] = 0;
        return -1;
    }
    ring->entries = ring->hdr->entries;
    ring->cq_entries = ring->hdr->cq_entries;
    ring->mask = ring->entries - 1u;
    ring->cq_mask = ring->cq_entries - 1u;
    ring->sq = ipc_ring_sq(ring->hdr);
    ring->cq = ipc_ring_cq(ring->hdr);
    return 0;
}

int delta_ipc_ring_destroy(delta_ipc_ring_t *ring)
{
    int rc;
    unsigned i;

    if (!ring || ring->id <= 0)
        return -1;
    rc = sys_call1(SYS_IPC_RING_DESTROY, (uint32_t)ring->id) == 0 ? 0 : -1;
    for (i = 0u; i < (unsigned)sizeof(*ring); i++)
        ((uint8_t *)ring)[i] = 0;
    return rc;
}

int delta_ipc_ring_send_zc(delta_ipc_ring_t *ring, int dst_pid,
                           unsigned type, int shm_id, unsigned offset,
                           unsigned len, uint64_t user_data)
{
    ipc_ring_sqe_t sqe;

    delta_sqe_zero(&sqe);
    sqe.op = IPC_RING_OP_SEND_ZC;
    sqe.dst_pid = dst_pid;
    sqe.type = type;
    sqe.shm_id = (uint32_t)shm_id;
    sqe.offset = offset;
    sqe.length = len;
    sqe.user_data = user_data;
    return delta_ring_submit(ring, &sqe);
}

int delta_ipc_ring_recv_zc(delta_ipc_ring_t *ring, unsigned type,
                           uint64_t user_data)
{
    ipc_ring_sqe_t sqe;

    delta_sqe_zero(&sqe);
    sqe.op = IPC_RING_OP_RECV_ZC;
    sqe.type = type;
    sqe.user_data = user_data;
    return delta_ring_submit(ring, &sqe);
}

int delta_ipc_ring_enter(delta_ipc_ring_t *ring, unsigned to_submit,
                         unsigned min_complete, unsigned timeout_ms)
{
    if (!ring || ring->id <= 0)
        return -1;
    return sys_call4(SYS_IPC_RING_ENTER, (uint32_t)ring->id, to_submit,
                     min_complete, timeout_ms);
}

const ipc_ring_cqe_t *delta_ipc_ring_cqe(delta_ipc_ring_t *ring)
{
    uint32_t head, tail;

    if (!ring || !ring->hdr || !ring->cq)
        return 0;
    head = ipc_ring_load32(&ring->hdr->cq_head);
    tail = ipc_ring_load32(&ring->hdr->cq_tail);
    if (head == tail)
        return 0;
    return &ring->cq[head & ring->cq_mask];
}

void delta_ipc_ring_advance(delta_ipc_ring_t *ring, unsigned count)
{
    uint32_t head, tail;

    if (!ring || !ring->hdr || count == 0u)
        return;
    head = ipc_ring_load32(&ring->hdr->cq_head);
    tail = ipc_ring_load32(&ring->hdr->cq_tail);
    if ((uint32_t)count > tail - head)
        count = tail - head;
    ipc_ring_barrier();
    ipc_ring_store32(&ring->hdr->cq_head, head + (uint32_t)count);
    ipc_ring_barrier();
}

int delta_create_file(const char *path, unsigned mode)
{
    return sys_call2(SYS_DELTA_CREATE_FILE, (uint32_t)(uintptr_t)path,
                     mode) == 0 ? 0 : -1;
}

int delta_create_directory(const char *path, unsigned mode)
{
    return sys_call2(SYS_DELTA_CREATE_DIRECTORY, (uint32_t)(uintptr_t)path,
                     mode) == 0 ? 0 : -1;
}

int delta_create_device(const char *path, unsigned dev, unsigned mode)
{
    return sys_call3(SYS_DELTA_CREATE_DEVICE, (uint32_t)(uintptr_t)path,
                     dev, mode) == 0 ? 0 : -1;
}

int delta_create_blockdev(const char *path, unsigned dev, unsigned mode)
{
    return sys_call3(SYS_DELTA_CREATE_BLOCKDEV, (uint32_t)(uintptr_t)path,
                     dev, mode) == 0 ? 0 : -1;
}

int delta_driver_load(const char *path_or_name)
{
    return sys_call1(SYS_DELTA_DRIVER_LOAD,
                     (uint32_t)(uintptr_t)path_or_name);
}

int delta_driver_unload(int id)
{
    return sys_call1(SYS_DELTA_DRIVER_UNLOAD, (uint32_t)id) == 0 ? 0 : -1;
}

void delta_bsod(uint32_t code)
{
    (void)sys_call1(SYS_BSOD, code);
    for (;;) { }
}

int delta_selftest(unsigned int id)
{
    return sys_call1(SYS_SELFTEST, (uint32_t)id);
}

int delta_set_prog_args(const char *args)
{
    return sys_call1(SYS_SET_PROG_ARGS, (uint32_t)(uintptr_t)args) == 0 ? 0 : -1;
}

int delta_userdrv_register(const char *name, const char *version,
                           const char *path, unsigned api_version,
                           unsigned max_restarts)
{
    return sys_call5(SYS_USERDRV_REGISTER, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)version, (uint32_t)(uintptr_t)path,
                     api_version, max_restarts);
}

int delta_userdrv_load(const char *name, unsigned arg)
{
    return sys_call2(SYS_USERDRV_LOAD, (uint32_t)(uintptr_t)name, arg);
}

int delta_userdrv_unload(const char *name)
{
    return sys_call1(SYS_USERDRV_UNLOAD, (uint32_t)(uintptr_t)name) == 0
               ? 0 : -1;
}

int delta_userdrv_info(const char *name, struct sys_userdrv_info *out)
{
    return sys_call2(SYS_USERDRV_INFO, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)out);
}

int delta_lxmod_register(const struct sys_lxmod_desc *desc)
{
    return sys_call1(SYS_LXMOD_REGISTER, (uint32_t)(uintptr_t)desc);
}

int delta_lxmod_load(const char *name)
{
    return sys_call1(SYS_LXMOD_LOAD, (uint32_t)(uintptr_t)name) == 0
               ? 0 : -1;
}

int delta_lxmod_unload(const char *name)
{
    return sys_call1(SYS_LXMOD_UNLOAD, (uint32_t)(uintptr_t)name) == 0
               ? 0 : -1;
}

int delta_lxmod_info(const char *name, struct sys_lxmod_info *out)
{
    return sys_call2(SYS_LXMOD_INFO, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)out);
}

int delta_drv_pci_find(unsigned vendor, unsigned device)
{
    return sys_call2(SYS_DRV_PCI_FIND, vendor, device);
}

int delta_drv_pci_find_class(unsigned class_code, unsigned index)
{
    return sys_call2(SYS_DRV_PCI_FIND_CLASS, class_code, index);
}

int delta_drv_pkg_count(void)
{
    return sys_call1(SYS_DRV_PKG_COUNT, 0);
}

int delta_drv_pkg_info(unsigned index, struct sys_drv_pkg_info *out)
{
    return sys_call2(SYS_DRV_PKG_INFO, index, (uint32_t)(uintptr_t)out);
}

int delta_drv_pkg_load(const char *name, unsigned fatal)
{
    return sys_call2(SYS_DRV_PKG_LOAD, (uint32_t)(uintptr_t)name,
                     fatal ? 1u : 0u) == 0 ? 0 : -1;
}

int delta_drv_pkg_unload(const char *name)
{
    return sys_call1(SYS_DRV_PKG_UNLOAD, (uint32_t)(uintptr_t)name) == 0
               ? 0 : -1;
}

int delta_drv_pkg_restart(const char *name)
{
    return sys_call1(SYS_DRV_PKG_RESTART, (uint32_t)(uintptr_t)name) == 0
               ? 0 : -1;
}

int delta_hw_match(const char *spec)
{
    return sys_call1(SYS_HW_MATCH, (uint32_t)(uintptr_t)spec);
}

uint32_t delta_drv_pci_read(unsigned packed, unsigned offset)
{
    return (uint32_t)sys_call2(SYS_DRV_PCI_READ, packed, offset);
}

int delta_drv_pci_write(unsigned packed, unsigned offset, uint32_t value)
{
    return sys_call3(SYS_DRV_PCI_WRITE, packed, offset, value) == 0 ? 0 : -1;
}

int delta_drv_io_read(unsigned port, unsigned width)
{
    return sys_call2(SYS_DRV_IO_READ, port, width);
}

int delta_drv_io_write(unsigned port, unsigned width, uint32_t value)
{
    return sys_call3(SYS_DRV_IO_WRITE, port, width, value) == 0 ? 0 : -1;
}

void *delta_drv_mmio_map(uint64_t phys, unsigned length)
{
    uint32_t addr = (uint32_t)sys_call3(SYS_DRV_MMIO_MAP,
                                        (uint32_t)(phys & 0xFFFFFFFFu),
                                        (uint32_t)(phys >> 32), length);
    return (void *)(uintptr_t)addr;
}

void *delta_drv_vram_map(uint64_t phys, unsigned length)
{
    uint32_t addr = (uint32_t)sys_call3(SYS_DRV_MAP_WB,
                                        (uint32_t)(phys & 0xFFFFFFFFu),
                                        (uint32_t)(phys >> 32), length);
    return (void *)(uintptr_t)addr;
}

void *delta_drv_dma_alloc(unsigned length, uint32_t *phys_out)
{
    uint32_t addr = (uint32_t)sys_call2(SYS_DRV_DMA_ALLOC, length,
                                        (uint32_t)(uintptr_t)phys_out);
    return (void *)(uintptr_t)addr;
}

int delta_drv_shm_phys(int shm_id, uint32_t *size_out, uint32_t *pages_out,
                       uint32_t *phys_out, uint32_t max_pages)
{
    return (int)sys_call5(SYS_DRV_SHM_PHYS, (uint32_t)shm_id,
                          (uint32_t)(uintptr_t)size_out,
                          (uint32_t)(uintptr_t)pages_out,
                          (uint32_t)(uintptr_t)phys_out, max_pages);
}

int delta_sysinfo(struct sys_system_info *out)
{
    return sys_call1(SYS_SYSINFO, (uint32_t)(uintptr_t)out);
}

int delta_gpu_stats(struct sys_gpu_stats *out)
{
    if (!out)
        return 0;
    return sys_call1(SYS_GPU_STATS, (uint32_t)(uintptr_t)out) == 1;
}

int delta_power(int action)
{
    return sys_call1(SYS_POWER, (uint32_t)action) == 0;
}

int delta_cpu_stats(unsigned index, struct sys_cpu_stat *out)
{
    return sys_call2(SYS_CPU_STATS, index, (uint32_t)(uintptr_t)out);
}

int delta_loadavg(struct sys_load_avg *out)
{
    return sys_call1(SYS_LOADAVG, (uint32_t)(uintptr_t)out);
}

int delta_proc_info(unsigned slot, struct sys_proc_info *out)
{
    return sys_call2(SYS_PROC_INFO, slot, (uint32_t)(uintptr_t)out);
}

int delta_mem_stats(struct sys_mem_stats *out)
{
    return sys_call1(SYS_MEM_STATS, (uint32_t)(uintptr_t)out);
}

int delta_disk_stats(unsigned index, struct sys_disk_info *out)
{
    return sys_call2(SYS_DISK_STATS, index, (uint32_t)(uintptr_t)out);
}

int delta_block_rescan(void)
{
    return sys_call1(SYS_BLOCK_RESCAN, 0);
}

int delta_block_eject(unsigned drive)
{
    return sys_call1(SYS_BLOCK_EJECT, drive) == 0 ? 0 : -1;
}

int delta_net_stats(unsigned index, struct sys_net_info *out)
{
    return sys_call2(SYS_NET_STATS, index, (uint32_t)(uintptr_t)out);
}

void delta_sleep_idle(unsigned milliseconds)
{
    (void)sys_call1(SYS_SLEEP_IDLE, milliseconds);
}

int delta_drv_fb_get(struct sys_drv_fb_info *out)
{
    return sys_call1(SYS_DRV_FB_GET, (uint32_t)(uintptr_t)out);
}

int delta_drv_fb_set(const struct sys_drv_fb_info *info)
{
    return sys_call1(SYS_DRV_FB_SET, (uint32_t)(uintptr_t)info) == 0 ? 0 : -1;
}

int delta_drv_usb_claim_kind(unsigned kind)
{
    return sys_call1(SYS_DRV_USB_CLAIM, kind);
}

int delta_drv_usb_claim(void)
{
    return delta_drv_usb_claim_kind(1u);
}

int delta_drv_usb_add_device(unsigned addr, unsigned vendor, unsigned product,
                             unsigned interface_class, unsigned kind,
                             unsigned low_speed)
{
    uint32_t a2 = (vendor << 16) | (product & 0xFFFFu);
    uint32_t a3 = ((interface_class & 0xFFu) << 16) |
                  ((kind & 0xFFu) << 8) | (low_speed & 0xFFu);
    return sys_call3(SYS_DRV_USB_DEVICE_ADD, addr, a2, a3);
}

int delta_drv_usb_key_event(int key, unsigned mods)
{
    return sys_call2(SYS_DRV_USB_KEY_EVENT, (uint32_t)key, mods);
}

int delta_drv_usb_report(void)
{
    return sys_call1(SYS_DRV_USB_REPORT, 0);
}

int delta_drv_block_register(int kind, uint32_t sectors, const char *model,
                             int writable)
{
    return sys_call4(SYS_DRV_BLOCK_REGISTER, (uint32_t)kind, sectors,
                     (uint32_t)(uintptr_t)model, (uint32_t)writable);
}

int delta_drv_block_unregister(int slot)
{
    return sys_call1(SYS_DRV_BLOCK_UNREGISTER, (uint32_t)slot) == 0 ? 0 : -1;
}

int delta_drv_block_media(int slot, uint32_t sectors)
{
    return sys_call2(SYS_DRV_BLOCK_MEDIA, (uint32_t)slot, sectors) == 0
               ? 0 : -1;
}

int delta_drv_usb_dev_count(void)
{
    return sys_call1(SYS_DRV_USB_DEV_COUNT, 0);
}

int delta_drv_usb_dev_info(unsigned index, struct sys_usb_dev_info *out)
{
    return sys_call2(SYS_DRV_USB_DEV_INFO, index,
                     (uint32_t)(uintptr_t)out);
}

int delta_drv_usb_add_device2(const struct sys_usb_dev_info *info)
{
    return sys_call1(SYS_DRV_USB_DEVICE_ADD2, (uint32_t)(uintptr_t)info);
}

int delta_drv_usb_xfer(const struct sys_usb_xfer *req)
{
    return sys_call1(SYS_DRV_USB_XFER, (uint32_t)(uintptr_t)req);
}

int delta_drv_usb_mouse_event(int dx, int dy, unsigned buttons, int wheel)
{
    return sys_call4(SYS_DRV_USB_MOUSE_EVENT, (uint32_t)(int32_t)dx,
                     (uint32_t)(int32_t)dy, buttons, (uint32_t)(int32_t)wheel);
}

int delta_drv_usb_mouse_abs_event(int x, int y, unsigned buttons, int wheel)
{
    return sys_call4(SYS_DRV_USB_MOUSE_ABS_EVENT, (uint32_t)(int32_t)x,
                     (uint32_t)(int32_t)y, buttons, (uint32_t)(int32_t)wheel);
}

int delta_drv_block_read(unsigned drive, uint32_t lba, void *buffer)
{
    return sys_call3(SYS_DRV_BLOCK_READ, drive, lba,
                     (uint32_t)(uintptr_t)buffer) == 1 ? 1 : 0;
}

int delta_drv_block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    return sys_call3(SYS_DRV_BLOCK_WRITE, drive, lba,
                     (uint32_t)(uintptr_t)buffer) == 1 ? 1 : 0;
}

int delta_drv_acpi_claim(const struct sys_acpi_state *state)
{
    return sys_call1(SYS_DRV_ACPI_CLAIM, (uint32_t)(uintptr_t)state) == 0
               ? 0 : -1;
}

int delta_drv_acpi_notify(unsigned event, uint32_t value0, uint32_t value1)
{
    return sys_call3(SYS_DRV_ACPI_NOTIFY, event, value0, value1) == 0
               ? 0 : -1;
}

int delta_drv_net_register(const char *name, const uint8_t *mac,
                           unsigned mtu)
{
    return sys_call3(SYS_DRV_NET_REGISTER, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)mac, mtu);
}

int delta_drv_net_unregister(int slot)
{
    return sys_call1(SYS_DRV_NET_UNREGISTER, (uint32_t)slot) == 0 ? 0 : -1;
}

int delta_drv_net_tx_pop(int slot, void *buf, unsigned capacity)
{
    return sys_call3(SYS_DRV_NET_TX_POP, (uint32_t)slot,
                     (uint32_t)(uintptr_t)buf, capacity);
}

int delta_drv_net_rx_push(int slot, const void *data, unsigned len)
{
    return sys_call3(SYS_DRV_NET_RX_PUSH, (uint32_t)slot,
                     (uint32_t)(uintptr_t)data, len) == 0 ? 0 : -1;
}

int delta_drv_display_event(unsigned width, unsigned height, unsigned bpp)
{
    return sys_call3(SYS_DRV_DISPLAY_EVENT, width, height, bpp) == 0
               ? 0 : -1;
}

int delta_drv_drm_flip_done(unsigned fence_id, unsigned generation)
{
    return sys_call2(SYS_DRV_DRM_FLIP_DONE, fence_id, generation) == 0
               ? 0 : -1;
}

int delta_net_open(const char *name)
{
    return sys_call1(SYS_NET_OPEN, (uint32_t)(uintptr_t)name) == 0 ? 0 : -1;
}

int delta_net_stop(const char *name)
{
    return sys_call1(SYS_NET_STOP, (uint32_t)(uintptr_t)name) == 0 ? 0 : -1;
}

int delta_net_send(const char *name, const void *data, unsigned len)
{
    return sys_call3(SYS_NET_SEND, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)data, len) == 0 ? 0 : -1;
}

int delta_net_recv(const char *name, void *buf, unsigned capacity)
{
    return sys_call3(SYS_NET_RECV, (uint32_t)(uintptr_t)name,
                     (uint32_t)(uintptr_t)buf, capacity);
}


uint32_t delta_perf_now_us(void)
{
    return (uint32_t)sys_call1(SYS_METEORIT_PERF_NOW, 0);
}

void delta_perf_record(unsigned stage, uint32_t duration_us, uint32_t bytes)
{
    (void)sys_call3(SYS_METEORIT_PERF_RECORD, stage, duration_us, bytes);
}

void delta_perf_frame(uint32_t start_us)
{
    (void)sys_call1(SYS_METEORIT_PERF_FRAME, start_us);
}

uint32_t delta_uptime_ms(void)
{
    return (uint32_t)sys_call1(SYS_GET_UPTIME_MS, 0);
}

int delta_input_dev_count(void)
{
    return sys_call1(SYS_INPUT_DEV_COUNT, 0);
}

int delta_input_dev_info(unsigned index, struct sys_input_dev_info *out)
{
    return sys_call2(SYS_INPUT_DEV_INFO, index, (uint32_t)(uintptr_t)out);
}

int delta_input_read(unsigned index, struct sys_input_event *buf,
                     unsigned max_events)
{
    return sys_call3(SYS_INPUT_READ, index, (uint32_t)(uintptr_t)buf,
                     max_events);
}

int delta_input_inject(unsigned index, unsigned type, unsigned code,
                       int value)
{
    return sys_call4(SYS_INPUT_INJECT, index, type, code,
                     (uint32_t)value) == 0 ? 0 : -1;
}

int delta_input_dev_create(const char *name, unsigned type, unsigned seat)
{
    return sys_call3(SYS_INPUT_DEV_CREATE, (uint32_t)(uintptr_t)name,
                     type, seat);
}

int delta_input_dev_destroy(unsigned index)
{
    return sys_call1(SYS_INPUT_DEV_DESTROY, index) == 0 ? 0 : -1;
}

int delta_input_watch(int enable)
{
    return sys_call1(SYS_INPUT_WATCH, enable ? 1u : 0u) == 0 ? 0 : -1;
}

int delta_set_process_name(const char *name)
{
    if (!name || !name[0])
        return -1;
    return sys_call1(SYS_SET_PROC_NAME, (uint32_t)(uintptr_t)name) == 0 ? 0 : -1;
}

int delta_interrupt_process(int pid, int children)
{
    return (int)sys_call2(SYS_SHELL_INTERRUPT, (uint32_t)pid,
                          children ? 1u : 0u);
}

int delta_drm_info(unsigned card, struct sys_drm_info *out)
{
    return sys_call2(SYS_DRM_INFO, card, (uint32_t)(uintptr_t)out);
}

int delta_drm_mode_get(unsigned card, unsigned index,
                       struct sys_drm_mode *out)
{
    return sys_call3(SYS_DRM_MODE_GET, card, index,
                     (uint32_t)(uintptr_t)out);
}

int delta_drm_set_mode(unsigned card, unsigned width, unsigned height,
                       unsigned bpp)
{
    struct sys_drm_mode_req req;

    req.width = width;
    req.height = height;
    req.bpp = bpp;
    return sys_call2(SYS_DRM_SET_MODE, card,
                     (uint32_t)(uintptr_t)&req) == 0 ? 0 : -1;
}

int delta_drm_set_mode_auto(unsigned card, unsigned width, unsigned height,
                            unsigned bpp)
{
    return sys_call4(SYS_DRM_SET_MODE_AUTO, card, width, height, bpp) == 0
               ? 0 : -1;
}

int delta_drm_fb_create_flags(unsigned card, unsigned width, unsigned height,
                              unsigned bpp, unsigned format, unsigned flags,
                              unsigned *id_out)
{
    struct sys_drm_fb_req req;
    uint32_t id;

    req.width = width;
    req.height = height;
    req.bpp = bpp;
    req.format = format;
    req.flags = flags;
    id = (uint32_t)sys_call2(SYS_DRM_FB_CREATE, card,
                             (uint32_t)(uintptr_t)&req);
    if (id == (uint32_t)-1)
        return -1;
    if (id_out)
        *id_out = id;
    return 0;
}

int delta_drm_fb_create(unsigned card, unsigned width, unsigned height,
                        unsigned bpp, unsigned format, unsigned *id_out)
{
    return delta_drm_fb_create_flags(card, width, height, bpp, format, 0u,
                                     id_out);
}

int delta_drm_fb_destroy(unsigned card, unsigned id)
{
    return sys_call2(SYS_DRM_FB_DESTROY, card, id) == 0 ? 0 : -1;
}

int delta_drm_fb_info(unsigned card, unsigned id,
                      struct sys_drm_fb_info *out)
{
    return sys_call3(SYS_DRM_FB_INFO, card, id,
                     (uint32_t)(uintptr_t)out);
}

void *delta_drm_fb_map(unsigned card, unsigned id)
{
    uint32_t addr = (uint32_t)sys_call2(SYS_DRM_FB_MAP, card, id);
    return (void *)(uintptr_t)addr;
}

int delta_drm_fb_unmap(unsigned card, unsigned id, void *addr)
{
    return sys_call3(SYS_DRM_FB_UNMAP, card, id,
                     (uint32_t)(uintptr_t)addr) == 0 ? 0 : -1;
}

int delta_drm_flip(unsigned card, unsigned id, unsigned flags)
{
    return sys_call3(SYS_DRM_FLIP, card, id, flags) == 0 ? 0 : -1;
}

int delta_drm_flip_fence(struct sys_drm_flip_req *req)
{
    return sys_call1(SYS_DRM_FLIP_FENCE, (uint32_t)(uintptr_t)req) == 0
               ? 0 : -1;
}

int delta_drm_fence_wait(unsigned id, unsigned timeout_ms)
{
    return sys_call2(SYS_DRM_FENCE_WAIT, id, timeout_ms) == 0 ? 0 : -1;
}

int delta_drm_plane_set(const struct sys_drm_plane_req *req)
{
    if (!req)
        return -1;
    return sys_call2(SYS_DRM_PLANE_SET, req->card,
                     (uint32_t)(uintptr_t)req) == 0 ? 0 : -1;
}

int delta_drm_plane_get(unsigned card, unsigned plane,
                        struct sys_drm_plane_info *out)
{
    if (!out)
        return -1;
    return sys_call3(SYS_DRM_PLANE_GET, card, plane,
                     (uint32_t)(uintptr_t)out) == 1 ? 0 : -1;
}

int delta_drm_vblank_wait(unsigned card, unsigned timeout_ms)
{
    return sys_call2(SYS_DRM_VBLANK_WAIT, card, timeout_ms) == 0 ? 0 : -1;
}

int delta_drm_lease_acquire(const char *owner, unsigned flags)
{
    return (int)sys_call2(SYS_DRM_LEASE_ACQUIRE,
                          (uint32_t)(uintptr_t)owner, flags);
}

int delta_drm_lease_release(void)
{
    return sys_call1(SYS_DRM_LEASE_RELEASE, 0) == 0 ? 0 : -1;
}

int delta_drm_lease_info(struct sys_drm_lease_info *out)
{
    return sys_call1(SYS_DRM_LEASE_INFO, (uint32_t)(uintptr_t)out);
}

int delta_drm_fence_info(unsigned id, struct sys_drm_fence_info *out)
{
    return sys_call2(SYS_DRM_FENCE_INFO, id, (uint32_t)(uintptr_t)out);
}

int delta_drm_render_open(void)
{
    return sys_call1(SYS_DRM_RENDER_OPEN, 0u) == 0 ? 0 : -1;
}

int delta_drm_render_close(void)
{
    (void)sys_call1(SYS_DRM_RENDER_CLOSE, 0u);
    return 0;
}

int delta_drm_render_info(struct sys_drm_render_info *out)
{
    if (!out)
        return 0;
    return (int)sys_call1(SYS_DRM_RENDER_INFO, (uint32_t)(uintptr_t)out);
}

int delta_drm_render_fb_create(unsigned width, unsigned height, unsigned bpp,
                               unsigned format, unsigned *id_out)
{
    struct sys_drm_fb_req req;
    uint32_t id;

    req.width = width;
    req.height = height;
    req.bpp = bpp;
    req.format = format;
    req.flags = DRM_FB_OFFSCREEN | DRM_FB_RENDER;
    id = (uint32_t)sys_call1(SYS_DRM_RENDER_FB_CREATE,
                             (uint32_t)(uintptr_t)&req);
    if (id == (uint32_t)-1)
        return -1;
    if (id_out)
        *id_out = id;
    return 0;
}

int delta_drm_render_fb_destroy(unsigned id)
{
    return sys_call1(SYS_DRM_RENDER_FB_DESTROY, id) == 0 ? 0 : -1;
}

int delta_drm_render_fb_info(unsigned id, struct sys_drm_fb_info *out)
{
    if (!out)
        return 0;
    return (int)sys_call2(SYS_DRM_RENDER_FB_INFO, id,
                          (uint32_t)(uintptr_t)out);
}

void *delta_drm_render_fb_map(unsigned id)
{
    uint32_t addr = (uint32_t)sys_call1(SYS_DRM_RENDER_FB_MAP, id);
    return (void *)(uintptr_t)addr;
}

int delta_drm_render_fb_unmap(unsigned id, void *addr)
{
    return sys_call2(SYS_DRM_RENDER_FB_UNMAP, id,
                     (uint32_t)(uintptr_t)addr) == 0 ? 0 : -1;
}

int delta_drv_event_poll(struct sys_driver_event *out)
{
    return sys_call1(SYS_DRV_EVENT_POLL, (uint32_t)(uintptr_t)out);
}

void delta_drm_win_req_default(struct sys_drm_win_req *req, unsigned fb_id)
{
    unsigned char *p = (unsigned char *)req;

    if (!req)
        return;
    for (unsigned i = 0; i < sizeof(*req); i++)
        p[i] = 0;
    req->fb_id = fb_id;
    req->alpha = 255u;
    req->blend = DRM_WIN_BLEND_NONE;
    req->scale_mode = DRM_WIN_SCALE_STRETCH;
    req->shader = DRM_WIN_SHADER_NONE;
    req->shader_frames = 1u;
    req->decor_color = 0x00FFFFFFu;
}

int delta_drm_win_create(const struct sys_drm_win_req *req)
{
    return sys_call2(SYS_DRM_WIN_CREATE, 0u, (uint32_t)(uintptr_t)req);
}

int delta_drm_win_destroy(unsigned win_id)
{
    return sys_call1(SYS_DRM_WIN_DESTROY, win_id) == 0 ? 0 : -1;
}

int delta_drm_win_set_attr(unsigned win_id,
                           const struct sys_drm_win_req *req)
{
    return sys_call2(SYS_DRM_WIN_SET_ATTR, win_id,
                     (uint32_t)(uintptr_t)req) == 0 ? 0 : -1;
}

int delta_drm_win_zorder(unsigned win_id, unsigned op, unsigned ref_win_id)
{
    return sys_call3(SYS_DRM_WIN_ZORDER, win_id, op, ref_win_id) == 0
               ? 0 : -1;
}

int delta_drm_win_compose(unsigned frame)
{
    return sys_call3(SYS_DRM_WIN_COMPOSE, 0u, frame, 0u) == 0 ? 0 : -1;
}

int delta_drm_win_compose_rect(unsigned frame, int x, int y,
                               unsigned w, unsigned h)
{
    struct sys_drm_rect rect;

    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;
    return sys_call3(SYS_DRM_WIN_COMPOSE_RECT, 0u, frame,
                     (uint32_t)(uintptr_t)&rect) == 0 ? 0 : -1;
}

int delta_drm_win_list(struct sys_drm_win_info *out, unsigned max)
{
    int n = sys_call3(SYS_DRM_WIN_LIST, 0u, (uint32_t)(uintptr_t)out, max);
    return n < 0 ? -1 : n;
}

unsigned delta_get_refresh_hz(void)
{
    return (unsigned)sys_call1(SYS_GET_REFRESH_HZ, 0);
}

/* Devices and block devices (TODO 1.7.5). */
static blockdev_info_t g_blockdev_info;

int delta_device_open(const char *path, int flags)
{
    return sys_call2(SYS_DELTA_DEVICE_OPEN, (uint32_t)(uintptr_t)path,
                     (uint32_t)flags);
}

int delta_device_read(int fd, void *buf, unsigned count)
{
    return sys_call3(SYS_DELTA_DEVICE_READ, (uint32_t)fd,
                     (uint32_t)(uintptr_t)buf, count);
}

int delta_device_write(int fd, const void *buf, unsigned count)
{
    return sys_call3(SYS_DELTA_DEVICE_WRITE, (uint32_t)fd,
                     (uint32_t)(uintptr_t)buf, count);
}

int delta_device_ioctl(int fd, int request, void *arg)
{
    return sys_call3(SYS_DELTA_DEVICE_IOCTL, (uint32_t)fd, (uint32_t)request,
                     (uint32_t)(uintptr_t)arg);
}

int delta_device_close(int fd)
{
    return sys_call1(SYS_DELTA_DEVICE_CLOSE, (uint32_t)fd);
}

int delta_blockdev_open(const char *path)
{
    return sys_call1(SYS_DELTA_BLOCKDEV_OPEN, (uint32_t)(uintptr_t)path);
}

int delta_blockdev_read(int fd, void *buf, uint64_t blocks, uint64_t offset)
{
    if (blocks > 0xFFFFFFFFu)
        return -1;
    return sys_call5(SYS_DELTA_BLOCKDEV_READ, (uint32_t)fd,
                     (uint32_t)(uintptr_t)buf, (uint32_t)blocks,
                     (uint32_t)(offset & 0xFFFFFFFFu),
                     (uint32_t)(offset >> 32));
}

int delta_blockdev_write(int fd, const void *buf, uint64_t blocks,
                         uint64_t offset)
{
    if (blocks > 0xFFFFFFFFu)
        return -1;
    return sys_call5(SYS_DELTA_BLOCKDEV_WRITE, (uint32_t)fd,
                     (uint32_t)(uintptr_t)buf, (uint32_t)blocks,
                     (uint32_t)(offset & 0xFFFFFFFFu),
                     (uint32_t)(offset >> 32));
}

int delta_blockdev_flush(int fd)
{
    return sys_call1(SYS_DELTA_BLOCKDEV_FLUSH, (uint32_t)fd);
}

int delta_blockdev_close(int fd)
{
    return sys_call1(SYS_DELTA_BLOCKDEV_CLOSE, (uint32_t)fd);
}

int delta_blockdev_info_into(int fd, blockdev_info_t *out)
{
    return sys_call2(SYS_DELTA_BLOCKDEV_INFO, (uint32_t)fd,
                     (uint32_t)(uintptr_t)out);
}

blockdev_info_t *delta_blockdev_info(int fd)
{
    if (!delta_blockdev_info_into(fd, &g_blockdev_info))
        return 0;
    return &g_blockdev_info;
}

int delta_meteorit_abi(void *call)
{
    return sys_call1(SYS_METEORIT_ABI, (uint32_t)(uintptr_t)call);
}
