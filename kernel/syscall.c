/* kernel/syscall.c — int 0x80 system calls for user ELF programs.
 *
 * Пользовательские ELF работают в ring3 (CS=0x3B/SS=0x43) со своим
 * адресным пространством (PDE index 1); int 0x80 имеет DPL3 и приходит
 * на kernel-стек текущей задачи через TSS.RSP0. Указатели проверяются
 * copy_from_user/copy_to_user и is_user_ptr_* в пределах пользовательской
 * области. Перед диспетчеризацией проверяются usrdrv-allowlist для
 * процессов-драйверов и логическая матрица ringpolicy по классу процесса.
 *
 * SYS_EXIT завершает процесс и переключает задачу прочь; SYS_EXEC
 * подменяет адресное пространство и начальный кадр и перенаправляет
 * возврат syscall_entry на новый кадр.
 */
#include "syscall.h"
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
#include "ringpolicy.h"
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
#include "drivers/acpi/acpi.h"
#include "drm.h"
#include "drm_wm.h"
#include "drm_lease.h"
#include "drm_fence.h"
#include "driver_event.h"
#include "input.h"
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

static int sys_hw_fs_match(const char *spec, int kind)
{
    if (spec[0] == 'e' && spec[1] == 'x' && spec[2] == 'f' &&
        spec[3] == 'a' && spec[4] == 't' && spec[5] == '\0')
        return kind == FSK_EXFAT;
    if (spec[0] == 'n' && spec[1] == 't' && spec[2] == 'f' &&
        spec[3] == 's' && spec[4] == '\0')
        return kind == FSK_NTFS;
    if (spec[0] == 'e' && spec[1] == 'x' && spec[2] == 't' &&
        spec[3] == '\0')
        return kind == FSK_EXT2 || kind == FSK_EXT3 || kind == FSK_EXT4;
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
    if (buf[0] == 'u' && buf[1] == 's' && buf[2] == 'b' &&
        buf[3] == '-' && buf[4] == 'c' && buf[5] == 'l' &&
        buf[6] == 'a' && buf[7] == 's' && buf[8] == 's' &&
        buf[9] == ':') {
        unsigned cls = 0;
        p = buf + 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
            p += 2;
        if (sys_hw_parse_hex(&p, '\0', &cls) != 0 || cls > 0xFFu)
            return -1;
        return usb_external_has_class(cls) ? 1 : 0;
    }
    if (buf[0] == 'a' && buf[1] == 'c' && buf[2] == 'p' &&
        buf[3] == 'i' && buf[4] == '\0') {
        return acpi_available() ? 1 : 0;
    }
    if (buf[0] == 'c' && buf[1] == 'd' && buf[2] == 'r' &&
        buf[3] == 'o' && buf[4] == 'm' && buf[5] == '\0') {
        unsigned d;
        for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
            if (block_present(d) && block_kind(d) == BLOCK_KIND_ATAPI)
                return 1;
        }
        return 0;
    }
    if (buf[0] == 'f' && buf[1] == 's' && buf[2] == ':') {
        unsigned d;
        for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
            part_table_t table;
            unsigned i;
            if (!block_present(d)) continue;
            if (!part_read_table(d, &table)) continue;
            if (table.whole_disk_fs &&
                sys_hw_fs_match(buf + 3, part_probe_fs(d, 0)))
                return 1;
            for (i = 0; i < table.count; ++i) {
                if (sys_hw_fs_match(buf + 3,
                        part_probe_fs(d, table.parts[i].start)))
                    return 1;
            }
        }
        return 0;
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

#define SYS_USER_RANGE_END ((uint64_t)ELF_CTX_PAGE + VM_PAGE_SIZE)

static void sys_serial_putc(char c);

static __attribute__((noinline)) vm_space_t *sys_user_space(void)
{
    int pid = proc_current_pid();
    const process_t *p = proc_find(pid);

    if (!p || !p->is_user || !p->vm)
        return 0;
    return (vm_space_t *)p->vm;
}

static __attribute__((noinline)) int sys_user_page_ok(vm_space_t *space, uintptr_t page, int write)
{
    uint64_t phys = 0;
    uint32_t flags = 0;

    if (!vm_translate(space, page, &phys, &flags))
        return 0;
    if (!(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER))
        return 0;
    if (write && !(flags & VM_PAGE_WRITABLE)) {
        if (!(flags & VM_PAGE_COW))
            return 0;
        if (vm_cow_resolve(space, page) != VM_OK)
            return 0;
    }
    return 1;
}

static __attribute__((noinline)) int sys_user_range_valid(uintptr_t addr, uint64_t size, int write)
{
    uint64_t end;
    vm_space_t *space;

    if (addr < ELF_PROG_BASE || addr >= SYS_USER_RANGE_END)
        return 0;
    if (size > SYS_USER_RANGE_END - addr)
        return 0;
    if (size == 0)
        return 1;
    space = sys_user_space();
    if (!space)
        return 0;
    end = (uint64_t)addr + size;
    for (uint64_t page = (uint64_t)addr & ~(VM_PAGE_SIZE - 1u);
         page < end; page += VM_PAGE_SIZE) {
        if (!sys_user_page_ok(space, (uintptr_t)page, write))
            return 0;
    }
    return 1;
}

static __attribute__((noinline)) int is_user_ptr_valid(const void *ptr, uint32_t size)
{
    return sys_user_range_valid((uintptr_t)ptr, size, 0);
}

static __attribute__((noinline)) int is_user_ptr_writable(const void *ptr, uint32_t size)
{
    return sys_user_range_valid((uintptr_t)ptr, size, 1);
}

static __attribute__((noinline)) int copy_from_user(void *dst, uintptr_t src, uint32_t len)
{
    vm_space_t *space;
    uint32_t off = 0;

    if (len == 0)
        return 0;
    if (!dst || !sys_user_range_valid(src, len, 0))
        return -1;
    space = sys_user_space();
    if (!space)
        return -1;
    while (off < len) {
        uint64_t phys = 0;
        uint32_t flags = 0, chunk;
        uintptr_t va = src + off;
        if (!vm_translate(space, va, &phys, &flags))
            return -1;
        chunk = (uint32_t)(VM_PAGE_SIZE - (va & (VM_PAGE_SIZE - 1u)));
        if (chunk > len - off)
            chunk = len - off;
        for (uint32_t i = 0; i < chunk; i++)
            ((uint8_t *)dst)[off + i] =
                ((const uint8_t *)(uintptr_t)phys)[i];
        off += chunk;
    }
    return 0;
}

