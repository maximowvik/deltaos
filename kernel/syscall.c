/* kernel/syscall.c — int 0x80 system calls for user ELF programs.
 *
 * The kernel is still a single flat ring-0 image without paging, so user
 * programs (the ELF programs in programs/, loaded by kernel/elf.c at 0x400000) run at
 * ring 0 on their own stack and pass raw pointers in registers. The
 * vector works while interrupts are disabled: a software `int` always
 * vectors through the IDT. Only gate 0x80 is installed; every other
 * entry stays empty, so a stray hardware IRQ (IF=0 anyway) cannot end
 * up in uninitialized memory.
 *
 * SYS_EXIT is special: the dispatcher raises syscall_exit_requested and
 * the asm stub (kernel/syscall_asm.S) abandons the interrupt frame and
 * the program stack, resuming the kernel in the ELF loader trampoline.
 */
#include "syscall.h"
#include "drivers/video/vga.h"
#include "input/keyboard/ps2.h"
#include "drivers/filesystem/block.h"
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
#include "vmem.h"
#include "thread.h"
#include "ipc.h"
#include "driver.h"
#include "usrdrv.h"
#include "lcompat.h"
#include "driverpkg.h"
#include "drivers/bus/pci.h"
#include "drivers/usb/usb.h"
#include "timer.h"
#include "boot/bootinfo.h"
#include "bsod.h"
#include "shell.h"
#include "selftest.h"
#include "status.h"
#include "drm.h"
#include <stddef.h>
#include <stdint.h>

extern void syscall_entry(void);

/* Set by the SYS_EXIT case; consumed by the asm stub after popal. */
volatile int syscall_exit_requested;
/* SYS_EXEC redirect: consumed by syscall_entry before it touches the old
 * user stack again. esp points at a 13-dword scheduler frame in the new
 * address space, cr3 is its page directory and space is its vm_space_t. */
volatile uint64_t syscall_redirect_esp;
volatile uint64_t syscall_redirect_cr3;
volatile void *syscall_redirect_space;

/* Таблица IDT живёт в kernel/idt.c: idt_init() ставит все векторы,
 * включая 0x80 -> syscall_entry. Здесь приватной таблицы больше нет,
 * чтобы два lidt не перезаписывали друг друга. */

/* COM1 output for SYS_WRITE_SERIAL (the shell's serial helpers are
 * file-static in kernel/shell.c, so programs get their own copy here). */
static inline void ser_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t ser_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static void serial_write(const char *s)
{
    while (*s) {
        while (!(ser_inb(0x3F8 + 5) & 0x20)) { }
        ser_outb(0x3F8, (uint8_t)*s++);
    }
}

/* Hardware access for external user-space drivers (driver_id > 0). */
static void sys_outb(uint16_t port, uint8_t value);
static uint8_t sys_inb(uint16_t port);
static void sys_sleep_ms(uint32_t ms);

