/* kernel.c — deltaos: простая 64-битная ОС для x86_64 */
#include <stdint.h>
#include <stdbool.h>

#include <boot/bootinfo.h>

#include "drivers/video/vga.h"
#include "drivers/video/font.h"
#include "gdt.h"
#include "tss.h"
#include "kstack.h"
#include "idt.h"
#include "syscall.h"
#include "shell.h"
#include "status.h"
#include "version.h"
#include "panic.h"
#include "physmem.h"
#include "cache.h"
#include "elf.h"
#include "vmem.h"
#include "heap.h"
#include "exceptions.h"
#include "printk.h"
#include "pic.h"
#include "timer.h"
#include "sched.h"
#include "smp.h"
#include "lapic.h"
#include "ioapic.h"
#include "ap.h"
#include "process.h"
#include "thread.h"
#include "ipc.h"
#include "driver.h"
#include "hal.h"
#include "usrdrv.h"
#include "lcompat.h"
#include "lcompat_types.h"
#include "drm.h"
#include "drm_lease.h"
#include "rescue.h"
#include "drm_fence.h"
#include "driver_event.h"
#include "meteorit_perf.h"
#include "driverpkg.h"
#include "drivers/filesystem/vfs.h"
#include "drivers/filesystem/devfs.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/fs.h"
#include "input/keyboard/keyboard.h"
#include "input/keyboard/ps2.h"
#include "input/mouse/mouse.h"
#include "input.h"
#include "drivers/usb/usb.h"
#include "drivers/acpi/acpi.h"
#include "drivers/rtc/rtc.h"
#include "vbe.h"
#include "bootconsole.h"
#include "runtime_stack.h"

extern char _bootstrap_stack_end;

/* Мост кучи к физическому аллокатору: paging identity-картит память,
 * поэтому виртуальный адрес страницы совпадает с физическим. */
static void *heap_kernel_alloc_pages(void *ud, uint32_t count)
{
    uint64_t phys;

    (void)ud;
    phys = alloc_pages(count);
    return phys ? (void *)(uintptr_t)phys : NULL;
}

static void heap_kernel_free_pages(void *ud, void *page, uint32_t count)
{
    (void)ud;
    free_pages((uint64_t)(uintptr_t)page, count);
}


#define BOOT_SELFTEST_DISPLAY_MS 1500u

typedef struct {
    const char *name;
    int optional;
    int (*probe)(void);
} boot_stage_t;

static inline uint8_t boot_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void boot_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void boot_serial(const char *s)
{
    while (*s) {
        uint16_t port = 0x3F8;
        while (!(boot_inb(port + 5) & 0x20)) { }
        boot_outb(port, (uint8_t)*s++);
    }
}

static void boot_out(const char *s)
{
    /* Ранний boot-вывод — только через boot console (text VGA, без framebuffer) */
    boot_console_vputs(s, VGA_WHITE, VGA_BLACK);
    boot_serial(s);
}

static void boot_delay_ms(uint32_t ms)
{
    uint32_t start = timer_get_ticks();
    while ((uint32_t)(timer_get_ticks() - start) < ms)
        __asm__ volatile("pause");
}

/* GFX-004: распарсить static test pattern ("gfx_test" или
 * "gfx_test=<mode>"). Вызывается один раз после готовности графики.
 * mode_out: 0=fill, 1=vbars, 2=hbars, 3=checkerboard, 4=border,
 *           5=rgb, 6=composite (по умолчанию). Возвращает 1 если запрошен. */
/* GFX-004 static image mode: рисует pattern, сохраняет параметры
 * framebuffer рядом с результатом и останавливает систему (без WM
 * и анимаций). Не возвращается (halt). */
static void boot_gfx_test_static(const boot_info_t *bi, uint32_t mode)
{
    uint64_t fb_base = (uint64_t)bi->fb.addr | ((uint64_t)bi->fb_addr_hi << 32);
    char buf[512];
    vga_draw_diag_pattern(mode);
    klog_print(KLOG_INFO,
               "[video] gfx_test: drawing static image, mode=%u\n", mode);
    klog_print(KLOG_INFO,
               "[video] gfx_test: params framebuffer: base=0x%llx w=%u h=%u pitch=%u bpp=%u format=%s\n",
               (unsigned long long)fb_base, bi->fb.width, bi->fb.height,
               bi->fb.pitch, bi->fb.bpp,
               bi->fb.bpp == 8u ? "8-bit palette"
                                  : (bi->fb_format == 1u
                                     ? "XBGR8888_LE" : "XRGB8888_LE"));
    /* Параметры также в serial-лог — канал, который захватывает ранний boot-harness. */
    ksnprintf(buf, sizeof(buf),
              "[video] gfx_test: drawing static image, mode=%u\n", mode);
    boot_serial(buf);
    ksnprintf(buf, sizeof(buf),
              "[video] gfx_test: params framebuffer: base=0x%llx w=%u h=%u pitch=%u bpp=%u format=%s\n",
              (unsigned long long)fb_base, bi->fb.width, bi->fb.height,
              bi->fb.pitch, bi->fb.bpp,
              bi->fb.bpp == 8u ? "8-bit palette"
                                 : (bi->fb_format == 1u
                                    ? "XBGR8888_LE" : "XRGB8888_LE"));
    boot_serial(buf);
    /* Статический режим: нет WM, нет анимаций — остановка до конца */
    for (;;) __asm__ volatile("cli; hlt");
}

