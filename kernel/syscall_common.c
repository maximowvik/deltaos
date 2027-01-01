/* kernel/syscall_common.c — общие helper-функции для модулей syscall_*.c:
 * user-память/copy_*_user, консольный и serial-вывод, PCI/HW helpers,
 * RTC, per-process таблица файловых дескрипторов (sys_fd_*). */
#include "syscall_internal.h"

#include <string.h>
#include "gdt.h"

/* COM1 output for SYS_WRITE_SERIAL (the shell's serial helpers are
 * file-static in kernel/shell.c, so programs get their own copy here). */
void ser_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}
uint8_t ser_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
/* Hardware access for external user-space drivers (driver_id > 0). */
void sys_outb(uint16_t port, uint8_t value);
uint8_t sys_inb(uint16_t port);
void sys_sleep_ms(uint32_t ms);

uint16_t sys_inw(uint16_t port)
{
    uint16_t val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

uint32_t sys_inl(uint16_t port)
{
    uint32_t val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

void sys_outw(uint16_t port, uint16_t val)
{
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

void sys_outl(uint16_t port, uint32_t val)
{
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

typedef struct sys_pci_find_ctx {
    uint16_t vendor;
    uint16_t device;
    int found;
    unsigned packed;
} sys_pci_find_ctx_t;

void sys_pci_find_cb(unsigned bus, unsigned device, unsigned function,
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

int sys_drv_pci_find(unsigned vendor, unsigned device)
{
    sys_pci_find_ctx_t ctx = { 0, 0, 0, 0 };

    if (vendor > 0xFFFFu || device > 0xFFFFu)
        return -1;
    ctx.vendor = (uint16_t)vendor;
    ctx.device = (uint16_t)device;
    (void)pci_enumerate(sys_pci_find_cb, &ctx);
    return ctx.found ? (int)ctx.packed : -1;
}

typedef struct sys_pci_find_vendor_ctx {
    uint16_t vendor;
    int found;
} sys_pci_find_vendor_ctx_t;

static void sys_pci_find_vendor_cb(unsigned bus, unsigned device,
                                   unsigned function, void *ctx)
{
    sys_pci_find_vendor_ctx_t *c = (sys_pci_find_vendor_ctx_t *)ctx;

    if (!c || c->found)
        return;
    if (pci_config_read16(bus, device, function, 0x00) != c->vendor)
        return;
    c->found = 1;
}

static int sys_drv_pci_find_vendor(unsigned vendor)
{
    sys_pci_find_vendor_ctx_t ctx = { 0, 0 };

    if (vendor > 0xFFFFu)
        return 0;
    ctx.vendor = (uint16_t)vendor;
    (void)pci_enumerate(sys_pci_find_vendor_cb, &ctx);
    return ctx.found;
}

typedef struct {
    unsigned class_code;
    unsigned index;
    unsigned seen;
    int found;
    unsigned packed;
} sys_pci_find_class_ctx_t;

void sys_pci_find_class_cb(unsigned bus, unsigned device,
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

int sys_drv_pci_find_class(unsigned class_code, unsigned index)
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

int sys_hw_hex(char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

int sys_hw_parse_hex(const char **pp, char term, unsigned *out)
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

int sys_hw_probe_sb16(unsigned base)
{
    unsigned i;

    if (base < 0x100u || base > 0xFF0u)
        return 0;
    sys_outb((uint16_t)(base + 0x06u), 1);
    for (i = 0; i < 1000u; i++)
        (void)sys_inb(0x80u);
    sys_sleep_idle_ms(1);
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

int sys_hw_fs_match(const char *spec, int kind)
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

int sys_hw_match(const char *spec)
{
    char buf[128];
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
    if (buf[0] == 'p' && buf[1] == 'c' && buf[2] == 'i' &&
        buf[3] == '-' && buf[4] == 'v' && buf[5] == 'e' &&
        buf[6] == 'n' && buf[7] == 'd' && buf[8] == 'o' &&
        buf[9] == 'r' && buf[10] == ':') {
        unsigned vendor = 0;
        p = buf + 11;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
            p += 2;
        if (sys_hw_parse_hex(&p, '\0', &vendor) != 0 || vendor > 0xFFFFu)
            return -1;
        return sys_drv_pci_find_vendor(vendor) ? 1 : 0;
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

int sys_drv_pci_valid(unsigned packed, unsigned offset)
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

uint32_t sys_drv_io_read(unsigned port, unsigned width)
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

int sys_drv_io_write(unsigned port, unsigned width, uint32_t value)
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

/* Включить SYSCALL/SYSRET и запрограммировать MSR входа.
 * Пользовательские программы входят только через syscall
 * (MSR_LSTAR -> kernel/syscall_asm.S), отдельный IDT-гейт не нужен. */
#define MSR_EFER   0xC0000080u
#define MSR_STAR   0xC0000081u
#define MSR_LSTAR  0xC0000082u
#define MSR_FMASK  0xC0000084u
#define EFER_SCE   (1u << 0)
/* TF|IF|DF|IOPL|NT|AC — как в Linux: на входе ядра прерывания и
 * строковые операции в безопасном состоянии. */
#define SYSCALL_FMASK 0x00047700u

extern char syscall_entry[];

static inline uint64_t syscall_rdmsr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr) : "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline void syscall_wrmsr(uint32_t msr, uint64_t value)
{
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
}

void syscall_init(void)
{
    uint64_t efer = syscall_rdmsr(MSR_EFER);
    uint64_t star = ((uint64_t)GDT_STAR_USER_BASE << 48) |
                    ((uint64_t)GDT_STAR_KERNEL_BASE << 32);

    syscall_wrmsr(MSR_EFER, efer | EFER_SCE);
    syscall_wrmsr(MSR_STAR, star);
    syscall_wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    syscall_wrmsr(MSR_FMASK, (uint64_t)SYSCALL_FMASK);
}

/* Проверка, что syscall/sysret действительно включены (boot self-test).
 * Возвращает 0 при успехе. Проверяет EFER.SCE, STAR, LSTAR и снятие IF
 * на входе ядра через FMASK. */
int syscall_selftest(void)
{
    uint64_t efer = syscall_rdmsr(MSR_EFER);
    uint64_t star = syscall_rdmsr(MSR_STAR);
    uint64_t lstar = syscall_rdmsr(MSR_LSTAR);
    uint64_t fmask = syscall_rdmsr(MSR_FMASK);
    uint64_t want_star = ((uint64_t)GDT_STAR_USER_BASE << 48) |
                         ((uint64_t)GDT_STAR_KERNEL_BASE << 32);

    if (!(efer & EFER_SCE))
        return 1;
    if (star != want_star)
        return 1;
    if (lstar == 0 || lstar != (uint64_t)(uintptr_t)syscall_entry)
        return 1;
    if ((fmask & 0x200u) == 0u)
        return 1;
    return 0;
}


/* --- Standard services (TODO 1.2.4) --------------------------------- */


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

/* Дескрипторы принадлежат процессу: у каждого pid своя таблица
 * sys_file_t[SYS_MAX_FDS], выделяемая при первом open/pipe и
 * освобождаемая при завершении процесса (sys_fd_cleanup_pid). */
typedef struct sys_fd_table {
    int used;
    int pid;
    sys_file_t *files;
} sys_fd_table_t;

sys_fd_table_t g_fd_tables[PROC_MAX];

void sys_strcpy(char *dst, const char *src)
{
    while ((*dst++ = *src++) != '\0') { }
}

void sys_memzero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--) *p++ = 0;
}

void sys_serial_putc(char c);

__attribute__((noinline)) vm_space_t *sys_user_space(void)
{
    int pid = proc_current_pid();
    const process_t *p = proc_find(pid);

    if (!p || !p->is_user || !p->vm)
        return 0;
    return (vm_space_t *)p->vm;
}

__attribute__((noinline)) int sys_user_page_ok(vm_space_t *space, uintptr_t page, int write)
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

__attribute__((noinline)) int sys_user_range_valid(uintptr_t addr, uint64_t size, int write)
{
    uint64_t end;
    vm_space_t *space;

    if (!user_va_syscall_range_valid(addr, size))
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

static int sys_user_byte(vm_space_t *space, uintptr_t va, char *out)
{
    uint64_t phys = 0;
    uint32_t flags = 0;

    if (!space || !user_va_syscall_range_valid(va, 1u))
        return -1;
    if (!vm_translate(space, va, &phys, &flags) ||
        !(flags & VM_PAGE_PRESENT) || !(flags & VM_PAGE_USER))
        return -1;
    *out = *(const char *)(uintptr_t)phys;
    return 0;
}

__attribute__((noinline)) int is_user_ptr_valid(const void *ptr, uint32_t size)
{
    return sys_user_range_valid((uintptr_t)ptr, size, 0);
}

__attribute__((noinline)) int is_user_ptr_writable(const void *ptr, uint32_t size)
{
    return sys_user_range_valid((uintptr_t)ptr, size, 1);
}

typedef struct sys_user_copy_ctx {
    uint8_t *dst;
    const uint8_t *src;
    uint32_t remaining;
} sys_user_copy_ctx_t;

static int sys_copy_from_user_page(void *ctx, void *page, uint32_t page_off,
                                   uint32_t max_len)
{
    sys_user_copy_ctx_t *c = (sys_user_copy_ctx_t *)ctx;
    uint32_t chunk = c->remaining < max_len ? c->remaining : max_len;
    for (uint32_t i = 0; i < chunk; i++)
        c->dst[i] = ((const uint8_t *)page)[page_off + i];
    return (int)chunk;
}

static int sys_copy_to_user_page(void *ctx, void *page, uint32_t page_off,
                                 uint32_t max_len)
{
    sys_user_copy_ctx_t *c = (sys_user_copy_ctx_t *)ctx;
    uint32_t chunk = c->remaining < max_len ? c->remaining : max_len;
    for (uint32_t i = 0; i < chunk; i++)
        ((uint8_t *)page)[page_off + i] = c->src[i];
    return (int)chunk;
}

/* SYS-004: контракт copy_from_user/copy_to_user:
 *  - len == 0 -> 0, указатели не трогаются;
 *  - len > SYS_USER_COPY_MAX или исходный диапазон невалиден -> -1,
 *    память destination не изменяется;
 *  - копирование идёт page-чанками под vmem_lock (vm_user_copy_page):
 *    конкурентный unmap/free не может освободить страницу во время
 *    копирования;
 *  - если mapping исчез/стал недоступен уже во время копирования,
 *    copy_from_user возвращает -1 и обнуляет весь dst (нет частичных
 *    данных в kernel-буфере), copy_to_user возвращает -1; уже записанный
 *    префикс user-памяти остаётся (частичная запись возможна только при
 *    конкурентном изменении mapping). */
__attribute__((noinline)) int copy_from_user(void *dst, uintptr_t src, uint32_t len)
{
    vm_space_t *space;
    uint32_t off = 0;

    if (len == 0)
        return 0;
    if (!dst || len > SYS_USER_COPY_MAX ||
        !sys_user_range_valid(src, len, 0))
        return -1;
    space = sys_user_space();
    if (!space)
        return -1;
    while (off < len) {
        sys_user_copy_ctx_t c;
        int n;
        c.dst = (uint8_t *)dst + off;
        c.src = 0;
        c.remaining = len - off;
        n = vm_user_copy_page(space, src + off, 0,
                              sys_copy_from_user_page, &c);
        if (n <= 0 || (uint32_t)n > len - off) {
            sys_memzero(dst, len);
            return -1;
        }
        off += (uint32_t)n;
    }
    return 0;
}

__attribute__((noinline)) int copy_to_user(uintptr_t dst, const void *src, uint32_t len)
{
    vm_space_t *space;
    uint32_t off = 0;

    if (len == 0)
        return 0;
    if (!src || len > SYS_USER_COPY_MAX ||
        !sys_user_range_valid(dst, len, 1))
        return -1;
    space = sys_user_space();
    if (!space)
        return -1;
    while (off < len) {
        sys_user_copy_ctx_t c;
        int n;
        c.dst = 0;
        c.src = (const uint8_t *)src + off;
        c.remaining = len - off;
        n = vm_user_copy_page(space, dst + off, 1,
                              sys_copy_to_user_page, &c);
        if (n <= 0 || (uint32_t)n > len - off)
            return -1;
        off += (uint32_t)n;
    }
    return 0;
}

int sys_copy_from_user_large(void *dst, uintptr_t src, uint32_t len)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t off = 0;

    if (!dst && len)
        return -1;
    while (off < len) {
        uint32_t chunk = len - off;
        if (chunk > SYS_USER_COPY_MAX)
            chunk = SYS_USER_COPY_MAX;
        if (copy_from_user(d + off, src + off, chunk) != 0) {
            sys_memzero(d, len);
            return -1;
        }
        off += chunk;
    }
    return 0;
}

int sys_copy_to_user_large(uintptr_t dst, const void *src, uint32_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    uint32_t off = 0;

    if (!src && len)
        return -1;
    while (off < len) {
        uint32_t chunk = len - off;
        if (chunk > SYS_USER_COPY_MAX)
            chunk = SYS_USER_COPY_MAX;
        if (copy_to_user(dst + off, s + off, chunk) != 0)
            return -1;
        off += chunk;
    }
    return 0;
}

__attribute__((noinline)) int copy_user_string(char *dst, uint32_t cap, uintptr_t src)
{
    vm_space_t *space;
    uint32_t i = 0;

    if (!dst || cap == 0)
        return -1;
    if (cap > SYS_USER_COPY_MAX + 1u)
        cap = SYS_USER_COPY_MAX + 1u;
    space = sys_user_space();
    if (!space)
        return -1;
    while (i + 1u < cap) {
        char c;
        if (sys_user_byte(space, src + i, &c) != 0)
            return -1;
        dst[i++] = c;
        if (c == '\0')
            return (int)(i - 1u);
    }
    dst[cap - 1u] = '\0';
    return -1;
}

__attribute__((noinline)) int user_write_string(uintptr_t addr, int serial)
{
    vm_space_t *space = sys_user_space();

    if (!space)
        return -1;
    for (uint32_t i = 0; i < SYS_USER_COPY_MAX; i++) {
        char c;
        if (sys_user_byte(space, addr + i, &c) != 0)
            return -1;
        if (c == '\0')
            return 0;
        if (serial || vga_fallback_com1())
            sys_serial_putc(c);
        else
            print_char(c, COLOR_DEFAULT, COLOR_DEFAULT);
    }
    return -1;
}

void sys_outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

uint8_t sys_inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static int g_serial_line_start = 1;

/* Silo overflow counter — counted per OpenBSD com(4) diagnostic
 * "com0: N silo overflows". Incremented when the UART status register
 * reports a silo overflow (overrun error, bit 0x04). */
static unsigned g_serial_silo_overflows = 0;

/* Configure the COM1 UART (NS16550/16550-compatible, per OpenBSD com(4)).
 * Sets the divisor latch (baud rate), line control register (8N1), and
 * FIFO enable (NS16550-style). Called lazily on first serial I/O. */
static void sys_serial_configure(uint32_t baud)
{
    uint16_t divisor = baud ? (uint16_t)(115200u / baud) : 1u;
    if (divisor == 0) divisor = 1u;
    /* DLAB -> divisor latch access */
    sys_outb(0x3F8 + 1, 0x80u);
    sys_outb(0x3F8 + 0, (uint8_t)(divisor & 0xFFu));
    sys_outb(0x3F8 + 1, (uint8_t)((divisor >> 8) & 0xFFu));
    sys_outb(0x3F8 + 1, 0x00u);   /* clear DLAB */
    /* Line control register: 8N1 = 0b00000011 */
    sys_outb(0x3F8 + 3, 0x03u);
    /* FIFO control: enable both RX and TX FIFO, clear both */
    sys_outb(0x3F8 + 2, 0x03u);
}

/* Lazy one-shot config: caller (sys_serial_read / sys_serial_write_raw) sets
 * the baud rate; configuration is applied once per kernel boot. */
static int g_serial_initialized = 0;
static void sys_serial_lazy_init(void)
{
    if (g_serial_initialized)
        return;
    g_serial_initialized = 1;
    sys_serial_configure(115200u);
}

static void sys_serial_raw_putc(char c)
{
    while (!(sys_inb(0x3F8 + 5) & 0x20)) { }
    sys_outb(0x3F8, (uint8_t)c);
}

/* Write bytes to COM1 without the kernel timestamp prefix. Used by QMP-over-serial
 * clients that need exact bytes on the wire (JSON), not "[ts] <bytes>". */
void sys_serial_write_raw(const char *s)
{
    if (!s)
        return;
    sys_serial_lazy_init();
    while (*s)
        sys_serial_raw_putc(*s++);
}

/* Read up to `capacity` bytes from COM1 (non-blocking).
 * Returns number of bytes read (0 if no data ready), -1 on error.
 * Non-blocking by contract: only returns immediately with what is
 * available in the RX buffer; caller may poll. */
int sys_serial_read(uint8_t *buf, uint32_t capacity)
{
    uint32_t n = 0;

    if (!buf || capacity == 0)
        return capacity == 0 ? 0 : -1;
    sys_serial_lazy_init();
    while (n < capacity) {
        uint8_t st = sys_inb(0x3F8 + 5);
        if (st & 0x04u)  /* overrun / silo overflow */
            g_serial_silo_overflows++;
        if (!(st & 0x01u))  /* not data ready */
            break;
        buf[n++] = sys_inb(0x3F8);
    }
    return (int)n;
}

static void sys_serial_put_uint(uint32_t value, unsigned width)
{
    char digits[12];
    unsigned n = 0;
    unsigned i;

    do {
        digits[n++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value);
    while (n < width)
        digits[n++] = '0';
    for (i = n; i > 0; i--)
        sys_serial_raw_putc(digits[i - 1u]);
}

static void sys_serial_emit_timestamp(void)
{
    uint32_t ms = timer_get_ticks();
    uint32_t sec = ms / 1000u;
    uint32_t frac = ms % 1000u;

    sys_serial_raw_putc('[');
    sys_serial_put_uint(sec, 5u);
    sys_serial_raw_putc('.');
    sys_serial_put_uint(frac, 3u);
    sys_serial_raw_putc(']');
    sys_serial_raw_putc(' ');
}

void sys_serial_putc(char c)
{
    if (g_serial_line_start && c != '\n' && c != '\r') {
        sys_serial_emit_timestamp();
        g_serial_line_start = 0;
    }
    sys_serial_raw_putc(c);
    if (c == '\n')
        g_serial_line_start = 1;
}

/* PIT channel 2 one-shot после init может не выставлять бит 0x20 порта 0x61
 * (в частности, когда gate таймера 2 закрыт firmware); это приводило к
 * бесконечному ожиданию в probe SB16 на реальном железе. */
void sys_sleep_ms(uint32_t ms)
{
    sys_sleep_idle_ms(ms);
}

/* L1.5: блокирующий сон на 1000 Гц тике через событийное ожидание
 * таймаута планировщика (без hlt-опроса и wait_idle-петли). */
void sys_sleep_idle_ms(uint32_t ms)
{
    uint32_t start;

    if (ms == 0u) {
        sched_yield();
        return;
    }
    start = timer_get_ticks();
    while ((uint32_t)(timer_get_ticks() - start) < ms) {
        uint32_t elapsed = (uint32_t)(timer_get_ticks() - start);
        if (!sched_block_wait(0u, 0, 0u, ms - elapsed))
            sched_yield();
    }
}

/* Days since 1970-01-01 (Howard Hinnant's civil-from-days inverse). */
int32_t sys_days_from_civil(int y, unsigned m, unsigned d)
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

int sys_rtc_epoch(uint32_t *out)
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

sys_file_t *sys_fd_files_for(int pid, int create)
{
    int i, free_slot = -1;

    if (pid <= 0)
        return NULL;
    for (i = 0; i < PROC_MAX; i++) {
        if (g_fd_tables[i].used && g_fd_tables[i].pid == pid)
            return g_fd_tables[i].files;
        if (!g_fd_tables[i].used && free_slot < 0)
            free_slot = i;
    }
    if (!create || free_slot < 0)
        return NULL;
    {
        uint32_t bytes = (uint32_t)(sizeof(sys_file_t) * SYS_MAX_FDS);
        sys_file_t *files = (sys_file_t *)kmalloc(bytes);
        if (!files)
            return NULL;
        sys_memzero(files, bytes);
        g_fd_tables[free_slot].used = 1;
        g_fd_tables[free_slot].pid = pid;
        g_fd_tables[free_slot].files = files;
        return files;
    }
}

sys_file_t *sys_fd_current_files(int create)
{
    return sys_fd_files_for(proc_current_pid(), create);
}

sys_file_t *sys_fd_get(int fd)
{
    sys_file_t *files = sys_fd_current_files(0);

    if (!files || fd < 0 || fd >= SYS_MAX_FDS)
        return NULL;
    if (!files[fd].used)
        return NULL;
    return &files[fd];
}

int sys_fd_is_used(int fd)
{
    return sys_fd_get(fd) != NULL;
}

/* Минимальная метаинформация открытого fd для fstat:
 * kind: 0 = file, 1 = dir, 2 = pipe, 3 = console/char. */
int sys_fd_stat(int fd, uint32_t *size, int *is_dir, uint32_t *kind)
{
    sys_file_t *f;

    if (!size || !is_dir || !kind)
        return 0;
    *size = 0u;
    *is_dir = 0;
    *kind = 0u;
    f = sys_fd_get(fd);
    if (!f) {
        if (fd >= 0 && fd <= 2) {
            *kind = 3u;
            return 1;
        }
        return 0;
    }
    if (f->pipe_dir != 0) {
        *kind = 2u;
        return 1;
    }
    *size = f->size;
    *kind = 0u;
    return 1;
}

int sys_fd_close_in(sys_file_t *files, int fd);

/* Перенаправление stdio для пользовательской оболочки (bash):
 * dup2(oldfd, newfd). Для pipe дублируется ссылка через ipc_pipe_dup,
 * чтобы закрытие одного конца не ломало другой. Для обычного файла
 * дескриптор переносится (oldfd освобождается), что покрывает идиому
 * open() -> dup2(fd, 1) -> close(fd). */
int sys_fd_dup2(int oldfd, int newfd)
{
    sys_file_t *files = sys_fd_current_files(0);
    sys_file_t *src;
    sys_file_t *dst;

    if (!files || oldfd < 0 || oldfd >= SYS_MAX_FDS ||
        newfd < 0 || newfd >= SYS_MAX_FDS)
        return -1;
    src = &files[oldfd];
    if (!src->used)
        return -1;
    if (oldfd == newfd)
        return newfd;
    dst = &files[newfd];
    if (dst->used) {
        if (sys_fd_close_in(files, newfd) != 0)
            return -1;
    }
    if (src->pipe_dir != 0) {
        if (ipc_pipe_dup(src->pipe_id, src->pipe_dir) != 0)
            return -1;
        *dst = *src;
        dst->data = NULL;
        return newfd;
    }
    *dst = *src;
    sys_memzero(src, (uint32_t)sizeof(*src));
    return newfd;
}

int sys_fd_open(const char *path, uint32_t flags)
{
    int fd = -1;
    sys_file_t *files;
    sys_file_t *f = NULL;
    uint32_t size = 0;
    uint32_t i;
    int is_dir = 0;
    int exists;
    int writable = (flags & (SYS_O_WRONLY | SYS_O_RDWR)) != 0;
    char dummy = 0;

    if (!path || (uint32_t)strlen(path) >= FS_PATH_CAP) return -1;
    files = sys_fd_current_files(1);
    if (!files) return -1;
    for (i = 3; i < SYS_MAX_FDS; ++i) {
        if (!files[i].used) { fd = (int)i; f = &files[fd]; break; }
    }
    if (!f) return -1;

    exists = fs_stat_path(path, &size, &is_dir);
    if (exists && is_dir) return -1;
    if (!exists && !(flags & SYS_O_CREAT)) return -1;
    if (!exists || ((flags & SYS_O_TRUNC) && writable)) {
        if (!fs_write_file_full(path, &dummy, 0)) return -1;
        size = 0;
    }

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

int sys_pipe_create_fds(int fds[2])
{
    int rfd = -1, wfd = -1, i;
    int pipe_id;
    sys_file_t *files;

    if (!fds)
        return -1;
    files = sys_fd_current_files(1);
    if (!files)
        return -1;
    for (i = 3; i < SYS_MAX_FDS; i++) {
        if (!files[i].used) {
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
    sys_memzero(&files[rfd], sizeof(files[rfd]));
    sys_memzero(&files[wfd], sizeof(files[wfd]));
    files[rfd].used = 1;
    files[rfd].pipe_id = pipe_id;
    files[rfd].pipe_dir = 1;
    files[wfd].used = 1;
    files[wfd].pipe_id = pipe_id;
    files[wfd].pipe_dir = 2;
    fds[0] = rfd;
    fds[1] = wfd;
    return 0;
}

int sys_fd_read(int fd, void *buffer, uint32_t count)
{
    sys_file_t *f = sys_fd_get(fd);
    uint32_t n;

    if (!f || !buffer) return -1;
    if (count == 0) return 0;
    if (f->pipe_dir == 1) {
        uint8_t tmp[IPC_PIPE_BUF];
        uint32_t want = count < sizeof(tmp) ? count : (uint32_t)sizeof(tmp);
        int r;
        if (!is_user_ptr_writable(buffer, want))
            return -1;
        r = ipc_pipe_read(f->pipe_id, tmp, want);
        if (r <= 0)
            return r;
        if (copy_to_user((uintptr_t)buffer, tmp, (uint32_t)r) != 0)
            return -1;
        return r;
    }
    if (f->pipe_dir != 0) return -1;
    if (f->writable && !(f->flags & SYS_O_RDWR)) return -1;
    if (f->pos >= f->size) return 0;
    n = f->size - f->pos;
    if (n > count) n = count;
    if (sys_copy_to_user_large((uintptr_t)buffer, f->data + f->pos, n) != 0)
        return -1;
    f->pos += n;
    return (int)n;
}

int sys_fd_write(int fd, const void *buffer, uint32_t count)
{
    sys_file_t *f = sys_fd_get(fd);
    uint32_t new_size;

    if (!f || !buffer) return -1;
    if (f->pipe_dir == 2) {
        uint32_t off = 0;
        uint8_t tmp[IPC_PIPE_BUF];
        while (off < count) {
            uint32_t chunk = count - off;
            int w;
            if (chunk > sizeof(tmp))
                chunk = (uint32_t)sizeof(tmp);
            if (copy_from_user(tmp, (uintptr_t)buffer + off, chunk) != 0)
                return off ? (int)off : -1;
            w = ipc_pipe_write(f->pipe_id, tmp, chunk);
            if (w < 0)
                return off ? (int)off : -1;
            if (w == 0)
                return (int)off;
            off += (uint32_t)w;
            if ((uint32_t)w < chunk)
                return (int)off;
        }
        return (int)off;
    }
    if (f->pipe_dir != 0) return -1;
    if (!f->writable) return -1;
    if (count == 0) return 0;
    if (f->flags & SYS_O_APPEND) f->pos = f->size;
    if (f->pos > 0xFFFFFFFFu - count) return -1;
    new_size = f->pos + count;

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
    if (sys_copy_from_user_large(f->data + f->pos,
                                 (uintptr_t)buffer, count) != 0)
        return -1;
    f->pos = new_size;
    if (new_size > f->size) f->size = new_size;
    f->dirty = 1;
    return (int)count;
}

int sys_fd_close_in(sys_file_t *files, int fd)
{
    sys_file_t *f;
    char dummy = 0;
    int ok = 1;

    if (!files)
        return (fd >= 0 && fd <= 2) ? 0 : -1;
    if (fd < 0 || fd >= SYS_MAX_FDS)
        return -1;
    f = &files[fd];
    if (!f->used)
        return (fd >= 0 && fd <= 2) ? 0 : -1;
    if (f->pipe_dir != 0) {
        int r = f->pipe_dir == 1 ? ipc_pipe_close_read(f->pipe_id)
                                 : ipc_pipe_close_write(f->pipe_id);
        sys_memzero(f, sizeof(*f));
        return r == 0 ? 0 : -1;
    }
    if (f->dirty)
        ok = fs_write_file_full(f->path, f->data ? f->data : &dummy, f->size);
    kfree(f->data);
    sys_memzero(f, sizeof(*f));
    return ok ? 0 : -1;
}

int sys_fd_close(int fd)
{
    if (fd >= 0 && fd <= 2 && !sys_fd_is_used(fd))
        return 0;
    return sys_fd_close_in(sys_fd_current_files(0), fd);
}

void sys_fd_cleanup_pid(int pid)
{
    int i;

    if (pid <= 0)
        return;
    for (i = 0; i < PROC_MAX; i++) {
        sys_fd_table_t *t = &g_fd_tables[i];
        if (!t->used || t->pid != pid)
            continue;
        if (t->files) {
            int fd;
            for (fd = 0; fd < SYS_MAX_FDS; fd++) {
                if (t->files[fd].used)
                    (void)sys_fd_close_in(t->files, fd);
            }
            kfree(t->files);
            t->files = NULL;
        }
        t->used = 0;
        t->pid = 0;
        return;
    }
}

void sys_fd_cleanup_current(void)
{
    sys_fd_cleanup_pid(proc_current_pid());
}

int sys_fd_fork(int parent_pid, int child_pid)
{
    sys_file_t *pf = sys_fd_files_for(parent_pid, 0);
    sys_file_t *cf;
    int i, j;

    if (!pf)
        return 0;
    cf = sys_fd_files_for(child_pid, 1);
    if (!cf)
        return -1;
    for (i = 0; i < SYS_MAX_FDS; i++) {
        sys_file_t *s = &pf[i];
        sys_file_t *d = &cf[i];
        if (!s->used)
            continue;
        if (s->pipe_dir != 0) {
            if (ipc_pipe_dup(s->pipe_id, s->pipe_dir) != 0) {
                sys_fd_cleanup_pid(child_pid);
                return -1;
            }
            *d = *s;
            d->data = NULL;
        } else if (s->data && s->size) {
            char *copy = (char *)kmalloc(s->size);
            uint32_t k;
            if (!copy) {
                sys_fd_cleanup_pid(child_pid);
                return -1;
            }
            (void)j;
            for (k = 0; k < s->size; k++)
                copy[k] = s->data[k];
            *d = *s;
            d->data = copy;
        } else {
            *d = *s;
            d->data = NULL;
        }
    }
    return 0;
}

int sys_fd_seek(int fd, int32_t offset, uint32_t whence)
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

uint32_t sys_mmap(const struct sys_mmap_args *args)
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
    if ((args->prot & DELTA_PROT_WRITE) && (args->prot & DELTA_PROT_EXEC))
        return 0; /* W^X */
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

int sys_ioctl(int fd, int request, void *arg)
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
    if (request == DELTA_DEV_IOCTL_GET_INFO) {
        blockdev_info_t info;
        if (!arg || !is_user_ptr_writable(arg, sizeof(info)) ||
            devfs_device_ioctl(fd, request, &info) != 0 ||
            copy_to_user((uintptr_t)arg, &info, sizeof(info)) != 0)
            return -1;
        return 0;
    }
    return devfs_device_ioctl(fd, request, NULL);
}

/* Keyboard stdin for read(0): one call returns the bytes of the next key
 * event (an arrow key emits ESC [ X and any tail beyond count is kept in
 * pending for the next read). */
char sys_stdin_pending[8];
unsigned sys_stdin_pending_pos;
unsigned sys_stdin_pending_len;

int sys_stdin_read(char *dst, uint32_t count)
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

void sys_read_dir_cb(const char *name, uint32_t size, int is_dir, void *ctx)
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