static inline uint16_t sys_inw(uint16_t port)
{
    uint16_t val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline uint32_t sys_inl(uint16_t port)
{
    uint32_t val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void sys_outw(uint16_t port, uint16_t val)
{
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline void sys_outl(uint16_t port, uint32_t val)
{
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

typedef struct sys_pci_find_ctx {
    uint16_t vendor;
    uint16_t device;
    int found;
    unsigned packed;
} sys_pci_find_ctx_t;

static void sys_pci_find_cb(unsigned bus, unsigned device, unsigned function,
                            void *ctx)
{
    sys_pci_find_ctx_t *c = (sys_pci_find_ctx_t *)ctx;

    if (!c || c->found)
        return;
    if (pci_config_read16(bus, device, function, 0x00) != c->vendor ||
        pci_config_read16(bus, device, function, 0x02) != c->device)
        return;
    c->found = 1;
    c->packed = ((bus & 0xFFu) << 16) | ((device & 0x1Fu) << 8) |
                (function & 0x07u);
}

static int sys_drv_pci_find(unsigned vendor, unsigned device)
{
    sys_pci_find_ctx_t ctx = { 0, 0, 0, 0 };

    if (vendor > 0xFFFFu || device > 0xFFFFu)
        return -1;
    ctx.vendor = (uint16_t)vendor;
    ctx.device = (uint16_t)device;
    (void)pci_enumerate(sys_pci_find_cb, &ctx);
    return ctx.found ? (int)ctx.packed : -1;
}

typedef struct {
    unsigned class_code;
    unsigned index;
    unsigned seen;
    int found;
    unsigned packed;
} sys_pci_find_class_ctx_t;

static void sys_pci_find_class_cb(unsigned bus, unsigned device,
                                  unsigned function, void *ctx)
{
    sys_pci_find_class_ctx_t *c = (sys_pci_find_class_ctx_t *)ctx;
    uint32_t class_reg;
    unsigned code;

    if (!c || c->found)
        return;
    class_reg = pci_config_read32(bus, device, function, 0x08);
    code = (class_reg >> 8) & 0xFFFFFFu;
    if (code != c->class_code)
        return;
    if (c->seen++ != c->index)
        return;
    c->found = 1;
    c->packed = ((bus & 0xFFu) << 16) | ((device & 0x1Fu) << 8) |
                (function & 0x07u);
}

static int sys_drv_pci_find_class(unsigned class_code, unsigned index)
{
    sys_pci_find_class_ctx_t ctx;

    if (class_code > 0xFFFFFFu || index > 255u)
        return -1;
    ctx.class_code = class_code;
    ctx.index = index;
    ctx.seen = 0;
    ctx.found = 0;
    ctx.packed = 0;
    (void)pci_enumerate(sys_pci_find_class_cb, &ctx);
    return ctx.found ? (int)ctx.packed : -1;
}

static int sys_hw_hex(char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

static int sys_hw_parse_hex(const char **pp, char term, unsigned *out)
{
    const char *p = *pp;
    unsigned value = 0;
    int digits = 0;

    while (*p && (term ? *p != term : 1)) {
        int d = sys_hw_hex(*p);
        if (d < 0 || digits >= 6)
            return -1;
        value = (value << 4) | (unsigned)d;
        digits++;
        p++;
    }
    if (!digits)
        return -1;
    if (term && *p == term)
        p++;
    *pp = p;
    *out = value;
    return 0;
}

static int sys_hw_probe_sb16(unsigned base)
{
    unsigned i;

    if (base < 0x100u || base > 0xFF0u)
        return 0;
    sys_outb((uint16_t)(base + 0x06u), 1);
    for (i = 0; i < 1000u; i++)
        (void)sys_inb(0x80u);
    sys_sleep_ms(1);
    sys_outb((uint16_t)(base + 0x06u), 0);
    for (i = 0; i < 20000u; i++) {
        uint8_t st = sys_inb((uint16_t)(base + 0x0Eu));
        if (st & 0x80u) {
            uint8_t data = sys_inb((uint16_t)(base + 0x0Au));
            return data == 0xAAu ? 1 : 0;
        }
    }
    return 0;
}

static int sys_hw_match(const char *spec)
{
    char buf[64];
    unsigned n = 0;
    const char *p;

    if (!spec)
        return -1;
    while (spec[n] && n + 1u < sizeof(buf)) {
        buf[n] = spec[n];
        n++;
    }
    buf[n] = '\0';
    if (n == 0 || spec[n] != '\0')
        return -1;
    if (buf[0] == 'p' && buf[1] == 'c' && buf[2] == 'i' &&
        buf[3] == ':') {
        unsigned vendor = 0, device = 0;
        p = buf + 4;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
            p += 2;
        if (sys_hw_parse_hex(&p, ':', &vendor) != 0 ||
            sys_hw_parse_hex(&p, '\0', &device) != 0)
            return -1;
        return sys_drv_pci_find(vendor, device) >= 0 ? 1 : 0;
    }
    if (buf[0] == 'p' && buf[1] == 'c' && buf[2] == 'i' &&
        buf[3] == '-' && buf[4] == 'c' && buf[5] == 'l' &&
        buf[6] == 'a' && buf[7] == 's' && buf[8] == 's' &&
        buf[9] == ':') {
        unsigned code = 0;
        p = buf + 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
            p += 2;
        if (sys_hw_parse_hex(&p, '\0', &code) != 0)
            return -1;
        /* Короткая запись "0403" (база+подкласс) дополняется prog-if=0. */
        if (code <= 0xFFFFu)
            code <<= 8;
        return sys_drv_pci_find_class(code, 0) >= 0 ? 1 : 0;
    }
    if (buf[0] == 's' && buf[1] == 'b' && buf[2] == '1' &&
        buf[3] == '6' && buf[4] == ':') {
        unsigned base = 0;
        const char *q = buf + 5;
        if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X')) {
            p = q + 2;
            if (sys_hw_parse_hex(&p, '\0', &base) != 0)
                return -1;
        } else {
            if (!*q)
                return -1;
            while (*q) {
                if (*q < '0' || *q > '9')
                    return -1;
                base = base * 10u + (unsigned)(*q - '0');
                if (base > 0xFFFFu)
                    return -1;
                q++;
            }
        }
        return sys_hw_probe_sb16(base);
    }
    return -1;
}

static int sys_drv_pci_valid(unsigned packed, unsigned offset)
{
    unsigned bus = (packed >> 16) & 0xFFu;
    unsigned dev = (packed >> 8) & 0xFFu;
    unsigned fn = packed & 0x07u;

    if (packed > 0xFFFFFFu || dev >= 32u || (offset & 3u) != 0 ||
        offset > 0xFCu)
        return 0;
    (void)bus;
    (void)fn;
    return 1;
}

static uint32_t sys_drv_io_read(unsigned port, unsigned width)
{
    if (port > 0xFFFFu || (width != 1u && width != 2u && width != 4u) ||
        port + width > 0x10000u)
        return (uint32_t)-1;
    if (width == 1u)
        return sys_inb((uint16_t)port);
    if (width == 2u)
        return sys_inw((uint16_t)port);
    return sys_inl((uint16_t)port);
}

static int sys_drv_io_write(unsigned port, unsigned width, uint32_t value)
{
    if (port > 0xFFFFu || (width != 1u && width != 2u && width != 4u) ||
        port + width > 0x10000u)
        return -1;
    if (width == 1u)
        sys_outb((uint16_t)port, (uint8_t)value);
    else if (width == 2u)
        sys_outw((uint16_t)port, (uint16_t)value);
    else
        sys_outl((uint16_t)port, value);
    return 0;
}

/* Gate 0x80 устанавливает idt_init() (kernel/idt.c). Функция оставлена
 * для совместимости вызова из main(): отдельная инициализация не нужна,
 * главное — вызвать idt_init() до запуска пользовательских программ. */
void syscall_init(void)
{
}


/* --- Standard services (TODO 1.2.4) --------------------------------- */

#define SYS_FILE_MAX 0x400000u /* 4 MiB per open file */

typedef struct sys_file {
    int used;
    int flags;
    int writable;
    int dirty;
    uint32_t size;
    uint32_t pos;
    char *data;
    char path[FS_PATH_CAP];
    int pipe_id;     /* 0 = regular file, >0 = IPC pipe */
    int pipe_dir;    /* 1 = read end, 2 = write end */
} sys_file_t;

static sys_file_t sys_files[SYS_MAX_FDS];

static uint32_t sys_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static void sys_strcpy(char *dst, const char *src)
{
    while ((*dst++ = *src++) != '\0') { }
}

static void sys_memzero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--) *p++ = 0;
}

static void sys_memcopy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static void sys_outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static uint8_t sys_inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void sys_serial_putc(char c)
{
    while (!(sys_inb(0x3F8 + 5) & 0x20)) { }
    sys_outb(0x3F8, (uint8_t)c);
}

/* PIT channel 2 one-shot; ~1.19 MHz, so N ms needs N*1193 counts.
 * status.c uses PIT channel 0 ticks (IRQ0), so channel 2 here is free. */
static void sys_sleep_ms(uint32_t ms)
{
    while (ms) {
        uint32_t chunk = ms > 50u ? 50u : ms;
        uint32_t count = chunk * 1193u;
        if (count > 65535u) count = 65535u;
        sys_outb(0x43, 0xB0);
        sys_outb(0x42, (uint8_t)(count & 0xFF));
        sys_outb(0x42, (uint8_t)((count >> 8) & 0xFF));
        while (!(sys_inb(0x61) & 0x20)) { }
        ms -= chunk;
    }
}

/* Days since 1970-01-01 (Howard Hinnant's civil-from-days inverse). */
static int32_t sys_days_from_civil(int y, unsigned m, unsigned d)
{
    int32_t era;
    unsigned yoe;
    unsigned doy;
    unsigned doe;
    int m2;

    y -= m <= 2u;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    m2 = (int)m + (m > 2u ? -3 : 9);
    doy = (unsigned)((153 * m2 + 2) / 5) + d - 1u;
    doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static int sys_rtc_epoch(uint32_t *out)
{
    rtc_datetime_t dt;
    int32_t days;

    if (!out || !rtc_read_datetime(&dt)) return 0;
    days = sys_days_from_civil((int)dt.year, dt.month, dt.day);
    *out = (uint32_t)((int64_t)days * 86400 +
                      (int64_t)dt.hour * 3600 +
                      (int64_t)dt.minute * 60 + dt.second);
    return 1;
}

static sys_file_t *sys_fd_get(int fd)
{
    if (fd < 3 || fd >= SYS_MAX_FDS) return NULL;
    if (!sys_files[fd].used) return NULL;
    return &sys_files[fd];
}

static int sys_fd_open(const char *path, uint32_t flags)
{
    int fd = -1;
    sys_file_t *f = NULL;
    uint32_t size = 0;
    uint32_t i;
    int is_dir = 0;
    int exists;
    int writable = (flags & (SYS_O_WRONLY | SYS_O_RDWR)) != 0;
    char dummy = 0;

    if (!path || sys_strlen(path) >= FS_PATH_CAP) return -1;
    for (i = 3; i < SYS_MAX_FDS; ++i) {
        if (!sys_files[i].used) { fd = (int)i; f = &sys_files[fd]; break; }
    }
    if (!f) return -1;

    exists = fs_stat_path(path, &size, &is_dir);
    if (exists && is_dir) return -1;
    if (!exists && !(flags & SYS_O_CREAT)) return -1;
    if (!exists || ((flags & SYS_O_TRUNC) && writable)) {
        if (!fs_write_file_full(path, &dummy, 0)) return -1;
        size = 0;
    }
    if (size > SYS_FILE_MAX) return -1;

    f->data = NULL;
    if (size) {
        unsigned got = 0;
        f->data = (char *)kmalloc(size);
        if (!f->data) return -1;
        if (!fs_read_file_full(path, f->data, size, &got)) {
            kfree(f->data);
            f->data = NULL;
            return -1;
        }
        size = got;
    }

    sys_strcpy(f->path, path);
    f->flags = (int)flags;
    f->writable = writable;
    f->dirty = 0;
    f->size = size;
    f->pos = (writable && (flags & SYS_O_APPEND)) ? size : 0;
    f->pipe_id = 0;
    f->pipe_dir = 0;
    f->used = 1;
    return fd;
}

static int sys_pipe_create_fds(int fds[2])
{
    int rfd = -1, wfd = -1, i;
    int pipe_id;

    if (!fds)
        return -1;
    for (i = 3; i < SYS_MAX_FDS; i++) {
        if (!sys_files[i].used) {
            if (rfd < 0)
                rfd = i;
            else {
                wfd = i;
                break;
            }
        }
    }
    if (rfd < 0 || wfd < 0)
        return -1;
    pipe_id = ipc_pipe_create();
    if (pipe_id < 0)
        return -1;
    sys_memzero(&sys_files[rfd], sizeof(sys_files[rfd]));
    sys_memzero(&sys_files[wfd], sizeof(sys_files[wfd]));
    sys_files[rfd].used = 1;
    sys_files[rfd].pipe_id = pipe_id;
    sys_files[rfd].pipe_dir = 1;
    sys_files[wfd].used = 1;
    sys_files[wfd].pipe_id = pipe_id;
    sys_files[wfd].pipe_dir = 2;
    fds[0] = rfd;
    fds[1] = wfd;
    return 0;
}

static int sys_fd_read(int fd, void *buffer, uint32_t count)
{
    sys_file_t *f = sys_fd_get(fd);
    uint32_t n;

    if (!f || !buffer) return -1;
    if (f->pipe_dir == 1)
        return ipc_pipe_read(f->pipe_id, buffer, count);
    if (f->pipe_dir != 0) return -1;
    if (f->writable && !(f->flags & SYS_O_RDWR)) return -1;
    if (f->pos >= f->size) return 0;
    n = f->size - f->pos;
    if (n > count) n = count;
    sys_memcopy(buffer, f->data + f->pos, n);
    f->pos += n;
    return (int)n;
}

static int sys_fd_write(int fd, const void *buffer, uint32_t count)
{
    sys_file_t *f = sys_fd_get(fd);
    uint32_t new_size;

    if (!f || !buffer) return -1;
    if (f->pipe_dir == 2)
        return ipc_pipe_write(f->pipe_id, buffer, count);
    if (f->pipe_dir != 0) return -1;
    if (!f->writable) return -1;
    if (count == 0) return 0;
    if (f->flags & SYS_O_APPEND) f->pos = f->size;
    if (f->pos > 0xFFFFFFFFu - count) return -1;
    new_size = f->pos + count;
    if (new_size > SYS_FILE_MAX) return -1;

    if (!f->data) {
        f->data = (char *)kmalloc(new_size);
        if (!f->data) return -1;
    } else if (new_size > f->size) {
        char *grown = (char *)krealloc(f->data, new_size);
        if (!grown) return -1;
        f->data = grown;
    }

    if (f->pos > f->size)
        sys_memzero(f->data + f->size, f->pos - f->size);
    sys_memcopy(f->data + f->pos, buffer, count);
    f->pos = new_size;
    if (new_size > f->size) f->size = new_size;
    f->dirty = 1;
    return (int)count;
}

static int sys_fd_close(int fd)
{
    sys_file_t *f = sys_fd_get(fd);
    char dummy = 0;
    int ok = 1;

    if (!f) return (fd >= 0 && fd <= 2) ? 0 : -1;
    if (f->pipe_dir != 0) {
        int r = f->pipe_dir == 1 ? ipc_pipe_close_read(f->pipe_id)
                                 : ipc_pipe_close_write(f->pipe_id);
        sys_memzero(f, sizeof(*f));
        return r == 0 ? 0 : -1;
    }
    if (f->dirty)
        ok = fs_write_file_full(f->path, f->data ? f->data : &dummy, f->size);
    kfree(f->data);
    f->data = NULL;
    f->used = 0;
    f->size = 0;
    f->pos = 0;
    f->dirty = 0;
    f->pipe_id = 0;
    f->pipe_dir = 0;
    return ok ? 0 : -1;
}

static int sys_fd_seek(int fd, int32_t offset, uint32_t whence)
{
    sys_file_t *f = sys_fd_get(fd);
    int64_t base;

    if (!f || f->pipe_dir != 0) return -1;
    if (whence == SYS_SEEK_SET) base = 0;
    else if (whence == SYS_SEEK_CUR) base = f->pos;
    else if (whence == SYS_SEEK_END) base = f->size;
    else return -1;
    base += offset;
    if (base < 0 || base > 0x7FFFFFFF) return -1;
    f->pos = (uint32_t)base;
    return (int)f->pos;
}

/* --- POSIX compatibility syscalls (TODO 1.8.1) ----------------------- */

static uint32_t sys_mmap(const struct sys_mmap_args *args)
{
    sys_file_t *f = NULL;
    const void *src = 0;
    uint32_t src_size = 0;
    uint32_t addr = 0;
    int fd = -1;
    int is_anon;

    if (!args || args->length == 0)
        return 0;
    if (args->prot & ~(DELTA_PROT_READ | DELTA_PROT_WRITE |
                       DELTA_PROT_EXEC))
        return 0;
    if ((args->prot & (DELTA_PROT_READ | DELTA_PROT_WRITE)) == 0)
        return 0;
    if (args->flags & DELTA_MAP_SHARED)
        return 0;
    is_anon = (args->flags & DELTA_MAP_ANONYMOUS) != 0;
    if (!is_anon) {
        f = sys_fd_get(args->fd);
        if (!f || f->pipe_dir != 0)
            return 0;
        if (f->writable && !(f->flags & SYS_O_RDWR))
            return 0;
        if ((args->offset & (VM_PAGE_SIZE - 1u)) != 0)
            return 0;
        if (args->offset >= f->size)
            return 0;
        src = f->data;
        src_size = f->size;
        fd = args->fd;
    } else {
        fd = -1;
    }
    if (proc_user_mmap_current(src, src_size, args->offset, args->addr,
                               args->length, args->prot, args->flags,
                               &addr) != 0)
        return 0;
    (void)fd;
    return addr;
}

static int sys_ioctl(int fd, int request, void *arg)
{
    sys_file_t *f;

    if (fd >= 0 && fd <= 2) {
        if (request == DELTA_IOCTL_TIOCGWINSZ) {
            struct sys_winsize *ws = (struct sys_winsize *)arg;
            if (!ws)
                return -1;
            ws->ws_row = (uint16_t)vga_screen_rows();
            ws->ws_col = (uint16_t)vga_screen_cols();
            ws->ws_xpixel = 0;
            ws->ws_ypixel = 0;
            return 0;
        }
        return -1;
    }
    f = sys_fd_get(fd);
    if (f) {
        if (request == DELTA_IOCTL_FIONREAD) {
            int *out = (int *)arg;
            if (!out || f->pipe_dir != 0)
                return -1;
            *out = (int)(f->size > f->pos ? f->size - f->pos : 0);
            return 0;
        }
        return -1;
    }
    return devfs_device_ioctl(fd, request, arg);
}

/* Keyboard stdin for read(0): one call returns the bytes of the next key
 * event (an arrow key emits ESC [ X and any tail beyond count is kept in
 * pending for the next read). */
static char sys_stdin_pending[8];
static unsigned sys_stdin_pending_pos;
static unsigned sys_stdin_pending_len;

static int sys_stdin_read(char *dst, uint32_t count)
{
    uint32_t got = 0;
    char seq[8];
    unsigned n, i;

    if (!dst)
        return -1;
    if (count == 0)
        return 0;

    while (sys_stdin_pending_pos < sys_stdin_pending_len && got < count)
        dst[got++] = sys_stdin_pending[sys_stdin_pending_pos++];
    if (sys_stdin_pending_pos < sys_stdin_pending_len)
        return (int)got;
    sys_stdin_pending_pos = sys_stdin_pending_len = 0;
    if (got > 0)
        return (int)got;

    for (;;) {
        int key = keyboard_poll_key();
        if (key == 0)
            continue;
        n = keyinput_to_bytes(key, keyboard_key_mods(), seq);
        if (n == 0)
            continue;
        for (i = 0; i < n && got < count; i++)
            dst[got++] = seq[i];
        if (i < n) {
            unsigned j;
            for (j = 0; i + j < n; j++)
                sys_stdin_pending[j] = seq[i + j];
            sys_stdin_pending_pos = 0;
            sys_stdin_pending_len = n - i;
        }
        return (int)got;
    }
}

typedef struct {
    struct sys_dirent *entries;
    unsigned max_entries;
    unsigned count;
} sys_dir_ctx_t;

static void sys_read_dir_cb(const char *name, uint32_t size, int is_dir, void *ctx)
{
    sys_dir_ctx_t *c = (sys_dir_ctx_t *)ctx;
    struct sys_dirent *e;
    unsigned i = 0;

    if (!c || c->count >= c->max_entries) return;
    e = &c->entries[c->count];
    sys_memzero(e, sizeof(*e));
    while (name && name[i] && i + 1 < SYS_DIRENT_NAME) {
        e->name[i] = name[i];
        i++;
    }
    e->name[i] = '\0';
    e->size = size;
    e->is_dir = is_dir ? 1 : 0;
    c->count++;
}

void syscall_dispatch(struct syscall_regs *regs)
{
    uint64_t a1 = regs->ebx, a2 = regs->ecx, a3 = regs->edx;
    uint64_t a4 = regs->esi, a5 = regs->edi;
    uint64_t ret = (uint64_t)-1; /* -ENOSYS for unknown numbers */
    int cur_pid = proc_current_pid();
    int drv_id;

    usrdrv_poll();
    lcompat_poll();
    drv_id = proc_driver_id(cur_pid);
    if (drv_id > 0 && !usrdrv_syscall_allowed((int)regs->eax)) {
        usrdrv_sandbox_deny(drv_id);
        if (!syscall_redirect_esp) {
            regs->eax = (uint64_t)-1;
            ipc_signal_deliver(cur_pid);
        }
        return;
    }

    switch ((uint32_t)regs->eax) {
    case SYS_EXIT: {
        int is_user = proc_current_is_user();
        thread_mark_current_exit((int)a1);
        proc_exit_current((int)a1);
        if (is_user) {
            sched_exit_current(); /* switch away; never returns */
        }
        syscall_exit_requested = 1;
        ret = 0;
        break;
    }
    case SYS_PUT_CELL:
        vga_put_cell((int)a1, (int)a2, (char)a3,
                     (unsigned short)a4, (unsigned short)a5);
        ret = 0;
        break;
    case SYS_PUT_CELL_CP:
        vga_put_cell_cp((int)a1, (int)a2, (unsigned)a3,
                        (unsigned short)a4, (unsigned short)a5);
        ret = 0;
        break;
    case SYS_SCREEN_COLS:
        ret = vga_screen_cols();
        break;
    case SYS_SCREEN_ROWS:
        ret = vga_screen_rows();
        break;
    case SYS_POLL_KEY:
        ret = (uint32_t)keyboard_poll_key();
        break;
    case SYS_CLEAR_SCREEN:
        clear_screen();
        ret = 0;
        break;
    case SYS_CURSOR_VISIBILITY:
        vga_cursor_set_visibility((int)a1);
        ret = 0;
        break;
    case SYS_WRITE_STRING:
        print_string((const char *)(uintptr_t)a1, COLOR_DEFAULT, COLOR_DEFAULT);
        ret = 0;
        break;
    case SYS_WRITE_SERIAL:
        serial_write((const char *)(uintptr_t)a1);
        ret = 0;
        break;
    case SYS_BLOCK_READ:
        ret = block_read(a1, a2, (void *)(uintptr_t)a3) ? 1 : 0;
        break;
    case SYS_BLOCK_WRITE:
        ret = block_write(a1, a2, (const void *)(uintptr_t)a3) ? 1 : 0;
        break;
    case SYS_BLOCK_PRESENT:
        ret = block_present(a1) ? 1 : 0;
        break;
    case SYS_BLOCK_SECTOR_COUNT:
        ret = block_sector_count(a1);
        break;
    case SYS_BLOCK_MODEL:
        block_model(a1, (char *)(uintptr_t)a2, a3);
        ret = 0;
        break;
    case SYS_BLOCK_KIND:
        ret = (uint32_t)block_kind(a1);
        break;
    case SYS_BLOCK_NAME:
        block_name(a1, (char *)(uintptr_t)a2, a3);
        ret = 0;
        break;
    case SYS_BLOCK_PART_NAME:
        block_part_name(a1, a2, (char *)(uintptr_t)a3, a4);
        ret = 0;
        break;
    case SYS_FS_INVALIDATE:
        fs_invalidate_drive(a1);
        ret = 0;
        break;
    case SYS_GET_CUR_DRIVE:
        ret = fs_get_cur_drive();
        break;
    case SYS_DRIVE_FOR_LETTER:
        ret = (uint32_t)block_drive_for_letter((char)a1);
        break;
    case SYS_BLOCK_LETTER:
        ret = (uint32_t)(uint8_t)block_letter(a1);
        break;
    case SYS_FILE_READ: {
        unsigned len = 0;
        /* The fourth argument (*out_len) is passed in ESI (a4); the
         * dispatcher used to read EDI (a5), so every caller saw len=0
         * even when the bytes had been copied. */
        if (a4)
            *((unsigned *)(uintptr_t)a4) = 0;
        ret = fs_read_file_full((const char *)(uintptr_t)a1,
                                (void *)(uintptr_t)a2, a3, &len) ? 1 : 0;
        if (a4)
            *((unsigned *)(uintptr_t)a4) = len;
        break;
    }
    case SYS_FILE_WRITE:
        ret = fs_write_file_full((const char *)(uintptr_t)a1,
                                 (const void *)(uintptr_t)a2, a3) ? 1 : 0;
        break;
    case SYS_GET_MODS:
        /* Modifiers latched with the last SYS_POLL_KEY result, not the
         * live state: the key may already be released by now. */
        ret = keyboard_key_mods();
        break;
    case SYS_GET_ARGS: {
        const char *s = elf_get_prog_args();
        char *dst = (char *)(uintptr_t)a1;
        unsigned cap = a2, i = 0;
        if (dst && cap) {
            while (s[i] && i + 1 < cap) {
                dst[i] = s[i];
                ++i;
            }
            dst[i] = '\0';
        }
        ret = i;
        break;
    }
    case SYS_GET_TIME: {
        uint32_t epoch = 0;
        ret = sys_rtc_epoch(&epoch) ? epoch : 0;
        break;
    }
    case SYS_GET_DATETIME: {
        struct sys_datetime *out = (struct sys_datetime *)(uintptr_t)a1;
        rtc_datetime_t dt;
        if (!out || !rtc_read_datetime(&dt)) {
            ret = 0;
        } else {
            int32_t days = sys_days_from_civil((int)dt.year, dt.month, dt.day);
            out->year = dt.year;
            out->month = dt.month;
            out->day = dt.day;
            out->hour = dt.hour;
            out->minute = dt.minute;
            out->second = dt.second;
            out->weekday = (uint8_t)(((days + 4) % 7 + 7) % 7);
            ret = 1;
        }
        break;
    }
    case SYS_GETPID:
        ret = (uint32_t)proc_current_pid();
        break;
    case SYS_SLEEP:
        sys_sleep_ms(a1);
        ret = 0;
        break;
    case SYS_YIELD:
        sched_yield();
        ret = 0;
        break;
    case SYS_MEM_ALLOC:
        ret = (uint64_t)(uintptr_t)kmalloc((uint32_t)a1);
        break;
    case SYS_MEM_FREE:
        kfree((void *)(uintptr_t)a1);
        ret = 0;
        break;
    case SYS_MEM_REALLOC:
        ret = (uint64_t)(uintptr_t)krealloc((void *)(uintptr_t)a1, (uint32_t)a2);
        break;
    case SYS_OPEN:
        ret = (uint32_t)sys_fd_open((const char *)(uintptr_t)a1, a2);
        break;
    case SYS_READ:
        if (a1 == 0)
            ret = (uint32_t)sys_stdin_read((char *)(uintptr_t)a2, a3);
        else
            ret = (uint32_t)sys_fd_read((int)a1, (void *)(uintptr_t)a2, a3);
        break;
    case SYS_WRITE:
        if (a1 == 1 || a1 == 2) {
            const char *p = (const char *)(uintptr_t)a2;
            uint32_t n;
            for (n = 0; n < a3; ++n) {
                if (a1 == 1)
                    print_char(p[n], COLOR_DEFAULT, COLOR_DEFAULT);
                else
                    sys_serial_putc(p[n]);
            }
            ret = a3;
        } else {
            ret = (uint32_t)sys_fd_write((int)a1, (const void *)(uintptr_t)a2, a3);
        }
        break;
    case SYS_CLOSE:
        ret = (uint32_t)sys_fd_close((int)a1);
        break;
    case SYS_LSEEK:
        ret = (uint32_t)sys_fd_seek((int)a1, (int32_t)a2, a3);
        break;
    case SYS_STAT: {
        uint32_t size = 0;
        int is_dir = 0;
        ret = fs_stat_path((const char *)(uintptr_t)a1, &size, &is_dir) ? 1 : 0;
        if (ret) {
            if (a2) *((uint32_t *)(uintptr_t)a2) = size;
            if (a3) *((int *)(uintptr_t)a3) = is_dir;
        }
        break;
    }
    case SYS_UNLINK:
        ret = fs_unlink_path((const char *)(uintptr_t)a1) ? 1 : 0;
        break;
    case SYS_MKDIR:
        ret = fs_mkdir_path((const char *)(uintptr_t)a1) ? 1 : 0;
        break;
    case SYS_RENAME:
        ret = fs_rename_path((const char *)(uintptr_t)a1,
                             (const char *)(uintptr_t)a2) ? 1 : 0;
        break;
    case SYS_SET_CURSOR:
        vga_update_cursor((int)a1, (int)a2);
        ret = 0;
        break;
    case SYS_SCREEN_SAVE:
        vga_screen_save();
        ret = 0;
        break;
    case SYS_SCREEN_RESTORE:
        vga_screen_restore();
        ret = 0;
        break;
    case SYS_WAIT_KEY: {
        int k;
        do {
            k = keyboard_poll_key();
        } while (k == 0);
        ret = (uint32_t)k;
        break;
    }
    case SYS_READ_DIR: {
        sys_dir_ctx_t ctx;
        const char *path = (const char *)(uintptr_t)a1;
        if (!path || !a2 || a3 == 0) {
            ret = (uint32_t)-1;
            break;
        }
        ctx.entries = (struct sys_dirent *)(uintptr_t)a2;
        ctx.max_entries = a3;
        ctx.count = 0;
        ret = fs_list_dir(path, sys_read_dir_cb, &ctx) ? (uint32_t)ctx.count
                                                       : (uint32_t)-1;
        break;
    }
    case SYS_MOUSE_STATE: {
        struct sys_mouse_info *out = (struct sys_mouse_info *)(uintptr_t)a1;
        int mx = 0, my = 0;
        unsigned buttons = 0;
        if (!out) {
            ret = (uint32_t)-1;
            break;
        }
        mouse_get_state(&mx, &my, &buttons);
        out->x = mx;
        out->y = my;
        out->buttons = buttons;
        out->packets = mouse_packet_count();
        ret = 1;
        break;
    }
    case SYS_GET_CWD: {
        char *buf = (char *)(uintptr_t)a1;
        const char *cwd = fs_get_cur_dir();
        uint32_t cap = a2, i = 0;
        if (!buf || cap == 0) {
            ret = (uint32_t)-1;
            break;
        }
        while (cwd && cwd[i] && i + 1 < cap) {
            buf[i] = cwd[i];
            i++;
        }
        buf[i] = '\0';
        ret = i;
        break;
    }
    case SYS_GET_CWD_LOCATOR: {
        char *buf = (char *)(uintptr_t)a1;
        uint32_t cap = a2, i = 0;
        if (!buf || cap == 0) {
            ret = (uint32_t)-1;
            break;
        }
        fs_format_cur_locator(buf, cap);
        while (buf[i] && i + 1 < cap) i++;
        buf[i] = '\0';
        ret = i;
        break;
    }
    case SYS_GETPPID:
        ret = (uint32_t)proc_getppid(proc_current_pid());
        break;
    case SYS_SETPGID: {
        int caller = proc_current_pid();
        int pid = a1 ? (int)a1 : caller;
        int pgid = (int)a2;
        ret = proc_setpgid(caller, pid, pgid) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_GETPGID: {
        int pid = a1 ? (int)a1 : proc_current_pid();
        int pgid = proc_getpgid(pid);
        ret = pgid >= 0 ? (uint32_t)pgid : (uint32_t)-1;
        break;
    }
    case SYS_FORK:
        ret = (uint32_t)proc_user_fork_current(regs);
        break;
    case SYS_EXEC: {
        uint64_t cr3 = 0, frame = 0;
        const char *path = (const char *)(uintptr_t)a1;
        const process_t *p;
        if (proc_user_exec_current(path, fs_get_cur_drive(), &cr3, &frame) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        p = proc_find(proc_current_pid());
        syscall_redirect_cr3 = cr3;
        syscall_redirect_esp = frame;
        syscall_redirect_space = p ? p->vm : 0;
        ret = 0;
        break;
    }
    case SYS_WAIT: {
        int pid = proc_current_pid();
        int target = (int)a1;
        int status_out = 0;
        int r;
        for (;;) {
            r = proc_wait(pid, target, &status_out);
            if (r > 0) {
                if (a2)
                    *(int *)(uintptr_t)a2 = status_out;
                ret = (uint32_t)r;
                break;
            }
            if (r < 0) {
                ret = (uint32_t)-1;
                break;
            }
            sched_yield();
        }
        break;
    }
    case SYS_THREAD_CREATE:
        ret = (uint32_t)proc_user_thread_create(proc_current_pid(), a1, a2, a3);
        break;
    case SYS_THREAD_EXIT:
        thread_exit_current((int)a1); /* never returns */
        ret = 0;
        break;
    case SYS_THREAD_JOIN: {
        int status_out = 0;
        if (thread_user_join(proc_current_pid(), (int)a1, &status_out) != 0) {
            ret = (uint32_t)-1;
        } else {
            if (a2)
                *(int *)(uintptr_t)a2 = status_out;
            ret = 0;
        }
        break;
    }
    case SYS_THREAD_SELF:
        ret = (uint32_t)thread_current_tid();
        break;
    case SYS_THREAD_DETACH:
        ret = thread_user_detach(proc_current_pid(), (int)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_TLS_GET: {
        uint32_t value = 0;
        ret = thread_tls_get_current((int)a1, &value) == 0
                  ? value : (uint32_t)-1;
        break;
    }
    case SYS_TLS_SET:
        ret = thread_tls_set_current((int)a1, a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_CREATE:
        ret = (uint32_t)thread_mutex_create();
        break;
    case SYS_MUTEX_LOCK:
        ret = thread_mutex_lock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_TRYLOCK:
        ret = thread_mutex_trylock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_UNLOCK:
        ret = thread_mutex_unlock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_DESTROY:
        ret = thread_mutex_destroy_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_CREATE:
        ret = (uint32_t)thread_sem_create((int)a1);
        break;
    case SYS_SEM_WAIT:
        ret = thread_sem_wait_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_TRYWAIT:
        ret = thread_sem_trywait_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_POST:
        ret = thread_sem_post_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_DESTROY:
        ret = thread_sem_destroy_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_PIPE: {
        int fds[2];
        if (!a1) {
            ret = (uint32_t)-1;
            break;
        }
        if (sys_pipe_create_fds(fds) != 0) {
            ret = (uint32_t)-1;
        } else {
            int *out = (int *)(uintptr_t)a1;
            out[0] = fds[0];
            out[1] = fds[1];
            ret = 0;
        }
        break;
    }
    case SYS_SIGNAL:
        ret = ipc_signal_set(proc_current_pid(), (int)a1, a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_KILL: {
        int target = a1 ? (int)a1 : proc_current_pid();
        if (!proc_find(target))
            ret = (uint32_t)-1;
        else
            ret = ipc_signal_send(target, (int)a2) == 0
                      ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_SHM_CREATE:
        ret = (uint32_t)ipc_shm_create(a1, a2);
        break;
    case SYS_SHM_ATTACH: {
        int id = (int)a1;
        int pid = proc_current_pid();
        uint32_t size = 0, pages = 0, virt = 0;
        uint64_t phys[IPC_SHM_MAX_PAGES];
        if (ipc_shm_get_info(id, &size, &pages, phys) != 0 ||
            pages == 0 || pages > IPC_SHM_MAX_PAGES ||
            proc_user_map_shared(pid, phys, pages, &virt) != 0) {
            ret = (uint32_t)-1;
        } else if (ipc_shm_add_attach(id, pid, virt) != 0) {
            (void)proc_user_unmap_shared(pid, virt, pages);
            ret = (uint32_t)-1;
        } else {
            ret = virt;
        }
        break;
    }
    case SYS_SHM_DETACH: {
        int pid = proc_current_pid();
        int id = 0;
        uint32_t pages = 0;
        if (ipc_shm_find_attach(pid, a1, &id, &pages) != 0 ||
            proc_user_unmap_shared(pid, a1, pages) != 0) {
            ret = (uint32_t)-1;
        } else {
            (void)ipc_shm_remove_attach(pid, a1, 0, 0);
            ret = 0;
        }
        break;
    }
    case SYS_SHM_DESTROY:
        ret = ipc_shm_destroy((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MQ_CREATE:
        ret = (uint32_t)ipc_mq_create(a1, proc_current_pid());
        break;
    case SYS_MQ_SEND:
        ret = ipc_mq_send((int)a1, a2, (const void *)(uintptr_t)a3, a4) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_MQ_RECV: {
        ipc_msg_t msg;
        uint32_t cap = a4;
        if (ipc_mq_recv((int)a1, a2, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a3 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                sys_memcopy((void *)(uintptr_t)a3, msg.data, n);
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_MQ_DESTROY:
        ret = ipc_mq_destroy((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_GET_CURSOR: {
        int cx = 0, cy = 0;
        vga_get_cursor(&cx, &cy);
        ret = ((uint32_t)(uint16_t)cx) |
              ((uint32_t)(uint16_t)cy << 16);
        break;
    }
    case SYS_SHELL_INIT:
        shell_boot();
        ret = 0;
        break;
    case SYS_SHELL_CMD:
        shell_run_command((const char *)(uintptr_t)a1);
        ret = 0;
        break;
    case SYS_SHELL_INFO:
        ret = shell_info_execute((const char *)(uintptr_t)a1) ? 1u : 0u;
        break;
    case SYS_UI_POLL:
        mouse_poll();
        status_poll();
        ret = (uint32_t)mouse_take_wheel();
        break;
    case SYS_SCROLL:
        ret = (uint32_t)vga_scrollback((int)a1);
        break;
    case SYS_DELTA_STAT: {
        const char *path = (const char *)(uintptr_t)a1;
        object_info_t *out = (object_info_t *)(uintptr_t)a2;
        if (!path || !out)
            ret = (uint32_t)-1;
        else
            ret = vfs_stat(path, out) ? 1u : 0u;
        break;
    }
    case SYS_DELTA_GET_TYPE:
        ret = (uint32_t)vfs_get_type((const char *)(uintptr_t)a1);
        break;
    case SYS_DELTA_DEVICE_OPEN:
        ret = (uint32_t)devfs_device_open((const char *)(uintptr_t)a1,
                                          (int)a2);
        break;
    case SYS_DELTA_DEVICE_READ:
        ret = (uint32_t)devfs_device_read((int)a1, (void *)(uintptr_t)a2, a3);
        break;
    case SYS_DELTA_DEVICE_WRITE:
        ret = (uint32_t)devfs_device_write((int)a1,
                                           (const void *)(uintptr_t)a2, a3);
        break;
    case SYS_DELTA_DEVICE_IOCTL:
        ret = (uint32_t)devfs_device_ioctl((int)a1, (int)a2,
                                           (void *)(uintptr_t)a3);
        break;
    case SYS_DELTA_DEVICE_CLOSE:
        ret = (uint32_t)devfs_device_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_OPEN:
        ret = (uint32_t)devfs_blockdev_open((const char *)(uintptr_t)a1);
        break;
    case SYS_DELTA_BLOCKDEV_READ: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        ret = (uint32_t)devfs_blockdev_read((int)a1,
                                            (void *)(uintptr_t)a2, a3, off);
        break;
    }
    case SYS_DELTA_BLOCKDEV_WRITE: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        ret = (uint32_t)devfs_blockdev_write((int)a1,
                                             (const void *)(uintptr_t)a2,
                                             a3, off);
        break;
    }
    case SYS_DELTA_BLOCKDEV_FLUSH:
        ret = (uint32_t)devfs_blockdev_flush((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_CLOSE:
        ret = (uint32_t)devfs_blockdev_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_INFO:
        ret = (uint32_t)devfs_blockdev_info((int)a1,
                                            (blockdev_info_t *)(uintptr_t)a2);
        break;
    case SYS_MMAP:
        ret = sys_mmap((const struct sys_mmap_args *)(uintptr_t)a1);
        break;
    case SYS_MUNMAP:
        ret = proc_user_munmap_current(a1, a2) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_IOCTL:
        ret = (uint32_t)sys_ioctl((int)a1, (int)a2,
                                  (void *)(uintptr_t)a3);
        break;
    case SYS_DELTA_SPAWN:
        ret = (uint32_t)proc_spawn_elf_from(proc_current_pid(),
                                            (const char *)(uintptr_t)a1, a2);
        break;
    case SYS_DELTA_IPC_SEND: {
        int dst = (int)a1;
        if (!proc_find(dst)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = ipc_mail_send(dst, a2, (const void *)(uintptr_t)a3, a4) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_IPC_RECV: {
        ipc_msg_t msg;
        uint32_t cap = a3;
        if (ipc_mail_recv(proc_current_pid(), a1, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a2 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                sys_memcopy((void *)(uintptr_t)a2, msg.data, n);
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_DELTA_CREATE_FILE: {
        const char *path = (const char *)(uintptr_t)a1;
        uint32_t size = 0;
        int is_dir = 0;
        char dummy = 0;
        if (!path || fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_write_file_full(path, &dummy, 0) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DIRECTORY: {
        const char *path = (const char *)(uintptr_t)a1;
        uint32_t size = 0;
        int is_dir = 0;
        if (!path || fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_mkdir_path(path) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DEVICE:
        ret = devfs_create_device((const char *)(uintptr_t)a1, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DELTA_CREATE_BLOCKDEV:
        ret = devfs_create_blockdev((const char *)(uintptr_t)a1, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DELTA_DRIVER_LOAD:
        ret = (uint32_t)driver_load((const char *)(uintptr_t)a1);
        break;
    case SYS_DELTA_DRIVER_UNLOAD:
        ret = driver_unload((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_BSOD:
        bsod_fatal(a1, 0, 0, 0);
        ret = 0;
        break;
    case SYS_SELFTEST:
        ret = (uint32_t)selftest_run(a1);
        break;
    case SYS_SET_PROG_ARGS:
        elf_set_prog_args((const char *)(uintptr_t)a1);
        ret = 0;
        break;
    case SYS_USERDRV_REGISTER:
        ret = (uint32_t)usrdrv_register((const char *)(uintptr_t)a1,
                                        (const char *)(uintptr_t)a2,
                                        (const char *)(uintptr_t)a3,
                                        (unsigned)a4, (unsigned)a5);
        break;
    case SYS_USERDRV_LOAD:
        ret = (uint32_t)usrdrv_load((const char *)(uintptr_t)a1,
                                    (unsigned)a2);
        break;
    case SYS_USERDRV_UNLOAD:
        ret = usrdrv_unload((const char *)(uintptr_t)a1) == 0 ? 0u
                                                             : (uint32_t)-1;
        break;
    case SYS_USERDRV_INFO:
        ret = (uint32_t)usrdrv_info(
            (const char *)(uintptr_t)a1,
            (struct sys_userdrv_info *)(uintptr_t)a2);
        break;
    case SYS_LXMOD_REGISTER:
        ret = (uint32_t)lcompat_register_module(
            (const struct sys_lxmod_desc *)(uintptr_t)a1);
        break;
    case SYS_LXMOD_LOAD:
        ret = lcompat_load_module((const char *)(uintptr_t)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_LXMOD_UNLOAD:
        ret = lcompat_unload_module((const char *)(uintptr_t)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_LXMOD_INFO:
        ret = (uint32_t)lcompat_module_info(
            (const char *)(uintptr_t)a1,
            (struct sys_lxmod_info *)(uintptr_t)a2);
        break;
    case SYS_DRV_PCI_FIND:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_drv_pci_find((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_PCI_FIND_CLASS:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_drv_pci_find_class((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_PKG_COUNT:
        ret = (uint32_t)driverpkg_count();
        break;
    case SYS_DRV_PKG_INFO: {
        struct sys_drv_pkg_info *out =
            (struct sys_drv_pkg_info *)(uintptr_t)a2;
        driverpkg_info_t info;
        if (!out || !driverpkg_info_at((unsigned)a1, &info)) {
            ret = 0;
            break;
        }
        sys_memzero(out, sizeof(*out));
        {
            unsigned k = 0;
            while (info.name[k] && k + 1u < sizeof(out->name)) {
                out->name[k] = info.name[k]; k++;
            }
            out->name[k] = '\0';
            k = 0;
            while (info.version[k] && k + 1u < sizeof(out->version)) {
                out->version[k] = info.version[k]; k++;
            }
            out->version[k] = '\0';
            k = 0;
            while (info.path[k] && k + 1u < sizeof(out->path)) {
                out->path[k] = info.path[k]; k++;
            }
            out->path[k] = '\0';
            k = 0;
            while (info.binary[k] && k + 1u < sizeof(out->binary)) {
                out->binary[k] = info.binary[k]; k++;
            }
            out->binary[k] = '\0';
        }
        out->driver_type = info.driver_type;
        out->max_restarts = info.max_restarts;
        out->has_conf = info.has_conf;
        out->state = info.state;
        out->pid = info.pid;
        ret = 1;
        break;
    }
    case SYS_DRV_PKG_LOAD:
        ret = driverpkg_load_by_name((const char *)(uintptr_t)a1,
                                     (int)(a2 & 1u)) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_PKG_UNLOAD:
        ret = driverpkg_unload_by_name((const char *)(uintptr_t)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_HW_MATCH:
        ret = (uint32_t)sys_hw_match((const char *)(uintptr_t)a1);
        break;
    case SYS_DRV_PCI_READ:
        if (drv_id <= 0 || !sys_drv_pci_valid((unsigned)a1, (unsigned)a2)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)pci_config_read32(((unsigned)a1 >> 16) & 0xFFu,
                                          ((unsigned)a1 >> 8) & 0x1Fu,
                                          (unsigned)a1 & 0x07u,
                                          (unsigned)a2);
        break;
    case SYS_DRV_PCI_WRITE:
        if (drv_id <= 0 || !sys_drv_pci_valid((unsigned)a1, (unsigned)a2)) {
            ret = (uint32_t)-1;
            break;
        }
        pci_config_write32(((unsigned)a1 >> 16) & 0xFFu,
                           ((unsigned)a1 >> 8) & 0x1Fu,
                           (unsigned)a1 & 0x07u, (unsigned)a2, (uint32_t)a3);
        ret = 0;
        break;
    case SYS_DRV_IO_READ:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = sys_drv_io_read((unsigned)a1, (unsigned)a2);
        break;
    case SYS_DRV_IO_WRITE:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = sys_drv_io_write((unsigned)a1, (unsigned)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRV_MMIO_MAP: {
        uint64_t phys;
        uint32_t virt = 0;
        if (drv_id <= 0) {
            ret = 0;
            break;
        }
        phys = (uint64_t)(uint32_t)a1 | ((uint64_t)(uint32_t)a2 << 32);
        ret = proc_user_map_phys_current(phys, (uint32_t)a3, &virt) == 0
                  ? virt : 0u;
        break;
    }
    case SYS_DRV_DMA_ALLOC: {
        uint32_t virt = 0;
        uint64_t phys = 0;
        if (drv_id <= 0 || !a2) {
            ret = 0;
            break;
        }
        if (proc_user_dma_alloc_current((uint32_t)a1, &virt, &phys) != 0 ||
            phys > 0xFFFFFFFFULL) {
            ret = 0;
            break;
        }
        *(uint32_t *)(uintptr_t)a2 = (uint32_t)phys;
        ret = virt;
        break;
    }
    case SYS_DRV_FB_GET: {
        struct sys_drv_fb_info *out = (struct sys_drv_fb_info *)(uintptr_t)a1;
        boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
        if (drv_id <= 0 || !out) {
            ret = 0;
            break;
        }
        sys_memzero(out, sizeof(*out));
        if (bi->magic == BOOTINFO_MAGIC && bi->fb.width != 0 &&
            bi->fb.height != 0 && bi->fb.pitch != 0 &&
            (bi->fb.addr != 0 || bi->fb_addr_hi != 0)) {
            out->addr_lo = bi->fb.addr;
            out->addr_hi = bi->fb_addr_hi;
            out->pitch = bi->fb.pitch;
            out->width = bi->fb.width;
            out->height = bi->fb.height;
            out->bpp = bi->fb.bpp;
            out->format = bi->fb_format;
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    case SYS_DRV_FB_SET: {
        const struct sys_drv_fb_info *in =
            (const struct sys_drv_fb_info *)(uintptr_t)a1;
        boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
        uint64_t addr;
        if (drv_id <= 0 || !in || in->width < 320u || in->width > 4096u ||
            in->height < 200u || in->height > 2160u ||
            (in->bpp != 8u && in->bpp != 32u) || in->pitch == 0 ||
            in->pitch < in->width * (in->bpp / 8u) ||
            in->format > 1u ||
            (in->addr_lo == 0 && in->addr_hi == 0)) {
            ret = (uint32_t)-1;
            break;
        }
        addr = (uint64_t)in->addr_lo | ((uint64_t)in->addr_hi << 32);
        if (addr == 0) {
            ret = (uint32_t)-1;
            break;
        }
        vga_init_framebuffer(addr, in->pitch, in->width, in->height,
                             in->bpp, in->format);
        if (bi->magic == BOOTINFO_MAGIC) {
            bi->fb.addr = in->addr_lo;
            bi->fb_addr_hi = in->addr_hi;
            bi->fb.pitch = in->pitch;
            bi->fb.width = in->width;
            bi->fb.height = in->height;
            bi->fb.bpp = in->bpp;
            bi->fb_format = in->format;
        }
        ret = 0;
        break;
    }
    case SYS_DRV_USB_CLAIM:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        usb_claim_external();
        ret = 0;
        break;
    case SYS_DRV_USB_DEVICE_ADD:
        if (drv_id <= 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usb_external_add_device(
            (unsigned)a1,
            (unsigned)((a2 >> 16) & 0xFFFFu),
            (unsigned)(a2 & 0xFFFFu),
            (unsigned)((a3 >> 16) & 0xFFu),
            (unsigned)((a3 >> 8) & 0xFFu),
            (unsigned)(a3 & 0xFFu));
        break;
    case SYS_DRV_USB_KEY_EVENT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        keyboard_inject_key((int)a1, (unsigned)a2);
        usb_external_note_key();
        ret = 0;
        break;
    case SYS_DRV_USB_REPORT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        usb_external_note_report();
        ret = 0;
        break;
    case SYS_GET_UPTIME_MS:
        ret = (uint64_t)timer_get_ticks();
        break;
    case SYS_DRM_INFO:
        ret = (uint32_t)drm_kms_info((uint32_t)a1,
                                     (struct sys_drm_info *)(uintptr_t)a2);
        break;
    case SYS_DRM_MODE_GET:
        ret = (uint32_t)drm_kms_mode_get((uint32_t)a1, (uint32_t)a2,
                                         (struct sys_drm_mode *)(uintptr_t)a3);
        break;
    case SYS_DRM_SET_MODE:
        ret = drm_kms_set_mode((uint32_t)a1,
                               (const struct sys_drm_mode_req *)(uintptr_t)a2)
                  == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FB_CREATE: {
        uint32_t id = 0;
        ret = drm_kms_fb_create((uint32_t)a1,
                                (const struct sys_drm_fb_req *)(uintptr_t)a2,
                                &id) == 0 ? id : (uint32_t)-1;
        break;
    }
    case SYS_DRM_FB_DESTROY:
        ret = drm_kms_fb_destroy((uint32_t)a1, (uint32_t)a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FB_INFO:
        ret = (uint32_t)drm_kms_fb_info((uint32_t)a1, (uint32_t)a2,
                                        (struct sys_drm_fb_info *)(uintptr_t)a3);
        break;
    case SYS_DRM_FB_MAP: {
        uint32_t virt = 0;
        ret = drm_kms_fb_map((uint32_t)a1, (uint32_t)a2, &virt) == 0
                  ? virt : 0u;
        break;
    }
    case SYS_DRM_FB_UNMAP:
        ret = drm_kms_fb_unmap((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FLIP:
        ret = drm_kms_flip((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    default:
        break;
    }
    if (!syscall_redirect_esp) {
        regs->eax = ret;
        ipc_signal_deliver(proc_current_pid());
    }
}