static int boot_gfx_test_mode(const boot_info_t *bi, uint32_t *mode_out)
{
    const char *cmd;
    char buf[256];
    unsigned i = 0;

    if (!bi || bi->magic != BOOTINFO_MAGIC || bi->cmdline_ptr == 0u)
        return 0;
    if (bi->cmdline_ptr < 0x1000u || bi->cmdline_ptr >= 0x100000u)
        return 0;
    cmd = (const char *)(uintptr_t)bi->cmdline_ptr;
    while (i + 1u < sizeof(buf) && cmd[i]) {
        buf[i] = cmd[i];
        i++;
    }
    buf[i] = '\0';

    /* Поиск токена "gfx_test" или "gfx_test=<mode>" в пробелах. */
    const char *s = buf;
    while (*s) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
            s++;
        if (!*s)
            break;
        const char *start_tok = s;
        while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != '\0')
            s++;
        unsigned len = (unsigned)(s - start_tok);
        const char *word = "gfx_test";
        unsigned wlen = 0;
        while (word[wlen]) wlen++;
        /* Токен начинается с "gfx_test" */
        if (len < wlen)
            continue;
        unsigned k;
        int match = 1;
        for (k = 0; k < wlen; k++)
            if (start_tok[k] != word[k]) { match = 0; break; }
        if (!match)
            continue;
        /* Точное совпадение: режим по умолчанию — composite (6) */
        if (len == wlen) {
            *mode_out = 6u;
            return 1;
        }
        /* "gfx_test=<mode>" */
        if (len > wlen + 1u && start_tok[wlen] == '=') {
            unsigned mode = 0;
            unsigned j;
            int ok = 1;
            for (j = wlen + 1u; j < len; j++) {
                char c = start_tok[j];
                if (c < '0' || c > '9') { ok = 0; break; }
                mode = mode * 10u + (unsigned)(c - '0');
                if (mode > 6u) { ok = 0; break; }
            }
            if (ok && j == len) {
                *mode_out = mode;
                return 1;
            }
        }
    }
    return 0;
}

static int boot_probe_memory(void)
{
    uint64_t pages;
    volatile uint64_t *words;

    if (!physmem_ready() || physmem_installed_bytes() == 0 ||
        physmem_free_pages() == 0)
        return 1;
    pages = alloc_pages(2);
    if (!pages || (pages & (PHYS_PAGE_SIZE - 1u)))
        return 1;
    words = (volatile uint64_t *)(uintptr_t)pages;
    words[0] = 0x123456789ABCDEF0ULL;
    words[1023] = 0x0FEDCBA987654321ULL;
    if (words[0] != 0x123456789ABCDEF0ULL ||
        words[1023] != 0x0FEDCBA987654321ULL) {
        free_pages(pages, 2);
        return 1;
    }
    free_pages(pages, 2);
    return 0;
}

static int boot_probe_paging(void)
{
    vm_space_t *space = vmem_current_space();
    uint64_t phys = 0;
    uint32_t flags = 0;
    uintptr_t stack_addr = (uintptr_t)&space;

    if (!vmem_ready() || !vmem_paging_enabled() || !space)
        return 1;
    if (vm_mapped_pages(space) == 0)
        return 1;
    if (!vm_translate(space, stack_addr, &phys, &flags) ||
        phys == 0 || !(flags & VM_PAGE_PRESENT))
        return 1;
    return 0;
}

static int boot_probe_heap(void)
{
    char *p;
    char *q;
    kmem_cache_t *pool;
    void *obj;

    if (!heap_ready())
        return 1;
    p = (char *)kmalloc(64);
    if (!p || heap_object_size(p) < 64) {
        if (p)
            kfree(p);
        return 1;
    }
    p[0] = 0x5A;
    p[63] = (char)0xA5;
    if (p[0] != 0x5A || p[63] != (char)0xA5) {
        kfree(p);
        return 1;
    }
    q = (char *)krealloc(p, 900);
    if (!q) {
        kfree(p);
        return 1;
    }
    if (q[0] != 0x5A || q[63] != (char)0xA5 ||
        heap_object_size(q) < 900) {
        kfree(q);
        return 1;
    }
    kfree(q);

    pool = kmem_cache_create("boottest", 48);
    if (!pool)
        return 1;
    obj = kmem_cache_alloc(pool);
    if (!obj) {
        kmem_cache_destroy(pool);
        return 1;
    }
    ((char *)obj)[0] = 0x3C;
    kmem_cache_free(pool, obj);
    kmem_cache_destroy(pool);
    return 0;
}

static int boot_probe_exceptions(void)
{
    if (exc_stack_low() == 0 || exc_stack_high() <= exc_stack_low())
        return 1;
    if (!exc_stack_canary_intact())
        return 1;
    if (vmem_paging_enabled() && !exc_guard_page_active())
        return 1;
    return 0;
}

static int boot_probe_smp(void)
{
    if (smp_cpu_count() < 1 || smp_online_count() < 1)
        return 1;
    if (smp_present_count() < smp_cpu_count())
        return 1;
    if (smp_cpu_count() > SMP_MAX_CPUS)
        return 1;
    return 0;
}

static int boot_probe_scheduler(void)
{
    if (sched_cpu_count() < 1 || sched_task_count() < 1)
        return 1;
    if (sched_current_id() < 1)
        return 1;
    if (sched_current_cpu() < 0 ||
        sched_current_cpu() >= sched_cpu_count())
        return 1;
    return 0;
}

static int boot_probe_processes(void)
{
    if (proc_count() < 1)
        return 1;
    if (!proc_find(PROC_PID_INIT))
        return 1;
    if (proc_current_pid() != PROC_PID_INIT)
        return 1;
    return 0;
}

static int boot_thread_worker(void *arg)
{
    (void)arg;
    return 0;
}

static int boot_probe_threads(void)
{
    int tid;
    int status = -1;
    thread_mutex_t mutex;
    thread_sem_t sem;

    thread_mutex_init(&mutex);
    if (thread_mutex_trylock(&mutex) != 0)
        return 1;
    if (thread_mutex_trylock(&mutex) == 0) {
        thread_mutex_unlock(&mutex);
        return 1;
    }
    thread_mutex_unlock(&mutex);
    if (thread_mutex_trylock(&mutex) != 0)
        return 1;
    thread_mutex_unlock(&mutex);

    thread_sem_init(&sem, 1);
    if (thread_sem_trywait(&sem) != 0)
        return 1;
    if (thread_sem_trywait(&sem) == 0)
        return 1;
    thread_sem_post(&sem);
    if (thread_sem_trywait(&sem) != 0)
        return 1;

    tid = kthread_create("boottest", boot_thread_worker, NULL,
                         SCHED_PRIO_DEFAULT);
    if (tid <= 0)
        return 1;
    if (kthread_join(tid, &status) != 0)
        return 1;
    return status == 0 ? 0 : 1;
}

