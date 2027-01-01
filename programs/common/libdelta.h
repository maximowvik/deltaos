#ifndef DELTA_LIBDELTA_H
#define DELTA_LIBDELTA_H

/* User-space shim for DeltaOS programs (shared programs/common/,
 * linked into every program built by the top-level Makefile unless
 * the program provides its own libdelta.c): exposes VGA, keyboard,
 * block-device and shell-state services on top of syscall/sysret
 * syscall interface (kernel/syscall.h). The authoritative list of
 * syscall numbers is kernel/syscall.h; see Documents/PROGRAMS.md.
 * Implementations live in libdelta.c. */

#include <stdint.h>
#include <stddef.h>

#include "kernel/syscall.h"
#include "kernel/ipc.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/part.h"
#include "drivers/filesystem/vfs.h"
#include "drivers/filesystem/devfs.h"
#include "drivers/filesystem/fatfs/string.h"

/* Entry point a program must define (called by crt0.S with the
 * drive argument in EBX; return value is ignored, returning from
 * delta_main() exits via SYS_EXIT). */
int delta_main(unsigned drive);

/* Terminate the program immediately (SYS_EXIT); does not return. */
void delta_exit(void);

/* VGA colours (same values as drivers/video/vga.h). */
#define VGA_BLACK        0
#define VGA_BLUE         1
#define VGA_GREEN        2
#define VGA_CYAN         3
#define VGA_RED          4
#define VGA_MAGENTA      5
#define VGA_BROWN        6
#define VGA_LIGHTGRAY    7
#define VGA_WHITE        7
#define VGA_DARKGRAY     8
#define VGA_LIGHTBLUE    9
#define VGA_LIGHTGREEN   10
#define VGA_LIGHTCYAN    11
#define VGA_LIGHTRED     12
#define VGA_LIGHTMAGENTA 13
#define VGA_YELLOW       14
#define VGA_BRIGHTWHITE  15

/* Keyboard extended keys — must match drivers/input/keyboard/ps2.h. */
#define KEY_UP    0x101
#define KEY_DOWN  0x102
#define KEY_LEFT  0x103
#define KEY_RIGHT 0x104
#define KEY_HOME  0x105
#define KEY_END   0x106
#define KEY_PGUP  0x107
#define KEY_PGDN  0x108
#define KEY_INS   0x109
#define KEY_DEL   0x10A
#define KEY_F1    0x10B
#define KEY_F2    0x10C
#define KEY_F3    0x10D
#define KEY_F4    0x10E
#define KEY_F5    0x10F
#define KEY_F6    0x110
#define KEY_F7    0x111
#define KEY_F8    0x112
#define KEY_F9    0x113
#define KEY_F10   0x114
#define KEY_F11   0x115
#define KEY_F12   0x116

/* Console (syscalls). vga_print/serial_print keep the kernel names. */
void vga_put_cell(int x, int y, char c, unsigned short fg_color,
                  unsigned short bg_color);
void vga_put_cell_cp(int x, int y, unsigned int cp,
                     unsigned short fg_color, unsigned short bg_color);
unsigned vga_screen_cols(void);
unsigned vga_screen_rows(void);
void vga_cursor_set_visibility(int visible);
void vga_clear_screen(void);
void delta_vga_print(const char *s);
void delta_serial_print(const char *s);
/* Read up to `capacity` bytes from COM1 RX buffer (non-blocking).
 * Returns number of bytes read (0 if none available), -1 on error. */
int delta_serial_read(uint8_t *buf, uint32_t capacity);
/* Write raw bytes to COM1 without the kernel timestamp prefix.
 * Used by QMP-over-serial clients that need exact JSON on the wire. */
void delta_serial_write_raw(const char *s);
#define vga_print(s)    delta_vga_print(s)
#define serial_print(s) delta_serial_print(s)

/* Keyboard (syscall). Returns a ps2.h key code (ASCII for a plain
 * character, KEY_* (0x101..) for extended keys) or 0 when no key. */
int keyboard_poll_key(void);