static __attribute__((noinline)) int copy_to_user(uintptr_t dst, const void *src, uint32_t len)
{
    uint32_t off = 0;

    if (len == 0)
        return 0;
    if (!src || !sys_user_range_valid(dst, len, 1))
        return -1;
    while (off < len) {
        vm_space_t *space = sys_user_space();
        uint64_t phys = 0;
        uint32_t flags = 0, chunk;
        uintptr_t va = dst + off;
        if (!space || !vm_translate(space, va, &phys, &flags))
            return -1;
        chunk = (uint32_t)(VM_PAGE_SIZE - (va & (VM_PAGE_SIZE - 1u)));
        if (chunk > len - off)
            chunk = len - off;
        for (uint32_t i = 0; i < chunk; i++)
            ((uint8_t *)(uintptr_t)phys)[i] =
                ((const uint8_t *)src)[off + i];
        off += chunk;
    }
    return 0;
}

static __attribute__((noinline)) int copy_user_string(char *dst, uint32_t cap, uintptr_t src)
{
    vm_space_t *space;
    uint32_t i = 0;

    if (!dst || cap == 0)
        return -1;
    space = sys_user_space();
    if (!space)
        return -1;
    while (i + 1u < cap) {
        uintptr_t va = src + i;
        uint64_t phys = 0;
        uint32_t flags = 0;
        char c;
        if (va < ELF_PROG_BASE || va >= SYS_USER_RANGE_END)
            return -1;
        if (!vm_translate(space, va, &phys, &flags) ||
            !(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER))
            return -1;
        c = *(const char *)(uintptr_t)phys;
        dst[i++] = c;
        if (c == '\0')
            return (int)(i - 1u);
    }
    dst[cap - 1u] = '\0';
    return -1;
}