static int boot_probe_ipc(void)
{
    char in = 'Q';
    char out = 0;
    int id = ipc_pipe_create();

    if (id < 1)
        return 1;
    if (ipc_pipe_write(id, &in, 1) != 1) {
        ipc_pipe_close_read(id);
        ipc_pipe_close_write(id);
        return 1;
    }
    if (ipc_pipe_read(id, &out, 1) != 1 || out != in) {
        ipc_pipe_close_read(id);
        ipc_pipe_close_write(id);
        return 1;
    }
    if (ipc_pipe_close_read(id) != 0)
        return 1;
    if (ipc_pipe_close_write(id) != 0)
        return 1;
    return 0;
}

static int boot_probe_timer(void)
{
    uint32_t start = timer_get_ticks();
    uint32_t i;

    for (i = 0; i < 200000u; i++) {
        (void)boot_inb(0x61);
        if (timer_get_ticks() != start)
            return 0;
    }
    return 1;
}

static int boot_probe_rtc(void)
{
    rtc_datetime_t dt;

    if (!rtc_read_datetime(&dt))
        return 1;
    if (dt.year < 1970 || dt.year > 2099)
        return 1;
    if (dt.month < 1 || dt.month > 12)
        return 1;
    if (dt.day < 1 || dt.day > 31)
        return 1;
    if (dt.hour > 23 || dt.minute > 59 || dt.second > 59)
        return 1;
    return 0;
}

static int boot_probe_acpi(void)
{
    if (!acpi_available() || acpi_pm1a_cnt_port() == 0)
        return 2;
    return 0;
}

static int boot_probe_keyboard(void)
{
    return keyboard_init() ? 0 : 1;
}

static int boot_probe_mouse(void)
{
    return mouse_present() ? 0 : 2;
}

static int boot_probe_usb(void)
{
    return usb_ready() ? 0 : 1;
}

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) boot_idtr_t;

typedef struct {
    uint16_t off_lo;
    uint16_t sel;
    uint8_t ist;
    uint8_t type;
    uint16_t off_mid;
    uint32_t off_hi;
    uint32_t zero;
} __attribute__((packed)) boot_idt_gate_t;

static int boot_idt_gate_valid(unsigned vector)
{
    boot_idtr_t idtr;
    const boot_idt_gate_t *gate;
    uint64_t handler;

    __asm__ volatile("sidt %0" : "=m"(idtr));
    if ((uint32_t)idtr.limit < vector * 16u + 15u)
        return 0;
    gate = (const boot_idt_gate_t *)(uintptr_t)(idtr.base + vector * 16u);
    if (gate->sel != 0x08 || !(gate->type & 0x80u))
        return 0;
    handler = (uint64_t)gate->off_lo |
              ((uint64_t)gate->off_mid << 16) |
              ((uint64_t)gate->off_hi << 32);
    return handler != 0;
}

static int boot_probe_interrupts(void)
{
    if (!boot_idt_gate_valid(0) || !boot_idt_gate_valid(14) ||
        !boot_idt_gate_valid(32))
        return 1;
    if (boot_inb(0x21) & 0x01u)
        return 1;
    return 0;
}

static int boot_probe_syscall(void)
{
    boot_idtr_t idtr;
    const boot_idt_gate_t *gate;

    if (syscall_selftest() != 0)
        return 1;
    /* Вектор 0x80 больше не точка входа из ring3: он должен оставаться
     * DPL0-стабом, чтобы старые программы не обходили syscall-ABI. */
    __asm__ volatile("sidt %0" : "=m"(idtr));
    if ((uint32_t)idtr.limit < 0x80u * 16u + 15u)
        return 1;
    gate = (const boot_idt_gate_t *)(uintptr_t)(idtr.base + 0x80u * 16u);
    if ((gate->type & 0x60u) != 0u)
        return 1;
    return 0;
}

static int boot_probe_block(void)
{
    uint8_t sector[BLOCK_SECTOR_SIZE];
    unsigned slot = block_boot_slot();

    if (slot >= BLOCK_DRIVE_COUNT || !block_present(slot))
        return 1;
    if (block_sector_count(slot) == 0)
        return 1;
    if (!block_read(slot, 0, sector))
        return 1;
    return 0;
}

static int boot_probe_vfs(void)
{
    fs_volume_stat_t vs;
    unsigned boot;

    if (vfs_mount_count() < 3)
        return 1;
    if (!vfs_is_directory("/disks") || !vfs_is_directory("/dev"))
        return 1;
    boot = fs_get_cur_drive();
    if (!fs_volume_stat(boot, 0, &vs) || vs.sectors == 0)
        return 1;
    return 0;
}

static int boot_probe_devfs(void)
{
    char byte = 'x';
    char buf[1];
    char zeros[4] = { 1, 2, 3, 4 };
    int fd;
    int i;
    hal_device_t *hdev;

    fd = devfs_device_open("/dev/null", 2);
    if (fd < 0)
        return 1;
    if (devfs_device_write(fd, &byte, 1) != 1) {
        devfs_device_close(fd);
        return 1;
    }
    if (devfs_device_read(fd, buf, 1) != 0) {
        devfs_device_close(fd);
        return 1;
    }
    if (devfs_device_close(fd) != 0)
        return 1;

    fd = devfs_device_open("/dev/zero", 0);
    if (fd < 0)
        return 1;
    if (devfs_device_read(fd, zeros, sizeof(zeros)) != (int)sizeof(zeros)) {
        devfs_device_close(fd);
        return 1;
    }
    for (i = 0; i < (int)sizeof(zeros); i++) {
        if (zeros[i] != 0) {
            devfs_device_close(fd);
            return 1;
        }
    }
    if (devfs_device_close(fd) != 0)
        return 1;

    if (!hal_ready() || hal_device_count() < 2 ||
        !hal_device_is_registered("/dev/null") ||
        !hal_device_is_registered("/dev/zero"))
        return 1;

    hdev = hal_device_open_flags("/dev/null", SYS_O_RDWR);
    if (!hdev)
        return 1;
    if (hal_device_write(hdev, &byte, 1) != 1 ||
        hal_device_read(hdev, buf, 1) != 0 ||
        hal_device_ioctl(hdev, DELTA_DEV_IOCTL_FLUSH, NULL) != 0) {
        hal_device_close(hdev);
        return 1;
    }
    hal_device_close(hdev);

    hdev = hal_device_open("/dev/zero");
    if (!hdev)
        return 1;
    for (i = 0; i < (int)sizeof(zeros); i++)
        zeros[i] = (char)0xFF;
    if (hal_device_read(hdev, zeros, sizeof(zeros)) != (int)sizeof(zeros)) {
        hal_device_close(hdev);
        return 1;
    }
    for (i = 0; i < (int)sizeof(zeros); i++) {
        if (zeros[i] != 0) {
            hal_device_close(hdev);
            return 1;
        }
    }
    hal_device_close(hdev);
    return 0;
}