/* Blocking keyboard read: returns a ps2.h key code (ASCII or KEY_*);
 * modifiers for that key are available via keyboard_mods(). */
int keyboard_wait_key(void);
int delta_key_inject(int key, unsigned mods);
int delta_read_dir(const char *path, struct sys_dirent *entries,
                    unsigned max_entries);
int delta_mouse_state(struct sys_mouse_info *out);
int delta_get_cwd(char *buffer, unsigned capacity);
/* Canonical volume+path locator for prompts: "sda:/DIR", "sdb1:/". */
int delta_get_cwd_locator(char *buffer, unsigned capacity);

/* Console cursor (SYS_GET_CURSOR): read current text cursor cell. */
void delta_get_cursor(int *x, int *y);

/* Interactive shell support (SYS_SHELL_INIT/CMD/UI_POLL/SCROLL). */
int delta_shell_init(void);
int delta_shell_cmd(const char *line);
int delta_ui_poll(void);
int delta_scroll(int lines);

/* Diagnostics/debug commands removed from the shell (SYS_SHELL_INFO):
 * "dmesg", "vmem", "heap", "exc", "sched", "smp", "proc", "fonts",
 * "fonttest", "refresh [hz]", "drivers", "usb", "mouse",
 * "fault div0|gp|pf". Returns 1 when handled, 0 for unknown commands. */
int delta_shell_info(const char *cmd);

/* Snapshot текстовой консоли для OpenGL-рендера (SYS_SCREEN_SNAPSHOT).
 * Возвращает требуемый размер буфера; заполняет buf при capacity >= size. */
uint32_t delta_screen_snapshot(void *buf, uint32_t capacity);
void delta_vga_shadow_mode(int enable);

/* Независимый буфер виртуального терминала (для экземпляров cmd).
 * Привязанный процесс выводит клетки/строки в свой VT, а не в VGA. */
int delta_vt_create(unsigned cols, unsigned rows);
int delta_vt_attach(int vt_id);
int delta_vt_resize(unsigned cols, unsigned rows);
uint32_t delta_vt_snapshot(void *buf, uint32_t capacity);
int delta_vt_scroll(int lines);
void delta_vt_destroy(int vt_id);

/* Block devices and FS cache control are declared in block.h / fs.h;
 * the implementations here forward to syscalls, so binaries do not
 * link the kernel drivers. fs_invalidate_drive() is declared in
 * drivers/filesystem/fs.h in the kernel; declare it here to avoid
 * pulling kernel-only headers into the user build. */
void fs_invalidate_drive(unsigned drive);
unsigned fs_get_cur_drive(void);

/* Whole-file I/O on the shell's current volume (paths relative to the
 * shell's cwd, or "sda:/..." / "sda1:/..." with an explicit prefix; see
 * Documents/PROGRAMS.md §5). fs_file_read copies up to capacity bytes
 * into buffer and stores the actual byte count in *out_len (may be NULL);
 * fs_file_write creates/truncates the file. Both return 1 on success.
 * NTFS targets are read-only and write fails. */
int fs_file_read(const char *path, void *buffer, unsigned capacity,
                 unsigned *out_len);
int fs_file_write(const char *path, const void *buffer, unsigned length);

/* Настройки программ по умолчанию. Для пользователя ищется
 * /user/<user>/config/<program>.conf (и <program>), для системы —
 * /etc/<program>.conf (и /etc/<program>). Если user == NULL/"" или
 * пользовательский файл отсутствует, читается системный. Возвращает 1 и
 * длину в *out_len при успехе. Сейчас роли/пользователи ещё не введены,
 * поэтому рабочий путь — системный /etc. */
int delta_config_read(const char *program, const char *user,
                      char *buffer, unsigned capacity, unsigned *out_len);

/* Keyboard modifiers (SYS_GET_MODS). The PS/2 driver returns plain ASCII
 * for Ctrl+letter, so TUI programs read the modifier state separately to
 * implement Ctrl shortcuts (like nano's ^O/^X/^G). */