static __attribute__((noinline)) int user_write_string(uintptr_t addr, int serial)
{
    vm_space_t *space = sys_user_space();

    if (!space)
        return -1;
    for (uint32_t i = 0; i < 0x100000u; i++) {
        uintptr_t va = addr + i;
        uint64_t phys = 0;
        uint32_t flags = 0;
        char c;
        if (va < ELF_PROG_BASE || va >= SYS_USER_RANGE_END)
            return -1;
        if (!vm_translate(space, va, &phys, &flags) ||
            !(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER))
            return -1;
        c = *(const char *)(uintptr_t)phys;
        if (c == '\0')
            return 0;
        if (serial || vga_fallback_com1())
            sys_serial_putc(c);
        else
            print_char(c, COLOR_DEFAULT, COLOR_DEFAULT);
    }
    return -1;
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
    if (copy_to_user((uintptr_t)buffer, f->data + f->pos, n) != 0)
        return -1;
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
    if (copy_from_user(f->data + f->pos, (uintptr_t)buffer, count) != 0)
        return -1;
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
            struct sys_winsize ws;
            if (!arg ||
                !is_user_ptr_writable(arg, sizeof(ws)))
                return -1;
            ws.ws_row = (uint16_t)vga_screen_rows();
            ws.ws_col = (uint16_t)vga_screen_cols();
            ws.ws_xpixel = 0;
            ws.ws_ypixel = 0;
            return copy_to_user((uintptr_t)arg, &ws, sizeof(ws)) == 0 ? 0 : -1;
        }
        return -1;
    }
    f = sys_fd_get(fd);
    if (f) {
        if (request == DELTA_IOCTL_FIONREAD) {
            int value;
            if (!arg || f->pipe_dir != 0 ||
                !is_user_ptr_writable(arg, sizeof(value)))
                return -1;
            value = (int)(f->size > f->pos ? f->size - f->pos : 0);
            return copy_to_user((uintptr_t)arg, &value, sizeof(value)) == 0
                       ? 0 : -1;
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
    uintptr_t entries;
    unsigned max_entries;
    unsigned count;
    int error;
} sys_dir_ctx_t;

static void sys_read_dir_cb(const char *name, uint32_t size, int is_dir, void *ctx)
{
    sys_dir_ctx_t *c = (sys_dir_ctx_t *)ctx;
    struct sys_dirent e;
    unsigned i = 0;

    if (!c || c->error || c->count >= c->max_entries) return;
    sys_memzero(&e, sizeof(e));
    while (name && name[i] && i + 1 < SYS_DIRENT_NAME) {
        e.name[i] = name[i];
        i++;
    }
    e.name[i] = '\0';
    e.size = size;
    e.is_dir = is_dir ? 1 : 0;
    if (copy_to_user(c->entries + (uintptr_t)c->count * sizeof(e),
                     &e, sizeof(e)) != 0) {
        c->error = 1;
        return;
    }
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
    {
        const uint64_t *raw = (const uint64_t *)(const void *)regs;
        int cpl = regs ? (int)(raw[17] & 3u) : 0;
        int caller_ring = cpl == 0
            ? RING_CLASS_KERNEL
            : (proc_current_is_user() ? proc_ring(cur_pid) : RING_CLASS_USER);
        int denied = 0;

        if (drv_id > 0 && !usrdrv_syscall_allowed((int)regs->eax)) {
            usrdrv_sandbox_deny(drv_id);
            denied = 1;
        } else if (!ringpolicy_allows_syscall(caller_ring, drv_id,
                                              (uint32_t)regs->eax)) {
            denied = 1;
        }
        if (denied) {
            if (!syscall_redirect_esp) {
                regs->eax = (uint64_t)-1;
                ipc_signal_deliver(cur_pid);
            }
            return;
        }
    }

    switch ((uint32_t)regs->eax) {
    case SYS_EXIT: {
        const uint64_t *raw = (const uint64_t *)(const void *)regs;
        int cpl = regs ? (int)(raw[17] & 3u) : 0;
        int is_user = proc_current_is_user() || cpl == 3;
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
        ret = user_write_string((uintptr_t)a1, 0) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_WRITE_SERIAL:
        ret = user_write_string((uintptr_t)a1, 1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_BLOCK_READ: {
        uint8_t tmp[512];
        if (!block_read(a1, a2, tmp)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, tmp, sizeof(tmp)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_BLOCK_WRITE: {
        uint8_t tmp[512];
        if (copy_from_user(tmp, (uintptr_t)a3, sizeof(tmp)) != 0) {
            ret = 0;
            break;
        }
        ret = block_write(a1, a2, tmp) ? 1 : 0;
        break;
    }
    case SYS_BLOCK_PRESENT:
        ret = block_present(a1) ? 1 : 0;
        break;
    case SYS_BLOCK_SECTOR_COUNT:
        ret = block_sector_count(a1);
        break;
    case SYS_BLOCK_MODEL: {
        char tmp[128];
        uint32_t cap = a3 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a3;
        uint32_t n;
        block_model(a1, tmp, cap);
        n = sys_strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a2, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
    case SYS_BLOCK_KIND:
        ret = (uint32_t)block_kind(a1);
        break;
    case SYS_BLOCK_NAME: {
        char tmp[128];
        uint32_t cap = a3 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a3;
        uint32_t n;
        block_name(a1, tmp, cap);
        n = sys_strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a2, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
    case SYS_BLOCK_PART_NAME: {
        char tmp[128];
        uint32_t cap = a4 > sizeof(tmp) ? (uint32_t)sizeof(tmp) : (uint32_t)a4;
        uint32_t n;
        block_part_name(a1, a2, tmp, cap);
        n = sys_strlen(tmp) + 1u;
        if (n > cap) n = cap;
        if (cap && copy_to_user((uintptr_t)a3, tmp, n) != 0)
            ret = (uint32_t)-1;
        else
            ret = 0;
        break;
    }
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
        uint32_t cap = (uint32_t)a3;
        char path[FS_PATH_CAP];
        if (a4 && !is_user_ptr_writable((void *)(uintptr_t)a4, sizeof(unsigned))) {
            ret = 0;
            break;
        }
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            a3 > 0xFFFFFFFFu || !a2 || cap == 0 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, cap)) {
            if (a4) {
                unsigned zero = 0;
                (void)copy_to_user((uintptr_t)a4, &zero, sizeof(zero));
            }
            ret = 0;
            break;
        }
        ret = fs_read_file_full(path, (void *)(uintptr_t)a2, cap, &len) ? 1 : 0;
        if (a4 && copy_to_user((uintptr_t)a4, &len, sizeof(len)) != 0)
            ret = 0;
        break;
    }
    case SYS_FILE_WRITE: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            a3 > 0xFFFFFFFFu ||
            (a3 && !is_user_ptr_valid((const void *)(uintptr_t)a2, (uint32_t)a3))) {
            ret = 0;
            break;
        }
        ret = fs_write_file_full(path, (const void *)(uintptr_t)a2,
                                 (uint32_t)a3) ? 1 : 0;
        break;
    }
    case SYS_GET_MODS:
        /* Modifiers latched with the last SYS_POLL_KEY result, not the
         * live state: the key may already be released by now. */
        ret = keyboard_key_mods();
        break;
    case SYS_GET_ARGS: {
        const char *s = elf_get_prog_args();
        unsigned cap = (uint32_t)a2, i = 0;
        if (a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (cap && (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1, cap))) {
            ret = (uint32_t)-1;
            break;
        }
        if (a1 && cap) {
            while (s[i] && i + 1 < cap) ++i;
            if (copy_to_user((uintptr_t)a1, s, i + 1u) != 0) {
                ret = (uint32_t)-1;
                break;
            }
            ret = i;
        } else {
            ret = 0;
        }
        break;
    }
    case SYS_GET_TIME: {
        uint32_t epoch = 0;
        ret = sys_rtc_epoch(&epoch) ? epoch : 0;
        break;
    }
    case SYS_GET_DATETIME: {
        struct sys_datetime out;
        rtc_datetime_t dt;
        if (!a1 || !rtc_read_datetime(&dt) ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = 0;
        } else {
            int32_t days = sys_days_from_civil((int)dt.year, dt.month, dt.day);
            out.year = dt.year;
            out.month = dt.month;
            out.day = dt.day;
            out.hour = dt.hour;
            out.minute = dt.minute;
            out.second = dt.second;
            out.weekday = (uint8_t)(((days + 4) % 7 + 7) % 7);
            ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        }
        break;
    }
    case SYS_GETPID:
        ret = (uint32_t)proc_current_pid();
        break;
    case SYS_FIND_PROCESS: {
        char name[PROC_NAME_MAX * 2];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)proc_find_by_name(name);
        break;
    }
    case SYS_SLEEP:
        sys_sleep_ms(a1);
        ret = 0;
        break;
    case SYS_YIELD:
        sched_yield();
        ret = 0;
        break;
    case SYS_MEM_ALLOC: {
        uint32_t addr = 0;
        ret = proc_user_heap_alloc_current((uint32_t)a1, &addr) == 0
                  ? (uint64_t)addr : 0u;
        break;
    }
    case SYS_MEM_FREE:
        ret = proc_user_heap_free_current((uint32_t)(uintptr_t)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_MEM_REALLOC: {
        uint32_t addr = 0;
        ret = proc_user_heap_realloc_current((uint32_t)(uintptr_t)a1,
                                             (uint32_t)a2, &addr) == 0
                  ? (uint64_t)addr : 0u;
        break;
    }
    case SYS_OPEN: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_fd_open(path, a2);
        break;
    }
    case SYS_READ: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_writable((void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if (a1 == 0) {
            char tmp[8];
            uint32_t want = count < sizeof(tmp) ? count : (uint32_t)sizeof(tmp);
            int n = sys_stdin_read(tmp, want);
            if (n > 0 && copy_to_user((uintptr_t)a2, tmp, (uint32_t)n) != 0)
                n = -1;
            ret = (uint32_t)n;
        } else {
            ret = (uint32_t)sys_fd_read((int)a1, (void *)(uintptr_t)a2, count);
        }
        break;
    }
    case SYS_WRITE: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_valid((const void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        if (a1 == 1 || a1 == 2) {
            uint8_t tmp[128];
            uint32_t off = 0;
            int bad = 0;
            while (off < count) {
                uint32_t chunk = count - off;
                if (chunk > sizeof(tmp)) chunk = (uint32_t)sizeof(tmp);
                if (copy_from_user(tmp, (uintptr_t)a2 + off, chunk) != 0) {
                    bad = 1;
                    break;
                }
                for (uint32_t i = 0; i < chunk; ++i) {
                    if (a1 == 1)
                        print_char((char)tmp[i], COLOR_DEFAULT, COLOR_DEFAULT);
                    else
                        sys_serial_putc((char)tmp[i]);
                }
                off += chunk;
            }
            ret = bad ? (uint32_t)-1 : count;
        } else {
            ret = (uint32_t)sys_fd_write((int)a1, (const void *)(uintptr_t)a2, count);
        }
        break;
    }
    case SYS_CLOSE:
        ret = (uint32_t)sys_fd_close((int)a1);
        break;
    case SYS_LSEEK:
        ret = (uint32_t)sys_fd_seek((int)a1, (int32_t)a2, a3);
        break;
    case SYS_STAT: {
        uint32_t size = 0;
        int is_dir = 0;
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_stat_path(path, &size, &is_dir) ? 1 : 0;
        if (ret && a2) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(size)) ||
                copy_to_user((uintptr_t)a2, &size, sizeof(size)) != 0) {
                ret = 0;
                break;
            }
        }
        if (ret && a3) {
            if (!is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(is_dir)) ||
                copy_to_user((uintptr_t)a3, &is_dir, sizeof(is_dir)) != 0)
                ret = 0;
        }
        break;
    }
    case SYS_UNLINK: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_unlink_path(path) ? 1 : 0;
        break;
    }
    case SYS_MKDIR: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = fs_mkdir_path(path) ? 1 : 0;
        break;
    }
    case SYS_RENAME: {
        char oldp[FS_PATH_CAP], newp[FS_PATH_CAP];
        if (copy_user_string(oldp, sizeof(oldp), (uintptr_t)a1) < 0 ||
            copy_user_string(newp, sizeof(newp), (uintptr_t)a2) < 0) {
            ret = 0;
            break;
        }
        ret = fs_rename_path(oldp, newp) ? 1 : 0;
        break;
    }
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
        char path[FS_PATH_CAP];
        uint64_t bytes;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            !a2 || a3 == 0 || a3 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        bytes = (uint64_t)a3 * sizeof(struct sys_dirent);
        if (bytes > 0xFFFFFFFFu ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, (uint32_t)bytes)) {
            ret = (uint32_t)-1;
            break;
        }
        ctx.entries = (uintptr_t)a2;
        ctx.max_entries = (uint32_t)a3;
        ctx.count = 0;
        ctx.error = 0;
        ret = (fs_list_dir(path, sys_read_dir_cb, &ctx) && !ctx.error)
                  ? (uint32_t)ctx.count : (uint32_t)-1;
        break;
    }
    case SYS_MOUSE_STATE: {
        struct sys_mouse_info out;
        int mx = 0, my = 0;
        unsigned buttons = 0;
        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(out))) {
            ret = (uint32_t)-1;
            break;
        }
        mouse_get_state(&mx, &my, &buttons);
        out.x = mx;
        out.y = my;
        out.buttons = buttons;
        out.packets = mouse_packet_count();
        ret = copy_to_user((uintptr_t)a1, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_GET_CWD: {
        const char *cwd = fs_get_cur_dir();
        char empty = '\0';
        uint32_t n, cap;
        if (!cwd) cwd = &empty;
        if (!a1 || a2 == 0 || a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        cap = (uint32_t)a2;
        n = sys_strlen(cwd);
        if (n + 1u > cap)
            n = cap - 1u;
        if (!is_user_ptr_writable((void *)(uintptr_t)a1, n + 1u) ||
            copy_to_user((uintptr_t)a1, cwd, n) != 0 ||
            copy_to_user((uintptr_t)a1 + n, "\0", 1) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = n;
        break;
    }
    case SYS_GET_CWD_LOCATOR: {
        char tmp[FS_PATH_CAP];
        uint32_t cap, n;
        if (!a1 || a2 == 0 || a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        cap = (uint32_t)a2;
        if (cap > sizeof(tmp))
            cap = (uint32_t)sizeof(tmp);
        fs_format_cur_locator(tmp, cap);
        n = sys_strlen(tmp);
        if (n + 1u > cap)
            n = cap - 1u;
        tmp[n] = '\0';
        if (!is_user_ptr_writable((void *)(uintptr_t)a1, n + 1u) ||
            copy_to_user((uintptr_t)a1, tmp, n + 1u) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = n;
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
        const process_t *p;
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            proc_user_exec_current(path, fs_get_cur_drive(), &cr3, &frame) != 0) {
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
        if (a2 && !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(int))) {
            ret = (uint32_t)-1;
            break;
        }
        for (;;) {
            r = proc_wait(pid, target, &status_out);
            if (r > 0) {
                if (a2 &&
                    copy_to_user((uintptr_t)a2, &status_out,
                                 sizeof(status_out)) != 0) {
                    ret = (uint32_t)-1;
                    break;
                }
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
        if (a2 && !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(int))) {
            ret = (uint32_t)-1;
            break;
        }
        if (thread_user_join(proc_current_pid(), (int)a1, &status_out) != 0) {
            ret = (uint32_t)-1;
        } else {
            if (a2 &&
                copy_to_user((uintptr_t)a2, &status_out,
                             sizeof(status_out)) != 0) {
                ret = (uint32_t)-1;
            } else {
                ret = 0;
            }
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
        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(fds))) {
            ret = (uint32_t)-1;
            break;
        }
        if (sys_pipe_create_fds(fds) != 0) {
            ret = (uint32_t)-1;
        } else if (copy_to_user((uintptr_t)a1, fds, sizeof(fds)) != 0) {
            ret = (uint32_t)-1;
        } else {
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
        uint64_t *phys = 0;
        if (ipc_shm_get_info(id, &size, &pages, 0) != 0 ||
            pages == 0 || pages > IPC_SHM_MAX_PAGES) {
            ret = (uint32_t)-1;
            break;
        }
        phys = (uint64_t *)kmalloc(pages * (uint32_t)sizeof(uint64_t));
        if (!phys ||
            ipc_shm_get_info(id, &size, &pages, phys) != 0 ||
            pages == 0 || pages > IPC_SHM_MAX_PAGES ||
            proc_user_map_shared(pid, phys, pages, &virt) != 0) {
            if (phys)
                kfree(phys);
            ret = (uint32_t)-1;
            break;
        }
        kfree(phys);
        if (ipc_shm_add_attach(id, pid, virt) != 0) {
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
    case SYS_MQ_SEND: {
        uint32_t len = (uint32_t)a4;
        if (a4 > 0xFFFFFFFFu ||
            (len && !is_user_ptr_valid((const void *)(uintptr_t)a3, len))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = ipc_mq_send((int)a1, a2, (const void *)(uintptr_t)a3, len) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_MQ_RECV: {
        ipc_msg_t msg;
        uint32_t cap = (uint32_t)a4;
        if (a4 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_mq_recv((int)a1, a2, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a3 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                if (n && (!is_user_ptr_writable((void *)(uintptr_t)a3, n) ||
                          copy_to_user((uintptr_t)a3, msg.data, n) != 0)) {
                    ret = (uint32_t)-1;
                    break;
                }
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
    case SYS_SHELL_CMD: {
        char cmd[512];
        if (copy_user_string(cmd, sizeof(cmd), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        shell_run_command(cmd);
        ret = 0;
        break;
    }
    case SYS_SHELL_INFO: {
        char cmd[512];
        if (copy_user_string(cmd, sizeof(cmd), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = shell_info_execute(cmd) ? 1u : 0u;
        break;
    }
    case SYS_UI_POLL:
        mouse_poll();
        status_poll();
        ret = (uint32_t)mouse_take_wheel();
        break;
    case SYS_VGA_SHADOW_MODE:
        vga_set_shadow_mode((int)a1);
        ret = 0;
        break;
    case SYS_SCREEN_SNAPSHOT: {
        uint32_t cap = (uint32_t)a2;
        if (cap > 131072u)
            cap = 131072u;
        if (a1 && cap > 0 && !is_user_ptr_writable((void *)(uintptr_t)a1, cap)) {
            ret = 0;
            break;
        }
        ret = vga_screen_snapshot((void *)(uintptr_t)a1, cap);
        break;
    }
    case SYS_SCROLL:
        ret = (uint32_t)vga_scrollback((int)a1);
        break;
    case SYS_DELTA_STAT: {
        char path[FS_PATH_CAP];
        object_info_t out;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            !a2 || !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(out))) {
            ret = (uint32_t)-1;
            break;
        }
        if (!vfs_stat(path, &out)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DELTA_GET_TYPE: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)vfs_get_type(path);
        break;
    }
    case SYS_DELTA_DEVICE_OPEN: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_device_open(name, (int)a2);
        break;
    }
    case SYS_DELTA_DEVICE_READ: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_writable((void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_device_read((int)a1, (void *)(uintptr_t)a2, count);
        break;
    }
    case SYS_DELTA_DEVICE_WRITE: {
        uint32_t count = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu ||
            (count && !is_user_ptr_valid((const void *)(uintptr_t)a2, count))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_device_write((int)a1,
                                           (const void *)(uintptr_t)a2, count);
        break;
    }
    case SYS_DELTA_DEVICE_IOCTL:
        if (a3 && !is_user_ptr_valid((const void *)(uintptr_t)a3, 1)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_device_ioctl((int)a1, (int)a2,
                                           (void *)(uintptr_t)a3);
        break;
    case SYS_DELTA_DEVICE_CLOSE:
        ret = (uint32_t)devfs_device_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_OPEN: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_open(name);
        break;
    }
    case SYS_DELTA_BLOCKDEV_READ: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        uint64_t bytes = (uint64_t)a3 * 512u;
        if (a3 > 0xFFFFFFFFu || bytes > 0xFFFFFFFFu ||
            (bytes && !is_user_ptr_writable((void *)(uintptr_t)a2,
                                            (uint32_t)bytes))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_read((int)a1,
                                            (void *)(uintptr_t)a2,
                                            (uint32_t)a3, off);
        break;
    }
    case SYS_DELTA_BLOCKDEV_WRITE: {
        uint64_t off = (uint64_t)a4 | ((uint64_t)a5 << 32);
        uint64_t bytes = (uint64_t)a3 * 512u;
        if (a3 > 0xFFFFFFFFu || bytes > 0xFFFFFFFFu ||
            (bytes && !is_user_ptr_valid((const void *)(uintptr_t)a2,
                                         (uint32_t)bytes))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_write((int)a1,
                                             (const void *)(uintptr_t)a2,
                                             (uint32_t)a3, off);
        break;
    }
    case SYS_DELTA_BLOCKDEV_FLUSH:
        ret = (uint32_t)devfs_blockdev_flush((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_CLOSE:
        ret = (uint32_t)devfs_blockdev_close((int)a1);
        break;
    case SYS_DELTA_BLOCKDEV_INFO: {
        blockdev_info_t info;
        if (!a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)devfs_blockdev_info((int)a1, &info);
        if (ret &&
            copy_to_user((uintptr_t)a2, &info, sizeof(info)) != 0)
            ret = (uint32_t)-1;
        break;
    }
    case SYS_MMAP: {
        struct sys_mmap_args args;
        if (!a1 ||
            !is_user_ptr_valid((const void *)(uintptr_t)a1, sizeof(args)) ||
            copy_from_user(&args, (uintptr_t)a1, sizeof(args)) != 0) {
            ret = 0;
            break;
        }
        ret = sys_mmap(&args);
        break;
    }
    case SYS_MUNMAP:
        ret = proc_user_munmap_current(a1, a2) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_IOCTL:
        ret = (uint32_t)sys_ioctl((int)a1, (int)a2,
                                  (void *)(uintptr_t)a3);
        break;
    case SYS_DELTA_SPAWN: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)proc_spawn_elf_from(proc_current_pid(), path, a2);
        break;
    }
    case SYS_DELTA_IPC_SEND: {
        int dst = (int)a1;
        uint32_t len = (uint32_t)a4;
        if (!proc_find(dst)) {
            ret = (uint32_t)-1;
            break;
        }
        if (a4 > 0xFFFFFFFFu ||
            (len && !is_user_ptr_valid((const void *)(uintptr_t)a3, len))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = ipc_mail_send(dst, a2, (const void *)(uintptr_t)a3, len) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_IPC_RECV: {
        ipc_msg_t msg;
        uint32_t cap = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_mail_recv(proc_current_pid(), a1, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a2 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                if (n && (!is_user_ptr_writable((void *)(uintptr_t)a2, n) ||
                          copy_to_user((uintptr_t)a2, msg.data, n) != 0)) {
                    ret = (uint32_t)-1;
                    break;
                }
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_DELTA_CREATE_FILE: {
        char path[FS_PATH_CAP];
        uint32_t size = 0;
        int is_dir = 0;
        char dummy = 0;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_write_file_full(path, &dummy, 0) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DIRECTORY: {
        char path[FS_PATH_CAP];
        uint32_t size = 0;
        int is_dir = 0;
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            fs_stat_path(path, &size, &is_dir)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = fs_mkdir_path(path) ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_DEVICE: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = devfs_create_device(name, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_CREATE_BLOCKDEV: {
        char name[FS_PATH_CAP];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = devfs_create_blockdev(name, a2, a3, 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_DRIVER_LOAD: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)driver_load(path);
        break;
    }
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
    case SYS_SET_PROG_ARGS: {
        char args[128];
        if (copy_user_string(args, sizeof(args), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        elf_set_prog_args(args);
        ret = 0;
        break;
    }
    case SYS_USERDRV_REGISTER: {
        char name[128], version[128], path[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            copy_user_string(version, sizeof(version), (uintptr_t)a2) < 0 ||
            copy_user_string(path, sizeof(path), (uintptr_t)a3) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)usrdrv_register(name, version, path,
                                        (unsigned)a4, (unsigned)a5);
        break;
    }
    case SYS_USERDRV_LOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)usrdrv_load(name, (unsigned)a2);
        break;
    }
    case SYS_USERDRV_UNLOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = usrdrv_unload(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_USERDRV_INFO: {
        char name[128];
        struct sys_userdrv_info *out =
            (struct sys_userdrv_info *)(uintptr_t)a2;
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usrdrv_info(name, out);
        break;
    }
    case SYS_LXMOD_REGISTER: {
        const struct sys_lxmod_desc *in =
            (const struct sys_lxmod_desc *)(uintptr_t)a1;
        if (!in || !is_user_ptr_valid(in, sizeof(*in))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)lcompat_register_module(in);
        break;
    }
    case SYS_LXMOD_LOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = lcompat_load_module(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_LXMOD_UNLOAD: {
        char name[128];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = lcompat_unload_module(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_LXMOD_INFO: {
        char name[128];
        struct sys_lxmod_info *out =
            (struct sys_lxmod_info *)(uintptr_t)a2;
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        ret = (uint32_t)lcompat_module_info(name, out);
        break;
    }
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
        if (!out || !is_user_ptr_writable(out, sizeof(*out)) ||
            !driverpkg_info_at((unsigned)a1, &info)) {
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
        out->dep_count = info.dep_count <= SYS_DRV_PKG_DEPS_MAX
                             ? info.dep_count : SYS_DRV_PKG_DEPS_MAX;
        {
            unsigned di;
            for (di = 0; di < out->dep_count; di++) {
                unsigned k = 0;
                while (info.deps[di][k] &&
                       k + 1u < SYS_DRV_PKG_DEP_NAME_MAX) {
                    out->deps[di][k] = info.deps[di][k];
                    k++;
                }
                out->deps[di][k] = '\0';
            }
        }
        ret = 1;
        break;
    }
    case SYS_DRV_PKG_LOAD: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_load_by_name(name, (int)(a2 & 1u)) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_PKG_UNLOAD: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_unload_by_name(name) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_PKG_RESTART: {
        char name[32];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = driverpkg_restart_by_name(name) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_HW_MATCH: {
        char spec[64];
        if (copy_user_string(spec, sizeof(spec), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)sys_hw_match(spec);
        break;
    }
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
        if (drv_id <= 0 || !a2 ||
            !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(uint32_t))) {
            ret = 0;
            break;
        }
        if (proc_user_dma_alloc_current((uint32_t)a1, &virt, &phys) != 0 ||
            phys > 0xFFFFFFFFULL) {
            ret = 0;
            break;
        }
        {
            uint32_t phys32 = (uint32_t)phys;
            if (copy_to_user((uintptr_t)a2, &phys32, sizeof(phys32)) != 0) {
                ret = 0;
                break;
            }
        }
        ret = virt;
        break;
    }
    case SYS_DRV_FB_GET: {
        struct sys_drv_fb_info *out = (struct sys_drv_fb_info *)(uintptr_t)a1;
        boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
        if (drv_id <= 0 || !out ||
            !is_user_ptr_writable(out, sizeof(*out))) {
            ret = 0;
            break;
        }
        if (!drm_lease_check(cur_pid) && !usrdrv_is_display_pid(cur_pid)) {
            drm_lease_trace("deny_fb_get", cur_pid, 0);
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
        if (drv_id <= 0 || !in ||
            !is_user_ptr_valid(in, sizeof(*in)) ||
            in->width < 320u || in->width > 4096u ||
            in->height < 200u || in->height > 2160u ||
            (in->bpp != 8u && in->bpp != 32u) || in->pitch == 0 ||
            in->pitch < in->width * (in->bpp / 8u) ||
            in->format > 1u ||
            (in->addr_lo == 0 && in->addr_hi == 0)) {
            ret = (uint32_t)-1;
            break;
        }
        if (!drm_lease_check(cur_pid) && !usrdrv_is_display_pid(cur_pid)) {
            drm_lease_trace("deny_fb_set", cur_pid, 0);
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
        ret = (uint32_t)usb_external_claim_hcd();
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
    case SYS_DRV_BLOCK_REGISTER: {
        char model[64];
        int kind;
        if (drv_id <= 0 || !a3 ||
            copy_user_string(model, sizeof(model), (uintptr_t)a3) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        kind = (int)a1 == 0 ? BLOCK_KIND_ATAPI : BLOCK_KIND_SATA;
        ret = (uint32_t)block_register_external(proc_current_pid(), kind,
                                                (uint32_t)a2, model,
                                                (int)a4);
        break;
    }
    case SYS_DRV_BLOCK_UNREGISTER:
        if (drv_id <= 0)
            ret = (uint32_t)-1;
        else
            ret = block_unregister_external((int)a1) == 0 ? 0u
                                                          : (uint32_t)-1;
        break;
    case SYS_DRV_USB_DEV_COUNT:
        ret = (uint32_t)usb_device_count();
        break;
    case SYS_DRV_USB_DEV_INFO: {
        struct sys_usb_dev_info out;
        usb_device_info_t dev;
        if (!a2 || !is_user_ptr_writable((void *)(uintptr_t)a2,
                                         sizeof(out))) {
            ret = 0;
            break;
        }
        {
            unsigned char *p = (unsigned char *)&out;
            for (unsigned i = 0; i < sizeof(out); i++)
                p[i] = 0;
        }
        if (!usb_device_get((int)a1, &dev)) {
            ret = 0;
            break;
        }
        out.addr = dev.addr;
        out.vendor = dev.vendor;
        out.product = dev.product;
        out.interface_class = dev.interface_class;
        out.interface_subclass = dev.interface_subclass;
        out.interface_protocol = dev.interface_protocol;
        out.kind = dev.kind;
        out.low_speed = dev.low_speed;
        out.maxp0 = dev.maxp0;
        out.interface_num = dev.interface_num;
        out.ep_bulk_in = dev.ep_bulk_in;
        out.ep_bulk_out = dev.ep_bulk_out;
        out.bulk_in_maxp = dev.bulk_in_maxp;
        out.bulk_out_maxp = dev.bulk_out_maxp;
        out.ep_intr_in = dev.ep_intr_in;
        out.intr_in_maxp = dev.intr_in_maxp;
        out.ep_iso_out = dev.ep_iso_out;
        out.iso_out_maxp = dev.iso_out_maxp;
        out.reserved[0] = dev.hcd;
        out.reserved[1] = 0;
        ret = copy_to_user((uintptr_t)a2, &out, sizeof(out)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRV_USB_DEVICE_ADD2: {
        struct sys_usb_dev_info info;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&info, (uintptr_t)a1, sizeof(info)) != 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)usb_external_add_device2(&info);
        break;
    }
    case SYS_DRV_USB_XFER: {
        struct sys_usb_xfer req;
        uint32_t actual = 0;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&req, (uintptr_t)a1, sizeof(req)) != 0 ||
            req.data_len > 16384u ||
            (req.data_len && req.data_phys == 0)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = usb_bridge_xfer(&req, &actual) == 0
                  ? (uint32_t)actual : (uint32_t)-1;
        break;
    }
    case SYS_DRV_USB_MOUSE_EVENT:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        input_usb_mouse_event((int)(int32_t)a1, (int)(int32_t)a2,
                              (unsigned)a3, (int)(int32_t)a4);
        usb_external_note_report();
        ret = 0;
        break;
    case SYS_DRV_BLOCK_READ: {
        uint8_t sec[BLOCK_SECTOR_SIZE];
        if (drv_id <= 0 || !a3 ||
            !is_user_ptr_writable((void *)(uintptr_t)a3, sizeof(sec))) {
            ret = 0;
            break;
        }
        if (!block_read((unsigned)a1, (uint32_t)a2, sec)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, sec, sizeof(sec)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRV_BLOCK_WRITE: {
        uint8_t sec[BLOCK_SECTOR_SIZE];
        if (drv_id <= 0 || !a3 ||
            copy_from_user(sec, (uintptr_t)a3, sizeof(sec)) != 0) {
            ret = 0;
            break;
        }
        ret = block_write((unsigned)a1, (uint32_t)a2, sec) ? 1u : 0u;
        break;
    }
    case SYS_GET_UPTIME_MS:
        ret = (uint64_t)timer_get_ticks();
        break;
    case SYS_GET_REFRESH_HZ:
        ret = (uint32_t)status_refresh_hz();
        break;
    case SYS_INPUT_DEV_COUNT:
        ret = (uint32_t)input_device_count();
        break;
    case SYS_INPUT_DEV_INFO: {
        struct sys_input_dev_info *out =
            (struct sys_input_dev_info *)(uintptr_t)a2;
        if (!out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)input_device_info((unsigned)a1, out);
        break;
    }
    case SYS_INPUT_READ: {
        struct sys_input_event *buf =
            (struct sys_input_event *)(uintptr_t)a2;
        uint32_t max = (uint32_t)a3;
        uint64_t bytes;
        if (!buf || max == 0 || max > 256u) {
            ret = (uint32_t)-1;
            break;
        }
        bytes = (uint64_t)max * sizeof(*buf);
        if (bytes > 0xFFFFFFFFu ||
            !is_user_ptr_writable(buf, (uint32_t)bytes)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)input_read((unsigned)a1, buf, max);
        break;
    }
    case SYS_INPUT_INJECT: {
        if ((uint64_t)a1 >= INPUT_MAX_DEVICES || a2 > 0xFFFFu ||
            a3 > 0xFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        ret = input_inject((unsigned)a1, (uint32_t)a2, (uint32_t)a3,
                           (int32_t)(uint32_t)a4) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_INPUT_DEV_CREATE: {
        char name[INPUT_DEV_NAME_MAX];
        if (a1 && copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (!a1)
            name[0] = '\0';
        {
            int idx = input_device_create(name, (uint32_t)a2, (uint32_t)a3);
            ret = idx >= 0 ? (uint32_t)idx : (uint32_t)-1;
        }
        break;
    }
    case SYS_INPUT_DEV_DESTROY:
        ret = input_device_destroy((unsigned)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_INFO: {
        struct sys_drm_info *out = (struct sys_drm_info *)(uintptr_t)a2;
        if (!out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)drm_kms_info((uint32_t)a1, out);
        break;
    }
    case SYS_DRM_MODE_GET: {
        struct sys_drm_mode *out = (struct sys_drm_mode *)(uintptr_t)a3;
        if (!out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)drm_kms_mode_get((uint32_t)a1, (uint32_t)a2, out);
        break;
    }
    case SYS_DRM_SET_MODE: {
        const struct sys_drm_mode_req *req =
            (const struct sys_drm_mode_req *)(uintptr_t)a2;
        if (!req || !is_user_ptr_valid(req, sizeof(*req))) {
            ret = (uint32_t)-1;
            break;
        }
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_set_mode", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_set_mode((uint32_t)a1, req) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_SET_MODE_AUTO:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_set_mode", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_set_mode_auto((uint32_t)a1, (uint32_t)a2,
                                    (uint32_t)a3, (uint32_t)a4) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FB_CREATE: {
        uint32_t id = 0;
        const struct sys_drm_fb_req *req =
            (const struct sys_drm_fb_req *)(uintptr_t)a2;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_create", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!req || !is_user_ptr_valid(req, sizeof(*req))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_fb_create((uint32_t)a1, req, &id) == 0
                  ? id : (uint32_t)-1;
        break;
    }
    case SYS_DRM_FB_DESTROY:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_destroy", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_fb_destroy((uint32_t)a1, (uint32_t)a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FB_INFO: {
        struct sys_drm_fb_info *out =
            (struct sys_drm_fb_info *)(uintptr_t)a3;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_info", cur_pid, 0);
            ret = 0u;
            break;
        }
        if (!out || !is_user_ptr_writable(out, sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)drm_kms_fb_info((uint32_t)a1, (uint32_t)a2, out);
        break;
    }
    case SYS_DRM_FB_MAP: {
        uint32_t virt = 0;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_map", cur_pid, 0);
            ret = 0;
            break;
        }
        ret = drm_kms_fb_map((uint32_t)a1, (uint32_t)a2, &virt) == 0
                  ? virt : 0u;
        break;
    }
    case SYS_DRM_FB_UNMAP:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_unmap", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_fb_unmap((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_FLIP:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_flip", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_flip((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_LEASE_ACQUIRE: {
        char owner[DRM_LEASE_OWNER_MAX];
        uint32_t gen = 0;
        if (copy_user_string(owner, sizeof(owner), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (drm_lease_acquire(owner, cur_pid, (uint32_t)a2, &gen) != 0) {
            drm_lease_trace("lease_denied", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = gen;
        break;
    }
    case SYS_DRM_LEASE_RELEASE:
        ret = drm_lease_release(cur_pid) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_LEASE_INFO: {
        struct sys_drm_lease_info info;
        if (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1,
                                         sizeof(info))) {
            ret = 0;
            break;
        }
        (void)drm_lease_info(&info);
        ret = copy_to_user((uintptr_t)a1, &info, sizeof(info)) == 0
                  ? (uint32_t)(info.held ? 1u : 0u) : 0u;
        break;
    }
    case SYS_DRM_FLIP_FENCE: {
        struct sys_drm_flip_req req;
        uint32_t gen = drm_lease_generation();
        uint32_t fence;
        int rc;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_flip", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1,
                                         sizeof(req)) ||
            copy_from_user(&req, (uintptr_t)a1, sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        req.status = -1;
        fence = req.fence_id;
        if (fence == 0u)
            fence = drm_fence_create(cur_pid, gen);
        if (fence == 0u) {
            (void)copy_to_user((uintptr_t)a1, &req, sizeof(req));
            ret = (uint32_t)-1;
            break;
        }
        rc = drm_kms_flip(req.card, req.fb_id, req.flags);
        if (rc == 0) {
            (void)drm_fence_signal(fence, gen);
            if (drm_fence_wait(fence, gen,
                               req.timeout_ms ? req.timeout_ms : 1000u) == 0) {
                req.status = 0;
                driver_event_emit("display", DRIVER_EVENT_FRAME_DONE,
                                  fence, (int)fence);
            }
        }
        req.fence_id = fence;
        req.generation = gen;
        if (copy_to_user((uintptr_t)a1, &req, sizeof(req)) != 0)
            ret = (uint32_t)-1;
        else
            ret = req.status == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_FENCE_INFO: {
        struct sys_drm_fence_info info;
        if (!a2 || !is_user_ptr_writable((void *)(uintptr_t)a2,
                                         sizeof(info)) ||
            !drm_fence_info((uint32_t)a1, &info)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &info, sizeof(info)) == 0
                  ? 1u : 0u;
        break;
    }
    case SYS_DRV_EVENT_POLL: {
        struct sys_driver_event ev;
        if (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1,
                                         sizeof(ev)) ||
            !driver_event_poll(&ev)) {
            ret = 0;
            break;
        }
        ret = copy_to_user((uintptr_t)a1, &ev, sizeof(ev)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRM_WIN_CREATE: {
        const struct sys_drm_win_req *req =
            (const struct sys_drm_win_req *)(uintptr_t)a2;
        int id;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!req || !is_user_ptr_valid(req, sizeof(*req))) {
            ret = (uint32_t)-1;
            break;
        }
        id = drm_wm_create((uint32_t)a1, req);
        ret = id > 0 ? (uint32_t)id : (uint32_t)-1;
        break;
    }
    case SYS_DRM_WIN_DESTROY:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_destroy((uint32_t)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_WIN_SET_ATTR: {
        const struct sys_drm_win_req *req =
            (const struct sys_drm_win_req *)(uintptr_t)a2;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!req || !is_user_ptr_valid(req, sizeof(*req))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_set_attr((uint32_t)a1, req) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_WIN_ZORDER:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_zorder((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_WIN_COMPOSE:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_compose((uint32_t)a1, (uint32_t)a2, (uint32_t)a3) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_WIN_COMPOSE_RECT: {
        const struct sys_drm_rect *rect =
            (const struct sys_drm_rect *)(uintptr_t)a3;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!rect || !is_user_ptr_valid(rect, sizeof(*rect))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_compose_rect((uint32_t)a1, (uint32_t)a2,
                                  rect->x, rect->y, rect->w, rect->h) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_WIN_LIST: {
        struct sys_drm_win_info *out =
            (struct sys_drm_win_info *)(uintptr_t)a2;
        uint32_t max = (uint32_t)a3;
        int n;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!out || max == 0 || max > DRM_WIN_MAX ||
            !is_user_ptr_writable(out, max * sizeof(*out))) {
            ret = (uint32_t)-1;
            break;
        }
        n = drm_wm_list((uint32_t)a1, out, max);
        ret = n >= 0 ? (uint32_t)n : (uint32_t)-1;
        break;
    }
    case SYS_DRV_ACPI_CLAIM: {
        struct sys_acpi_state st;
        if (drv_id <= 0 || !a1 ||
            copy_from_user(&st, (uintptr_t)a1, sizeof(st)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = acpi_external_claim(&st) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRV_ACPI_NOTIFY:
        if (drv_id <= 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = acpi_external_notify((unsigned)a1, (uint32_t)a2,
                                   (uint32_t)a3) == 0 ? 0u : (uint32_t)-1;
        break;
    default:
        break;
    }
    if (!syscall_redirect_esp) {
        regs->eax = ret;
        ipc_signal_deliver(proc_current_pid());
    }
}