static int boot_probe_fonts(void)
{
    int latin = font_load_file("/system/fonts/latin.dfnt");
    int cyrillic = font_load_file("/system/fonts/cyrillic.dfnt");
    int symbols = font_load_file("/system/fonts/symbols.dfnt");
    int emoji = font_load_file("/system/fonts/emoji.dfnt");

    klog_print(KLOG_INFO,
               "[font] latin=%d cyrillic=%d symbols=%d emoji=%d loaded=%u files=%u builtin=%u cell=%ux%u\n",
               latin, cyrillic, symbols, emoji, font_glyph_count(), font_file_count(),
               font_builtin_count(), font_cell_w(), font_cell_h());
    return (latin && cyrillic && symbols) ? 0 : 2;
}

static int boot_probe_drivers(void)
{
    int id = driver_load("nullchar");

    if (id <= 0)
        return 1;
    if (!driver_active(id) || driver_count() < 1) {
        driver_unload(id);
        return 1;
    }
    if (driver_unload(id) != 0)
        return 1;
    if (!usrdrv_ready() || !lcompat_ready() || !lcompat_types_ready())
        return 1;
    {
        linuxk_alsa_info_t ai;
        linuxk_alsa_params_t ap;
        linuxk_netdev_info_t ni;
        linuxk_netdev_stats_t ns;
        uint8_t pkt[4] = { 1, 2, 3, 4 };
        uint8_t rx[4];

        if (!linuxk_alsa_info("sndnull", &ai) ||
            !linuxk_netdev_info("lo", &ni))
            return 1;
        ap.rate = 48000u;
        ap.channels = 2u;
        ap.format = LINUXK_ALSA_FMT_S16_LE;
        ap.period_bytes = 1024u;
        ap.buffer_bytes = 4096u;
        if (linuxk_alsa_open("sndnull", 2) != 0 ||
            linuxk_alsa_set_params("sndnull", &ap) != 0 ||
            linuxk_alsa_trigger("sndnull", 1) != 0 ||
            linuxk_alsa_write("sndnull", "abcd", 4) != 4 ||
            linuxk_alsa_read("sndnull", rx, 4) != 4 || rx[0] != 0 ||
            linuxk_alsa_close("sndnull") != 0)
            return 1;
        if (linuxk_netdev_open("lo") != 0 ||
            linuxk_netdev_send("lo", pkt, 4) != 0 ||
            linuxk_netdev_receive("lo", rx, 4) != 4 || rx[3] != 4 ||
            !linuxk_netdev_stats("lo", &ns) ||
            ns.tx_packets < 1u || ns.rx_packets < 1u ||
            linuxk_netdev_stop("lo") != 0)
            return 1;
    }
    (void)driverpkg_load_boot();
    /* Подсистема логирования действий должна работать до запуска
     * delta-driver, чтобы в журнал попадали загрузка драйверов и их
     * дочерние процессы (deltaInit -> log_system.elf; deltaInit ->
     * delta-driver.elf -> драйверы). deltaInit переиспользует этот
     * экземпляр, если он уже запущен. */
    {
        uint32_t lsize = 0;
        int ldir = 0;
        if (fs_stat_path("/system/bin/log_system.elf", &lsize, &ldir) &&
            !ldir) {
            int lpid = proc_spawn_elf_from(PROC_PID_INIT,
                                           "/system/bin/log_system.elf", 0);
            if (lpid > 0)
                klog_print(KLOG_INFO, "[log_system] early pid=%d\n", lpid);
        }
    }
    {
        uint32_t fsize = 0;
        int is_dir = 0;
        if (fs_stat_path("/system/bin/delta-driver.elf", &fsize, &is_dir) &&
            !is_dir) {
            elf_set_prog_args("autoload");
            if (elf_load_and_run("/system/bin/delta-driver.elf",
                                 fs_get_cur_drive()) != 0)
                klog_print(KLOG_WARNING,
                           "[delta-driver] autoload did not complete\n");
            {
                int hpid = proc_spawn_elf_from(PROC_PID_INIT,
                                               "/system/bin/delta-driver.elf",
                                               DRV_PKG_HOTPLUG_ARG);
                if (hpid > 0) {
                    usrdrv_reparent_all(hpid);
                    klog_print(KLOG_INFO,
                               "[delta-driver] hotplug watcher pid=%d\n",
                               hpid);
                }
                else
                    klog_print(KLOG_WARNING,
                               "[delta-driver] hotplug watcher failed\n");
            }
        }
    }
    return 0;
}

static const boot_stage_t boot_stages[] = {
    { "memory",       0, boot_probe_memory },
    { "paging",       0, boot_probe_paging },
    { "heap",         0, boot_probe_heap },
    { "exceptions",   0, boot_probe_exceptions },
    { "interrupts",   0, boot_probe_interrupts },
    { "smp",          0, boot_probe_smp },
    { "scheduler",    0, boot_probe_scheduler },
    { "processes",    0, boot_probe_processes },
    { "threads",      0, boot_probe_threads },
    { "ipc",          0, boot_probe_ipc },
    { "timer",        0, boot_probe_timer },
    { "rtc",          0, boot_probe_rtc },
    { "acpi",         1, boot_probe_acpi },
    { "keyboard",     0, boot_probe_keyboard },
    { "mouse",        1, boot_probe_mouse },
    { "usb",          1, boot_probe_usb },
    { "syscall",      0, boot_probe_syscall },
    { "block",        0, boot_probe_block },
    { "vfs",          0, boot_probe_vfs },
    { "devfs",        0, boot_probe_devfs },
    { "fonts",        1, boot_probe_fonts },
    { "drivers",      0, boot_probe_drivers },
};