#define MOD_CTRL   1
#define MOD_SHIFT  2
#define MOD_CAPS   4
unsigned keyboard_mods(void);

/* The command-line tail passed to the program (everything after
 * "<program.elf> [device]"), e.g. "./nano.elf /notes.txt" leaves
 * "/notes.txt" here. Returned as the number of bytes written (not
 * including the NUL). */
unsigned delta_prog_args(char *buffer, unsigned capacity);
#define prog_args(buf, cap) delta_prog_args(buf, cap)

/* Standard services (SYS_GET_TIME..SYS_RENAME in kernel/syscall.h). */

/* Local wall-clock time from the RTC: Unix seconds, 0 on RTC error. */
uint32_t delta_time(void);
/* Calendar snapshot; weekday 0=Sunday. Returns 1 on success. */
int delta_datetime(struct sys_datetime *out);
int delta_getpid(void);
/* Find a live user process by basename (e.g. "meteoritd.elf"); 0 if absent. */
int delta_find_process(const char *name);
int delta_set_process_name(const char *name);
int delta_interrupt_process(int pid, int children);
int delta_getppid(void);
int delta_setpgid(int pid, int pgid);
int delta_getpgid(int pid);
int delta_fork(void);
int delta_exec(const char *path);
int delta_wait(int pid, int *status);
int delta_try_wait(int pid, int *status);

/* Threads/TLS helpers (pthreads wrapper is in programs/common/pthread.h). */
int delta_thread_create(unsigned start, unsigned arg, unsigned trampoline);
void delta_thread_exit(int status) __attribute__((noreturn));
int delta_thread_join(int tid, int *status);
int delta_thread_self(void);
int delta_tls_get(int key);
int delta_tls_set(int key, unsigned value);
void delta_sleep(unsigned milliseconds);
void delta_yield(void);

/* Kernel heap. delta_alloc returns NULL on failure; delta_free(NULL) is
 * a no-op. Buffers stay valid for the life of the program. */
void *delta_alloc(unsigned size);
void delta_free(void *ptr);
void *delta_realloc(void *ptr, unsigned size);

/* File descriptors. fd 0/1/2 are console streams (write accepts 1=VGA,
 * 2=serial; read on 0 is not buffered and returns -1). SYS_O_* flags
 * and SYS_SEEK_* whence values live in kernel/syscall.h. Opened files
 * start at fd 3; close() flushes modified contents back to the volume. */
int fs_open(const char *path, int flags);
int fs_read(int fd, void *buffer, unsigned count);
int fs_write(int fd, const void *buffer, unsigned count);
int fs_close(int fd);
int fs_seek(int fd, int offset, int whence);
int delta_dup2(int oldfd, int newfd);
int delta_chdir(const char *path);
/* Metadata without opening: 1 when the path exists. */
int fs_stat(const char *path, unsigned *size, int *is_dir);

/* POSIX compatibility layer (TODO 1.8.1). These functions use the
 * DELTA_O_* / DELTA_PROT_* / DELTA_MAP_* constants from kernel/syscall.h;
 * programs/common/posix.h provides the familiar open/read/write/fork/... names. */
int delta_posix_open(const char *path, int flags);
int delta_posix_read(int fd, void *buffer, unsigned count);
int delta_posix_write(int fd, const void *buffer, unsigned count);
int delta_posix_close(int fd);
int delta_posix_lseek(int fd, int offset, int whence);
int delta_posix_fork(void);
int delta_posix_exec(const char *path);
int delta_posix_wait(int pid, int *status);
int delta_posix_waitpid(int pid, int *status, int options);
void delta_posix_exit(int status) __attribute__((noreturn));
void *delta_mmap(void *addr, unsigned length, int prot, int flags,
                 int fd, unsigned offset);
int delta_munmap(void *addr, unsigned length);
int delta_ioctl(int fd, int request, void *arg);

/* System summary (OS/CPU/RAM/disk/display) for monitor programs. */
int delta_sysinfo(struct sys_system_info *out);

