#ifndef KERNEL_SYSCALL_INTERNAL_H
#define KERNEL_SYSCALL_INTERNAL_H

#include "syscall.h"
#include "sys_fd.h"
#include "drivers/video/vga.h"
#include "input/keyboard/ps2.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/part.h"
#include "drivers/filesystem/devfs.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/vfs.h"
#include "drivers/input/keyboard/keyboard.h"
#include "drivers/input/mouse/mouse.h"
#include "elf.h"
#include "drivers/rtc/rtc.h"
#include "heap.h"
#include "keyinput.h"
#include "sched.h"
#include "process.h"
#include "vt.h"
#include "ringpolicy.h"
#include "vmem.h"
#include "thread.h"
#include "ipc.h"
#include "driver.h"
#include "usrdrv.h"
#include "lcompat.h"
#include "lcompat_types.h"
#include "driverpkg.h"
#include "drivers/bus/pci.h"
#include "drivers/usb/usb.h"
#include "timer.h"
#include "boot/bootinfo.h"
#include "bsod.h"
#include "shell.h"
#include "selftest.h"
#include "status.h"
#include "drivers/acpi/acpi.h"
#include "drm.h"
#include "drm_wm.h"
#include "drm_lease.h"
#include "drm_fence.h"
#include "driver_event.h"
#include "input.h"
#include "percpu.h"
#include <stddef.h>
#include <stdint.h>

/* SYS-001: размеры временных kernel-буферов на границе syscall. */
#define SYS_IO_CHUNK 512u      /* размер чанка для device/pipe копирования */
#define SYS_SCREEN_SNAPSHOT_MAX 131072u
/* SYS-004: единый предел одного вызова copy_from_user/copy_to_user;
 * внутри диапазон обрабатывается page-чанками (<= 4 KiB). Файловые
 * операции режут крупные передачи на чанки, поэтому размер файла этим
 * значением не ограничен. */
#define SYS_USER_COPY_MAX 0x400000u

/* SYS-002: redirect-поля принадлежат текущему CPU (GS.base). */
#define syscall_redirect_esp   (percpu_this()->redirect_esp)
#define syscall_redirect_cr3   (percpu_this()->redirect_cr3)
#define syscall_redirect_space (percpu_this()->redirect_space)

/* Блокирующий сон до истечения ms тиков: задача помечается wait_idle,
 * тики уходят в простой CPU, а не в busy-wait PIT. */
void sys_sleep_idle_ms(uint32_t ms);

int syscall_fs_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_proc_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_thread_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_ipc_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_mem_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_drv_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_drm_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                        int drv_id, struct syscall_regs *regs,
                        uint64_t *ret_io);
int syscall_dmem_dispatch(uint32_t nr, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid,
                          int drv_id, struct syscall_regs *regs,
                          uint64_t *ret_io);

typedef struct {
    uintptr_t entries;
    unsigned max_entries;
    unsigned count;
    int error;
} sys_dir_ctx_t;
extern void sys_read_dir_cb(const char *name, uint32_t size, int is_dir,
                            void *ctx);
extern __attribute__((noinline)) int copy_from_user(void *dst, uintptr_t src, uint32_t len);
extern __attribute__((noinline)) int copy_to_user(uintptr_t dst, const void *src, uint32_t len);
/* Копирование без ограничения SYS_USER_COPY_MAX: диапазон режется на
 * безопасные чанки. Используется для файлов произвольного размера. */
extern int sys_copy_from_user_large(void *dst, uintptr_t src, uint32_t len);
extern int sys_copy_to_user_large(uintptr_t dst, const void *src, uint32_t len);
extern __attribute__((noinline)) int copy_user_string(char *dst, uint32_t cap, uintptr_t src);
extern __attribute__((noinline)) int is_user_ptr_valid(const void *ptr, uint32_t size);
extern __attribute__((noinline)) int is_user_ptr_writable(const void *ptr, uint32_t size);
extern int32_t sys_days_from_civil(int y, unsigned m, unsigned d);
extern uint32_t sys_drv_io_read(unsigned port, unsigned width);
extern int sys_drv_io_write(unsigned port, unsigned width, uint32_t value);
extern int sys_drv_pci_find(unsigned vendor, unsigned device);
extern int sys_drv_pci_find_class(unsigned class_code, unsigned index);
extern int sys_drv_pci_valid(unsigned packed, unsigned offset);
extern int sys_fd_close(int fd);
extern int sys_fd_dup2(int oldfd, int newfd);
extern int sys_fd_is_used(int fd);
extern int sys_fd_open(const char *path, uint32_t flags);
extern int sys_fd_read(int fd, void *buffer, uint32_t count);
extern int sys_fd_seek(int fd, int32_t offset, uint32_t whence);
extern int sys_fd_stat(int fd, uint32_t *size, int *is_dir, uint32_t *kind);
extern int sys_fd_write(int fd, const void *buffer, uint32_t count);
extern int sys_hw_match(const char *spec);
extern int sys_ioctl(int fd, int request, void *arg);
extern void sys_memzero(void *dst, uint32_t n);
extern uint32_t sys_mmap(const struct sys_mmap_args *args);
extern int sys_pipe_create_fds(int fds[2]);
extern int sys_rtc_epoch(uint32_t *out);
extern void sys_serial_putc(char c);
/* Медленно неблокирующее чтение до `capacity` байт из COM1.
 * Возвращает число прочитанных байт (0 если пусто), -1 при ошибке. */
extern int sys_serial_read(uint8_t *buf, uint32_t capacity);
extern void sys_serial_write_raw(const char *s);
extern void sys_sleep_ms(uint32_t ms);
extern int sys_stdin_read(char *dst, uint32_t count);
extern __attribute__((noinline)) int user_write_string(uintptr_t addr, int serial);

#endif /* KERNEL_SYSCALL_INTERNAL_H */