static void boot_selftest_run(void)
{
    unsigned done = 0, failed = 0, skipped = 0;
    unsigned count = sizeof(boot_stages) / sizeof(boot_stages[0]);
    int timer_ok = 0;
    char line[128];

    vga_clear_screen();
    boot_out("=== DeltaOS Boot Self-Test ===\n");
    klog_append("=== DeltaOS Boot Self-Test ===\n");
    for (unsigned i = 0; i < count; i++) {
        const boot_stage_t *stage = &boot_stages[i];
        int rc = stage->probe();
        const char *tag;

        if (rc == 0) {
            tag = "[done]";
            done++;
            if (stage->probe == boot_probe_timer)
                timer_ok = 1;
        } else if (rc == 2 || (rc == 1 && stage->optional)) {
            tag = "[skip]";
            skipped++;
        } else {
            tag = "[fail]";
            failed++;
        }
        ksnprintf(line, sizeof(line), "%s load %s\n", tag, stage->name);
        boot_out(line);
        klog_append(line);
    }
    ksnprintf(line, sizeof(line),
              "BOOT SELF-TEST: %s (done=%u failed=%u skipped=%u)\n",
              failed ? "FAIL" : "PASS", done, failed, skipped);
    boot_out(line);
    klog_append(line);
    if (timer_ok)
        boot_delay_ms(BOOT_SELFTEST_DISPLAY_MS);
}

/* Точка входа из kernel/entry.asm (после настройки сегментов и стека) */
static void boot_runtime(boot_info_t *info);