/* Системный монитор (btop): CPU, load avg, процессы, память, диски, сеть. */
int delta_cpu_stats(unsigned index, struct sys_cpu_stat *out);
int delta_gpu_stats(struct sys_gpu_stats *out);
int delta_power(int action);
int delta_loadavg(struct sys_load_avg *out);
int delta_proc_info(unsigned slot, struct sys_proc_info *out);
int delta_mem_stats(struct sys_mem_stats *out);
int delta_disk_stats(unsigned index, struct sys_disk_info *out);
/* Пересканировать носители (вставка/извлечение CD/DVD): 1 если что-то изменилось. */
int delta_block_rescan(void);
/* Извлечь диск из CD/DVD или размонтировать съёмный носитель: 0/-1. */
int delta_block_eject(unsigned drive);
int delta_net_stats(unsigned index, struct sys_net_info *out);
/* Блокирующий сон на ms миллисекунд: задача спит, CPU учитывается как простой. */
void delta_sleep_idle(unsigned milliseconds);

/* VFS typed objects (TODO 1.7.1). delta_stat() returns a pointer to an
 * internal per-program object_info_t (valid until the next delta_stat),
 * or NULL when missing. delta_get_type() returns OBJ_TYPE_UNKNOWN when
 * missing. */
int delta_stat_into(const char *path, object_info_t *out);
object_info_t *delta_stat(const char *path);
object_type_t delta_get_type(const char *path);
int delta_is_file(const char *path);
int delta_is_directory(const char *path);
int delta_is_device(const char *path);
int delta_is_blockdev(const char *path);
int fs_unlink(const char *path);
int fs_mkdir(const char *path);
int fs_rename(const char *old_path, const char *new_path);

/* Devices and block devices (TODO 1.7.5). Device paths: /disks/<name>
 * (sda, sr1, fd0, md0; блоки — в 512-байтных секторах), /dev/null,
 * /dev/zero. Ошибки — отрицательные значения (fd — это отдельное
 * пространство дескрипторов device/blockdev). blockdev_info_t
 * определён в drivers/filesystem/block.h. */
int delta_device_open(const char *path, int flags);
int delta_device_read(int fd, void *buf, unsigned count);
int delta_device_write(int fd, const void *buf, unsigned count);
int delta_device_ioctl(int fd, int request, void *arg);
int delta_device_close(int fd);
int delta_blockdev_open(const char *path);
int delta_blockdev_read(int fd, void *buf, uint64_t blocks, uint64_t offset);
int delta_blockdev_write(int fd, const void *buf, uint64_t blocks,
                         uint64_t offset);
int delta_blockdev_flush(int fd);
int delta_blockdev_close(int fd);
int delta_blockdev_info_into(int fd, blockdev_info_t *out);
blockdev_info_t *delta_blockdev_info(int fd);

/* Move the console cursor to cell (x, y); an active cursor is drawn as a
 * yellow underline in the framebuffer backend. Used by TUI programs. */
void delta_set_cursor(int x, int y);

/* Full-screen (TUI) programs: capture the shell screen before clearing
 * it and put it back on exit, like the alternate screen in a terminal. */
void delta_screen_save(void);
void delta_screen_restore(void);

/* IPC (TODO 1.6.1): pipes, signals, shared memory, message queues. */
int delta_pipe(int fds[2]);
int delta_signal(int sig, void (*handler)(int));
int delta_kill(int pid, int sig);
int delta_dmem_call(void *call); /* SYS_DELTA_MEM: struct delta_mem_call * */
int delta_shm_create(unsigned key, unsigned size);
void *delta_shm_attach(int id);
int delta_shm_detach(void *addr);
int delta_shm_destroy(int id);
int delta_mq_create(unsigned key);
int delta_mq_send(int id, unsigned type, const void *data, unsigned len);
int delta_mq_recv(int id, unsigned type, void *data, unsigned capacity);
int delta_mq_destroy(int id);