int main(void)
{
    boot_info_t *info = (boot_info_t *)BOOT_INFO_ADDR;
    uint64_t fb_addr = 0;
    bool fb_deferred = false;

    /* Ранний boot console: text VGA без framebuffer, до любой инициализации
     * видео/памяти — отдельный слой от графического renderer'а (GFX-001). */
    boot_console_init();

    /* Собственная GDT ядра (ring0..ring3 + TSS64) и TSS CPU0 с RSP0
     * на верх boot-стека. Загружаем до IDT: все гейты используют селектор
     * ring0 code 0x08, который сохраняется в новой GDT. */
    gdt_init();
    tss_init((uint64_t)(uintptr_t)&_bootstrap_stack_end);
    /* SYS-002: после загрузки GDT (которая сбрасывает GS.base на 0)
     * включаем per-CPU GS для BSP. */
    {
        extern void percpu_init_bsp(void);
        percpu_init_bsp();
    }

    /* Полная IDT (исключения + IRQ) — до любого кода, который
     * может сгенерировать исключение. Прерывания при этом не включаем (sti): poll-ядро обходится без IRQ. */
    idt_init();

    /* Ранний printk/klog (пункт 1.1.4 TODO): debugcon работает уже сейчас,
     * до VGA, и переживает будущие падения в журнале (shell `dmesg`). */
    klog_init();
    klog_print(KLOG_INFO,
               "[gdt] ring0=0x%x/0x%x ring1=0x%x/0x%x ring2=0x%x/0x%x "
               "ring3=0x%x/0x%x tr=0x%x rsp0=0x%llx\n",
               GDT_SEL_RING0_CODE, GDT_SEL_RING0_DATA,
               GDT_SEL_RING1_CODE, GDT_SEL_RING1_DATA,
               GDT_SEL_RING2_CODE, GDT_SEL_RING2_DATA,
               GDT_SEL_RING3_CODE, GDT_SEL_RING3_DATA,
               tss_selector(0),
               (unsigned long long)tss_get_rsp0(0));
    font_init(); /* встроенный latin fallback; файлы .dfnt грузятся на этапе fonts */
    exc_init(); /* статистика исключений (1.3.2); границы стека — ниже, после vmem */
    klog_print(KLOG_INFO, "[boot] DeltaOS %s (early printk ready)\n",
               DELTA_OS_VERSION);
    if (info->magic == BOOTINFO_MAGIC) {
        fb_addr = (uint64_t)info->fb.addr |
                  ((uint64_t)info->fb_addr_hi << 32);
        klog_print(KLOG_INFO,
                   "[boot] boot_info ok: total_memory=%llu fb=%ux%u@%u "
                   "fb_addr=0x%llx rsdp=0x%x\n",
                   (unsigned long long)((uint64_t)info->total_memory |
                       ((uint64_t)info->total_memory_hi << 32)),
                   info->fb.width, info->fb.height,
                   info->fb.bpp, (unsigned long long)fb_addr, info->rsdp_addr);
    } else {
        klog_print(KLOG_WARNING,
                   "[boot] boot_info magic invalid (0x%x), text mode assumed\n",
                   info->magic);
    }

    /* MTRR/PAT: до первого обращения к framebuffer. На реальном железе
     * после сброса MTRRdefType.E=0 делает всю память UC; включаем default WB
     * для RAM, UC для reserved/MMIO и WC для framebuffer, плюс PAT WC. */
    cache_init();

    /* Если прошивка/загрузчик уже оставил framebuffer (UEFI GOP) — работаем
     * в графике сразу; BIOS-путь переключится ниже, после инициализации. */
    bool early_fb = false;
    if (info->magic == BOOTINFO_MAGIC &&
        fb_addr != 0 &&
        (info->fb.bpp == 8 || info->fb.bpp == 32) &&
        info->fb.width != 0 && info->fb.height != 0 &&
        info->fb.pitch != 0)
    {
        /* Загрузочная identity-карта покрывает только первые 4 ГиБ:
         * низкий framebuffer можно включить сразу, высокий — после
         * vmem_init(), когда он будет отображён в kernel page tables. */
        if (fb_addr < 0x100000000ULL) {
            vga_init_framebuffer((unsigned long long)fb_addr, info->fb.pitch,
                                 info->fb.width, info->fb.height,
                                 info->fb.bpp, info->fb_format);
            early_fb = true;
        } else {
            fb_deferred = true;
        }
    }

    /* Ранний vga_clear_screen()+vga_cursor_init()+status_init() после
     * инициализации framebuffer — двойная очистка/перерисовка, дающая
     * мерцание. Когда framebuffer недавно включён, достаточно status_init(). */
    if (!early_fb)
        vga_clear_screen();
    if (!early_fb)
        vga_cursor_init();
    status_init();

    /* Физическая память (TODO 1.2.1): bitmap-аллокатор по карте памяти
     * загрузчика. Метка 'Y' в debugcon — аллокатор готов и пробная
     * страница выделяется/освобождается; 'N' — карте нет/памяти нет. */
    {
        bool mem_ok = physmem_init();
        uint64_t probe = 0;

        if (mem_ok) {
            probe = alloc_page();
            if (probe != 0)
                free_page(probe);
            else
                mem_ok = false;
        }
        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)(mem_ok ? 'Y' : 'N')),
                         "Nd"((uint16_t)0xE9));
        if (mem_ok) {
            klog_print(KLOG_INFO, "[physmem] %u pages total, %u free\n",
                       physmem_total_pages(), physmem_free_pages());
        } else {
            print_string("Physical memory unavailable\n", VGA_RED,
                         COLOR_DEFAULT);
        }
    }

    /* Области фиксированных адресов ELF-загрузчика (0x400000..0x1000000
     * и scratch 0x1000000) резервируются до page tables и кучи: иначе
     * BSS программы затирает страницы таблиц, и обращение к framebuffer
     * даёт #PF. */
    elf_reserve_memory();

    /* Виртуальная память (TODO 1.2.2): строит таблицы страниц поверх
     * physmem, identity-картит низкую память/RAM/framebuffer и включает
     * paging 4 KiB; внутри — пробные map и CoW page fault. Метка 'V'
     * в debugcon — paging работает, 'v' — ядро живёт без него. */
    {
        bool vm_ok = vmem_init();

        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)(vm_ok ? 'V' : 'v')),
                         "Nd"((uint16_t)0xE9));
        if (vm_ok) {
            klog_print(KLOG_INFO,
                       "[vmem] paging on: pd=0x%x mapped=%u pages\n",
                       vmem_kernel_pd_phys(),
                       vm_mapped_pages(vmem_current_space()));
            (void)kstack_init();
            if (kstack_ready() && kstack_ist_ready()) {
                (void)tss_set_ist(0, 1, kstack_ist_top(KSTACK_IST_DF));
                (void)tss_set_ist(0, 2, kstack_ist_top(KSTACK_IST_NMI));
                (void)tss_set_ist(0, 3, kstack_ist_top(KSTACK_IST_MC));
                idt_configure_ist();
                klog_print(KLOG_INFO,
                           "[ist] configured IST1=#DF IST2=#NMI IST3=#MC "
                           "(%u KiB each)\n",
                           KSTACK_IST_STACK_SIZE >> 10);
            }
            if (fb_deferred) {
                vga_init_framebuffer((unsigned long long)fb_addr, info->fb.pitch,
                                     info->fb.width, info->fb.height,
                                     info->fb.bpp, info->fb_format);
                vga_cursor_init();
                status_init();
                fb_deferred = false;
            }
        } else {
            print_string("Virtual memory unavailable (paging off)\n",
                         VGA_RED, COLOR_DEFAULT);
            klog_print(KLOG_WARNING,
                       "[vmem] paging unavailable, running without it\n");
        }
    }

    /* Обработка исключений и защита стека (TODO 1.3.2): границы стека из
     * линкерных символов, canary по его низу, guard-страница под ним
     * снимается с карты (если paging включён выше). Метка 'E' в debugcon. */
    {
        exc_init_kernel_stack();

        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)'E'),
                         "Nd"((uint16_t)0xE9));
    }

    /* Куча ядра (TODO 1.2.3): slab-аллокатор поверх physmem. Метка 'H'
     * в debugcon — heap готов, kmalloc/kzalloc/krealloc/kfree и
     * собственный memory pool проходят пробу; 'h' — нет. */
    {
        heap_ops_t ops;
        heap_stats_t stats;
        bool heap_ok;

        ops.ud = NULL;
        ops.alloc_pages = heap_kernel_alloc_pages;
        ops.free_pages = heap_kernel_free_pages;
        heap_ok = heap_init(&ops);

        if (heap_ok) {
            char *a = (char *)kmalloc(64);
            char *b = (char *)kzalloc(300);
            char *c;
            kmem_cache_t *pool;

            heap_ok = a && b && b[0] == 0 && b[299] == 0 &&
                      heap_object_size(a) >= 64 && heap_object_size(b) >= 300;
            if (heap_ok) {
                a[0] = 0x5A;
                c = (char *)krealloc(a, 900);
                heap_ok = c && c[0] == 0x5A;
                a = c;
            }
            if (a)
                kfree(a);
            if (b)
                kfree(b);

            pool = kmem_cache_create("probe-pool", 48);
            if (pool) {
                void *p = kmem_cache_alloc(pool);
                heap_ok = heap_ok && p != NULL;
                if (p)
                    kmem_cache_free(pool, p);
                kmem_cache_destroy(pool);
            } else {
                heap_ok = false;
            }
        }

        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)(heap_ok ? 'H' : 'h')),
                         "Nd"((uint16_t)0xE9));
        if (heap_ok) {
            heap_get_stats(&stats);
            klog_print(KLOG_INFO,
                       "[heap] slab allocator on: %u slabs, %u/%u objects, "
                       "%u/%u bytes\n",
                       stats.slabs, stats.objects_used, stats.objects_total,
                       stats.bytes_used, stats.bytes_total);
        } else {
            print_string("Kernel heap unavailable\n", VGA_RED,
                         COLOR_DEFAULT);
            klog_print(KLOG_WARNING,
                       "[heap] slab allocator unavailable\n");
        }
    }

    /* klog: после slab-кучи переезжаем на большой буфер (32 KiB), чтобы
     * `dmesg` содержал полный журнал загрузки и работы программ. */
    {
        char *klog_buf = (char *)kmalloc(32768u);
        if (klog_buf)
            klog_set_storage(klog_buf, 32768u);
    }
    /* Runtime-стек: после paging/кучи переключаемся на heap-backed
     * стек boot/idle-нити asm-trampoline'ом. Если аллокация или
     * переключение не удалось — остаёмся на bootstrap-стеке (legacy). */
    if (rt_stack_init() == 0) {
        /* exc-bounds и TSS RSP0 — под runtime-стек. */
        exc_init_kernel_stack();
        (void)tss_set_rsp0(0, rt_stack_top());
        rt_stack_switch(rt_stack_top(), (void (*)(void *))boot_runtime, info);
        /* unreachable на успехе */
    }
    /* legacy-путь: bootstrap-стек */
    boot_runtime(info);
    return 0;
}