/* DeltaOS-specific calls (TODO 1.8.2). */
int delta_spawn(const char *path, unsigned drive);
int delta_ipc_send(int pid, unsigned type, const void *data, unsigned len);
/* Подсистема логирования действий (log_system.elf): отправляет строку
 * "<component>: <msg>" в почтовый ящик процесса log_system.elf. Если
 * сервис не запущен — возвращает -1 (вызывающий сам печатает в serial). */
#define DELTA_LOG_IPC_TYPE 0x4C4F4753u /* 'LOGS' */
int delta_log_send(const char *component, const char *msg);
int delta_ipc_recv(unsigned type, void *data, unsigned capacity);
int delta_ipc_recv_from(unsigned type, void *data, unsigned capacity,
                        int *sender_pid_out);
/* Блокирующее ожидание сообщения в своём mailbox без опроса.
 * type == 0 — любое сообщение; timeout_ms == 0 — без таймаута.
 * Возвращает 1, если сообщение есть, и 0 при истечении таймаута. */
int delta_ipc_wait(unsigned type, unsigned timeout_ms);
int delta_ipc_watch_exit(int enable);
/* 1.6.3: zero-copy IPC (payload в shared memory, ядро не копирует 512 Б). */
int delta_ipc_send_zc(int dst_pid, unsigned type, int shm_id,
                      unsigned offset, unsigned len);
int delta_ipc_recv_zc(unsigned type, struct sys_ipc_zc_msg *out);

/* 1.6.3: асинхронное SQ/CQ-кольцо IPC в стиле io_uring. Пользователь
 * пишет SQE и читает CQE в разделяемой памяти (без syscall-копий). */
typedef struct delta_ipc_ring {
    int id;
    ipc_ring_hdr_t *hdr;
    ipc_ring_sqe_t *sq;
    ipc_ring_cqe_t *cq;
    uint32_t entries;
    uint32_t cq_entries;
    uint32_t mask;
    uint32_t cq_mask;
} delta_ipc_ring_t;

int delta_ipc_ring_setup(delta_ipc_ring_t *ring, unsigned entries);
int delta_ipc_ring_destroy(delta_ipc_ring_t *ring);
int delta_ipc_ring_send_zc(delta_ipc_ring_t *ring, int dst_pid,
                           unsigned type, int shm_id, unsigned offset,
                           unsigned len, uint64_t user_data);
int delta_ipc_ring_recv_zc(delta_ipc_ring_t *ring, unsigned type,
                           uint64_t user_data);
int delta_ipc_ring_enter(delta_ipc_ring_t *ring, unsigned to_submit,
                         unsigned min_complete, unsigned timeout_ms);
const ipc_ring_cqe_t *delta_ipc_ring_cqe(delta_ipc_ring_t *ring);
void delta_ipc_ring_advance(delta_ipc_ring_t *ring, unsigned count);
int delta_create_file(const char *path, unsigned mode);
int delta_create_directory(const char *path, unsigned mode);
int delta_create_device(const char *path, unsigned dev, unsigned mode);
int delta_create_blockdev(const char *path, unsigned dev, unsigned mode);
int delta_driver_load(const char *path_or_name);
int delta_driver_unload(int id);
/* Fatal blue screen with the given stop code (does not return normally). */
void delta_bsod(uint32_t code);
int delta_selftest(unsigned int id);
int delta_set_prog_args(const char *args);

/* User-space driver manager (TODO 2.1.2). */
int delta_userdrv_register(const char *name, const char *version,
                           const char *path, unsigned api_version,
                           unsigned max_restarts);
int delta_userdrv_load(const char *name, unsigned arg);
int delta_userdrv_unload(const char *name);
int delta_userdrv_info(const char *name, struct sys_userdrv_info *out);

/* Hardware access for user-space driver processes (driver_id > 0). */
int delta_drv_pci_find(unsigned vendor, unsigned device);
int delta_drv_pci_find_class(unsigned class_code, unsigned index);
int delta_drv_pkg_count(void);
int delta_drv_pkg_info(unsigned index, struct sys_drv_pkg_info *out);
int delta_drv_pkg_load(const char *name, unsigned fatal);
int delta_drv_pkg_unload(const char *name);
int delta_drv_pkg_restart(const char *name);
int delta_hw_match(const char *spec);
uint32_t delta_drv_pci_read(unsigned packed, unsigned offset);
int delta_drv_pci_write(unsigned packed, unsigned offset, uint32_t value);
int delta_drv_io_read(unsigned port, unsigned width);
int delta_drv_io_write(unsigned port, unsigned width, uint32_t value);
void *delta_drv_mmio_map(uint64_t phys, unsigned length);
/* Кэшируемый (WB) маппинг VRAM/FB для драйверов; MMIO-регистры — mmio_map. */
void *delta_drv_vram_map(uint64_t phys, unsigned length);
void *delta_drv_dma_alloc(unsigned length, uint32_t *phys_out);
/* L2.5: физические страницы shm-сегмента (zero-copy backing для virtio-gpu).
 * Возвращает число страниц или -1; max_pages=0 — только size/pages. */
int delta_drv_shm_phys(int shm_id, uint32_t *size_out, uint32_t *pages_out,
                       uint32_t *phys_out, uint32_t max_pages);
int delta_drv_fb_get(struct sys_drv_fb_info *out);
int delta_drv_fb_set(const struct sys_drv_fb_info *info);
int delta_drv_usb_claim(void);
int delta_drv_usb_claim_kind(unsigned kind);
int delta_drv_usb_add_device(unsigned addr, unsigned vendor, unsigned product,
                             unsigned interface_class, unsigned kind,
                             unsigned low_speed);
int delta_drv_usb_key_event(int key, unsigned mods);
int delta_drv_usb_report(void);
int delta_drv_block_register(int kind, uint32_t sectors, const char *model,
                             int writable);
int delta_drv_block_unregister(int slot);
int delta_drv_block_media(int slot, uint32_t sectors);
int delta_drv_usb_dev_count(void);
int delta_drv_usb_dev_info(unsigned index, struct sys_usb_dev_info *out);
int delta_drv_usb_add_device2(const struct sys_usb_dev_info *info);
int delta_drv_usb_xfer(const struct sys_usb_xfer *req);
int delta_drv_usb_mouse_event(int dx, int dy, unsigned buttons, int wheel);
int delta_drv_usb_mouse_abs_event(int x, int y, unsigned buttons, int wheel);
int delta_drv_block_read(unsigned drive, uint32_t lba, void *buffer);
int delta_drv_block_write(unsigned drive, uint32_t lba, const void *buffer);
int delta_drv_acpi_claim(const struct sys_acpi_state *state);
int delta_drv_acpi_notify(unsigned event, uint32_t value0, uint32_t value1);
int delta_drv_net_register(const char *name, const uint8_t *mac,
                           unsigned mtu);
int delta_drv_net_unregister(int slot);
int delta_drv_net_tx_pop(int slot, void *buf, unsigned capacity);
int delta_drv_net_rx_push(int slot, const void *data, unsigned len);
int delta_drv_display_event(unsigned width, unsigned height, unsigned bpp);
int delta_net_open(const char *name);
int delta_net_stop(const char *name);
int delta_net_send(const char *name, const void *data, unsigned len);
int delta_net_recv(const char *name, void *buf, unsigned capacity);
uint32_t delta_uptime_ms(void);
uint32_t delta_perf_now_us(void);
void delta_perf_record(unsigned stage, uint32_t duration_us, uint32_t bytes);
void delta_perf_frame(uint32_t start_us);

/* DRM/KMS (TODO 4.1.1). */
int delta_drm_info(unsigned card, struct sys_drm_info *out);
int delta_drm_mode_get(unsigned card, unsigned index,
                       struct sys_drm_mode *out);
int delta_drm_set_mode(unsigned card, unsigned width, unsigned height,
                       unsigned bpp);
int delta_drm_set_mode_auto(unsigned card, unsigned width, unsigned height,
                            unsigned bpp);