static void kernel_idle_task(void *arg)
{
    (void)arg;
    /* Задача-простой: её тики учитываются как idle, а HLT отпускает CPU
     * (в т.ч. под TCG/VirtualBox), когда все остальные задачи заблокированы. */
    sched_set_waiting(1);
    for (;;) {
        proc_release_deferred_vms();
        __asm__ volatile("sti; hlt");
    }
}

static void boot_runtime(boot_info_t *info)
{
    vga_scrollback_init();

    /* SMP-топология (пункт 1.4.3): CPU из ACPI MADT/CPUID; per-CPU
     * планировщик инициализируется до включения таймерных прерываний.
     * До старта AP новые задачи привязаны к BSP; после handshake и
     * self-test маска по умолчанию расширяется на все CPU. */
    {
        int cpu_count = smp_init();
        sched_configure_cpus(cpu_count);
        sched_init();
        sched_set_default_affinity(0x1u);
        proc_init();
        thread_init();
        ipc_init();
        klog_print(KLOG_INFO,
                   "[smp] cpus=%d hw=%d madt=%d apic=0x%x BSP-only\n",
                   smp_cpu_count(), smp_hw_count(), smp_madt_found(),
                   smp_apic_base());
    }

    /* PIC (пункт 1.3.1 TODO): настраиваем 8259A, включаем IRQ0 (таймер). */
    pic_init();
    timer_init();

    /* ACPI: PM1a_CNT/EVT и SCI IRQ (обычно IRQ9) нужны для обработки
     * кнопки питания/сигнала выключения из VirtualBox/QEMU и до запуска
     * shell; BSOD тоже опрашивает PM1a_EVT напрямую. */
    (void)acpi_init();
    acpi_install_irq();

    /* Включаем прерывания (sti) — IDT уже инициализирована, обработчики IRQ готовы. */
    __asm__ volatile("sti");
    meteorit_perf_init(); /* этап 0: baseline-тайминги Meteorit в COM1 */
    rescue_init();        /* 6.1.4: rescue-флаг boot cmdline для fallback-консоли */
    drm_lease_init();     /* этап 1: эксклюзивный DRM-lease и boot/rescue-исключение */
    drm_fence_init();
    driver_event_init();

    /* Отладочный маркер debugcon: 'I' — обработчики прерываний инициализированы */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'I'), "Nd"((uint16_t)0xE9));

    keyboard_init();
    if (mouse_init())
        klog_print(KLOG_INFO, "[mouse] PS/2 mouse ready, cursor centered\n");
    else
        klog_print(KLOG_WARNING, "[mouse] PS/2 mouse not detected\n");
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'u'), "Nd"((uint16_t)0xE9));
    usb_init(); /* UHCI + HID boot keyboard, если контроллер есть */
    input_init(); /* 4.3.1: evdev-устройства /dev/input/event* */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'U'), "Nd"((uint16_t)0xE9));

    syscall_init(); /* MSR STAR/LSTAR/FMASK: syscall/sysret для ELF-программ */
    {
        /* Загрузочный носитель из boot_info: при загрузке с CD и
         * подключённом HDD томом по умолчанию должен быть CD. Если
         * загрузчик положил ISO в RAM (Ventoy/GRUB), он становится
         * загрузочным CD-томом независимо от root_dev. */
        uint64_t rd_base = (uint64_t)info->ramdisk_addr_lo |
                           ((uint64_t)info->ramdisk_addr_hi << 32);
        unsigned root = BOOT_ROOT_KIND(info->root_dev);
        unsigned root_kind = BLOCK_BOOT_UNKNOWN;
        unsigned root_number = BOOT_ROOT_NUMBER(info->root_dev);
        if (root == BOOT_ROOT_FLOPPY) root_kind = BLOCK_BOOT_FLOPPY;
        else if (root == BOOT_ROOT_HDD) root_kind = BLOCK_BOOT_HDD;
        else if (root == BOOT_ROOT_CD) root_kind = BLOCK_BOOT_CD;
        if (rd_base != 0 && info->ramdisk_size != 0)
            root_kind = BLOCK_BOOT_CD;
        block_init(root_kind, root_number);
        if (rd_base != 0 && info->ramdisk_size != 0) {
            if (!block_register_ramdisk(rd_base, info->ramdisk_size))
                klog_print(KLOG_WARNING,
                           "[block] boot ISO ramdisk registration failed\n");
        }
    }
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'b'), "Nd"((uint16_t)0xE9));
    vfs_init();     /* VFS-слой и типизированные object_info_t (1.7.1) */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'v'), "Nd"((uint16_t)0xE9));
    devfs_init();   /* /disks и /dev: устройства и блочные устройства (1.7.5) */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'d'), "Nd"((uint16_t)0xE9));
    hal_init();     /* базовый HAL: реестр устройств и мост к devfs (2.1.1) */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'h'), "Nd"((uint16_t)0xE9));
    driver_init();  /* реестр встроенных драйверов delta_driver_load/unload (1.8.2) */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'r'), "Nd"((uint16_t)0xE9));
    usrdrv_init();  /* менеджер user-space драйверов (2.1.2) */
    lcompat_init(); /* Linux Driver Compatibility Layer (2.2.1) */
    lcompat_types_init(); /* типы драйверов: input/drm/alsa/net (2.2.2) */
    driverpkg_init(); /* внешние пакеты /system/drivers/<name>/ (2.3.2) */
    usrdrv_watchdog_start(); /* низкоприоритетное обслуживание/перезапуск драйверов */

    /* Boot self-test runs in monochrome VGA text mode before the graphical
     * mode is enabled, mirroring the Linux initcall/load stages. */
    boot_selftest_run();

    /* BIOS boot stays in VGA text 80x25 during kernel init; switch to the
     * graphical 1024x768 VBE mode only now, after all init succeeded and
     * before loading the shell/user programs. */
    if (info->magic == BOOTINFO_MAGIC &&
        info->firmware == BOOTINFO_FIRMWARE_BIOS &&
        info->fb.addr == 0 && info->fb_addr_hi == 0) {
        __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'B'), "Nd"((uint16_t)0xE9));
        int gfx = vbe_enter_graphics(info, VBE_TARGET_WIDTH, VBE_TARGET_HEIGHT);
        __asm__ volatile("outb %0, %1" : : "a"((uint8_t)(gfx ? 'G' : 'g')), "Nd"((uint16_t)0xE9));
        if (!gfx)
            gfx = vbe_enter_graphics(info, 1024u, 768u);
        if (gfx) {
            uint64_t new_fb = (uint64_t)info->fb.addr |
                              ((uint64_t)info->fb_addr_hi << 32);
            cache_set_framebuffer(new_fb,
                                  (uint64_t)info->fb.pitch * info->fb.height);
            status_init();
            vga_cursor_init();
            uint32_t gfx_mode = 6u;
            if (boot_gfx_test_mode(info, &gfx_mode)) {
                boot_gfx_test_static(info, gfx_mode);
            } else if (mouse_present())
                vga_mouse_center();
            klog_print(KLOG_INFO, "[video] graphics ready before shell: %ux%ux%u\n",
                       info->fb.width, info->fb.height, info->fb.bpp);
        } else {
            print_string("VBE graphics unavailable: staying in VGA text mode 80x25\n",
                         VGA_YELLOW, COLOR_DEFAULT);
            boot_serial("VBE graphics unavailable: staying in VGA text mode 80x25\n");
            klog_print(KLOG_WARNING, "[video] VBE switch failed, VGA text mode 80x25\n");
        }
    } else if (info->magic == BOOTINFO_MAGIC &&
               info->firmware == BOOTINFO_FIRMWARE_BIOS &&
               (info->fb.addr != 0 || info->fb_addr_hi != 0) &&
               info->fb.width != 0 && info->fb.height != 0) {
        /* Framebuffer был включён внешним видео-драйвером (qemu-vga). */
        status_init();
        vga_cursor_init();
        uint32_t gfx_mode = 6u;
        if (boot_gfx_test_mode(info, &gfx_mode)) {
            boot_gfx_test_static(info, gfx_mode);
        } else if (mouse_present())
            vga_mouse_center();
        klog_print(KLOG_INFO, "[video] graphics ready before shell: %ux%ux%u\n",
                   info->fb.width, info->fb.height, info->fb.bpp);
    }
    drm_kms_init(); /* 4.1.1: card0, пул VRAM-буферов, modeset/page flip */
    drm_lease_boot_close(); /* ранняя консоль/загрузчик больше не владеют DRM */

    /* Настоящая фоновая idle-задача: когда все пользовательские задачи
     * спят/заблокированы, планировщик переключается сюда и CPU уходит в HLT.
     * Без неё sched_block_wait() не находил готовую задачу, возвращал 0, а
     * вызывающий код крутил sched_yield() до таймаута (100% CPU). */
    {
        int idle_tid = sched_create_task_prio("idle", kernel_idle_task, 0,
                                             SCHED_PRIO_MAX);
        if (idle_tid < 0)
            klog_print(KLOG_WARNING, "[sched] failed to create idle task\n");
        else
            sched_set_idle_task(idle_tid);
    }

    /* SMP-003/005: LAPIC (EOI/IPI/timer calibration) и реальный запуск AP
     * с handshake. После старта AP разрешаем задачам миграцию на все CPU. */
    lapic_init_bsp();
    (void)ioapic_init_bsp();
    {
        int aps = smp_start_aps();
        int sync = smp_runtime_selftest();
        const char *mode = "BSP-only";
        uint32_t mask = smp_online_mask();

        if (aps > 0) {
            sched_set_default_affinity(mask);
            mode = "SMP";
        }
        klog_print(KLOG_INFO,
                   "[smp] AP online=%d hw=%d %s mask=0x%x tlb=%u ipi=%u\n",
                   aps, aps + 1, mode, mask,
                   smp_tlb_shootdown_count(), lapic_ipi_count());
        if (sync > 0)
            klog_print(KLOG_INFO, "[smp] sync test PASS (IPI/TLB/timer)\n");
        else if (smp_hw_count() > 1)
            klog_print(KLOG_WARNING,
                       "[smp] sync test FAIL (IPI/TLB)\n");
        (void)smp_sched_migration_selftest();
        (void)smp_sched_live_selftest();
    }

    /* User-space boot chain: deltaInit (pid 1) -> DeltaTerminal (cmd.elf) ->
     * deltaos_comand_line_interpretator.elf. The interpreter is only a
     * command handler; DeltaTerminal owns the console UI and launches it.
     * If deltaInit is absent, try DeltaTerminal directly;
     * otherwise fall back to the in-kernel console fallback. */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'S'), "Nd"((uint16_t)0xE9));
    {
        uint32_t isz = 0;
        int idir = 0;
        if (fs_stat_path("/system/bin/deltainit.elf", &isz, &idir) && !idir) {
            if (proc_start_init_elf("/system/bin/deltainit.elf") != 0)
                klog_print(KLOG_WARNING,
                           "[init] deltainit.elf failed to start; falling back\n");
        }
    }
    {
        uint32_t isz = 0;
        int idir = 0;
        if (fs_stat_path("/system/bin/cmd.elf", &isz, &idir) && !idir) {
            if (proc_start_init_elf("/system/bin/cmd.elf") != 0)
                klog_print(KLOG_WARNING,
                           "[init] cmd.elf failed to start; falling back\n");
        }
    }
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)'F'), "Nd"((uint16_t)0xE9));
    /* Media without system band: stay usable via the built-in shell. */
    shell_main(); /* does not return */
    return;
}