int delta_drm_fb_create(unsigned card, unsigned width, unsigned height,
                        unsigned bpp, unsigned format, unsigned *id_out);
int delta_drm_fb_destroy(unsigned card, unsigned id);
int delta_drm_fb_info(unsigned card, unsigned id,
                      struct sys_drm_fb_info *out);
void *delta_drm_fb_map(unsigned card, unsigned id);
int delta_drm_fb_unmap(unsigned card, unsigned id, void *addr);
int delta_drm_flip(unsigned card, unsigned id, unsigned flags);
int delta_drm_flip_fence(struct sys_drm_flip_req *req);
int delta_drm_fence_wait(unsigned id, unsigned timeout_ms);
int delta_drm_plane_set(const struct sys_drm_plane_req *req);
int delta_drm_plane_get(unsigned card, unsigned plane,
                        struct sys_drm_plane_info *out);
int delta_drm_vblank_wait(unsigned card, unsigned timeout_ms);
int delta_drm_fb_create_flags(unsigned card, unsigned width, unsigned height,
                              unsigned bpp, unsigned format, unsigned flags,
                              unsigned *id_out);
int delta_drm_lease_acquire(const char *owner, unsigned flags);
int delta_drm_lease_release(void);
int delta_drm_lease_info(struct sys_drm_lease_info *out);
int delta_drm_fence_info(unsigned id, struct sys_drm_fence_info *out);
/* L2.4: DRM render-node (offscreen BO, без lease/modeset). */
int delta_drm_render_open(void);
int delta_drm_render_close(void);
int delta_drm_render_info(struct sys_drm_render_info *out);
int delta_drm_render_fb_create(unsigned width, unsigned height, unsigned bpp,
                               unsigned format, unsigned *id_out);
int delta_drm_render_fb_destroy(unsigned id);
int delta_drm_render_fb_info(unsigned id, struct sys_drm_fb_info *out);
void *delta_drm_render_fb_map(unsigned id);
int delta_drm_render_fb_unmap(unsigned id, void *addr);
int delta_drv_event_poll(struct sys_driver_event *out);
int delta_drv_drm_flip_done(unsigned fence_id, unsigned generation);

/* Input / evdev (TODO 4.3.1): device table, event stream and virtual
 * devices. Events use struct sys_input_event from kernel/syscall.h. */
int delta_input_dev_count(void);
int delta_input_dev_info(unsigned index, struct sys_input_dev_info *out);
int delta_input_read(unsigned index, struct sys_input_event *buf,
                     unsigned max_events);
int delta_input_inject(unsigned index, unsigned type, unsigned code,
                       int value);
int delta_input_dev_create(const char *name, unsigned type, unsigned seat);
int delta_input_dev_destroy(unsigned index);
int delta_input_watch(int enable);

/* Window compositor / window manager (TODO 4.1.2/4.1.3). */
void delta_drm_win_req_default(struct sys_drm_win_req *req, unsigned fb_id);
int delta_drm_win_create(const struct sys_drm_win_req *req);
int delta_drm_win_destroy(unsigned win_id);
int delta_drm_win_set_attr(unsigned win_id,
                           const struct sys_drm_win_req *req);
int delta_drm_win_zorder(unsigned win_id, unsigned op, unsigned ref_win_id);
int delta_drm_win_compose(unsigned frame);
int delta_drm_win_compose_rect(unsigned frame, int x, int y,
                               unsigned w, unsigned h);
int delta_drm_win_list(struct sys_drm_win_info *out, unsigned max);
unsigned delta_get_refresh_hz(void);

/* Linux Driver Compatibility Layer (TODO 2.2.1). */
int delta_lxmod_register(const struct sys_lxmod_desc *desc);
int delta_lxmod_load(const char *name);
int delta_lxmod_unload(const char *name);
int delta_lxmod_info(const char *name, struct sys_lxmod_info *out);

/* 10.1.1: версионированный Meteorit ABI (struct meteorit_abi_call). */
int delta_meteorit_abi(void *call);

#endif /* DELTA_LIBDELTA_H */
