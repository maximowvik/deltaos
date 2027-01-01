/* kernel/usrdrv.c — менеджер user-space драйверов (TODO 2.1.2). */

#include "usrdrv.h"
#include "shutdown.h"

#include <stddef.h>
#include <string.h>

#include "process.h"
#include "ipc.h"
#include "sched.h"
#include "bsod.h"
#include "ringpolicy.h"
#include "meteorit_perf.h"
#include "driver_event.h"
#include "driverpkg.h"
#include "drm.h"
#include "lcompat.h"
#include "lcompat_types.h"
#include "timer.h"
#include "printk.h"
#include "spinlock.h"

static spinlock_t g_usrdrv_lock = SPINLOCK_INIT;

extern void sys_sleep_idle_ms(uint32_t ms);

typedef struct usrdrv_entry {
    int used;
    char name[USRDRV_NAME_MAX];
    char version[USRDRV_VERSION_MAX];
    char path[USRDRV_PATH_MAX];
    unsigned ver_major;
    unsigned ver_minor;
    unsigned ver_patch;
    unsigned api_version;
    unsigned max_restarts;
    unsigned restarts;
    unsigned crashes;
    unsigned sandbox_denials;
    int state;
    int pid;
    int last_status;
    unsigned arg;
    int unload_requested;
    int critical;
    unsigned ring;
    uint32_t restart_at_ticks;
} usrdrv_entry_t;

static usrdrv_entry_t g_usrdrv[USRDRV_MAX];
static int g_usrdrv_ready;
static int usrdrv_parent_pid(void);

static void usrdrv_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void usrdrv_clear_entry(usrdrv_entry_t *e)
{
    e->used = 0;
    e->name[0] = '\0';
    e->version[0] = '\0';
    e->path[0] = '\0';
    e->ver_major = 0;
    e->ver_minor = 0;
    e->ver_patch = 0;
    e->api_version = 0;
    e->max_restarts = 0;
    e->restarts = 0;
    e->crashes = 0;
    e->sandbox_denials = 0;
    e->state = USRDRV_STATE_STOPPED;
    e->pid = 0;
    e->last_status = 0;
    e->arg = 0;
    e->unload_requested = 0;
    e->critical = 0;
    e->ring = RING_CLASS_SERVICE;
    e->restart_at_ticks = 0;
}

static uint64_t usrdrv_irq_save(void)
{
    return (uint64_t)spin_lock_irqsave(&g_usrdrv_lock);
}

static void usrdrv_irq_restore(uint64_t flags)
{
    spin_unlock_irqrestore(&g_usrdrv_lock, (uint32_t)flags);
}

static usrdrv_entry_t *usrdrv_find(const char *name, int *idx_out)
{
    unsigned i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < USRDRV_MAX; i++) {
        if (g_usrdrv[i].used &&
            (unsigned)strlen(g_usrdrv[i].name) ==
                (unsigned)strlen(name)) {
            const char *a = g_usrdrv[i].name;
            const char *b = name;
            while (*a && *a == *b) {
                a++;
                b++;
            }
            if (*a == '\0' && *b == '\0') {
                if (idx_out)
                    *idx_out = (int)i;
                return &g_usrdrv[i];
            }
        }
    }
    return NULL;
}

int usrdrv_version_parse(const char *s, unsigned *major, unsigned *minor,
                         unsigned *patch)
{
    unsigned parts[3] = { 0, 0, 0 };
    int part = 0;
    int digits = 0;

    if (!s || !major || !minor || !patch)
        return -1;
    for (; *s; s++) {
        char c = *s;
        if (c == '.') {
            if (!digits || part >= 2)
                return -1;
            part++;
            digits = 0;
            continue;
        }
        if (c < '0' || c > '9')
            return -1;
        if (parts[part] > 999u)
            return -1;
        parts[part] = parts[part] * 10u + (unsigned)(c - '0');
        if (parts[part] > 999u)
            return -1;
        digits++;
    }
    if (!digits || part < 1)
        return -1;
    if (part < 2)
        parts[2] = 0;
    *major = parts[0];
    *minor = parts[1];
    *patch = parts[2];
    return 0;
}

int usrdrv_version_compare(unsigned a_major, unsigned a_minor, unsigned a_patch,
                           unsigned b_major, unsigned b_minor,
                           unsigned b_patch)
{
    if (a_major != b_major)
        return a_major > b_major ? 1 : -1;
    if (a_minor != b_minor)
        return a_minor > b_minor ? 1 : -1;
    if (a_patch != b_patch)
        return a_patch > b_patch ? 1 : -1;
    return 0;
}

void usrdrv_init(void)
{
    unsigned i;

    g_usrdrv_ready = 0;
    for (i = 0; i < USRDRV_MAX; i++)
        usrdrv_clear_entry(&g_usrdrv[i]);
    g_usrdrv_ready = 1;
}

int usrdrv_ready(void)
{
    return g_usrdrv_ready;
}

int usrdrv_register(const char *name, const char *version, const char *path,
                    unsigned api_version, unsigned max_restarts)
{
    unsigned major, minor, patch;
    unsigned i;
    int idx = -1;
    usrdrv_entry_t *e;

    if (!g_usrdrv_ready || !name || !version || !path)
        return -1;
    if (!name[0] || path[0] != '/')
        return -1;
    if ((unsigned)strlen(name) >= USRDRV_NAME_MAX ||
        (unsigned)strlen(version) >= USRDRV_VERSION_MAX ||
        (unsigned)strlen(path) >= USRDRV_PATH_MAX)
        return -1;
    if (api_version != USRDRV_ABI_VERSION)
        return -1;
    if (max_restarts > USRDRV_RESTART_LIMIT)
        return -1;
    if (usrdrv_version_parse(version, &major, &minor, &patch) != 0)
        return -1;

    e = usrdrv_find(name, &idx);
    if (e) {
        if (e->state == USRDRV_STATE_RUNNING || e->pid > 0)
            return -1;
        if (usrdrv_version_compare(major, minor, patch,
                                   e->ver_major, e->ver_minor,
                                   e->ver_patch) <= 0)
            return -1;
        usrdrv_copy_text(e->version, sizeof(e->version), version);
        usrdrv_copy_text(e->path, sizeof(e->path), path);
        e->ver_major = major;
        e->ver_minor = minor;
        e->ver_patch = patch;
        e->api_version = api_version;
        e->max_restarts = max_restarts;
        e->restarts = 0;
        e->crashes = 0;
        e->sandbox_denials = 0;
        e->last_status = 0;
        e->unload_requested = 0;
        e->critical = 0;
        e->restart_at_ticks = 0;
        e->ring = RING_CLASS_SERVICE;
        e->state = USRDRV_STATE_STOPPED;
        return idx + 1;
    }

    for (i = 0; i < USRDRV_MAX; i++) {
        if (!g_usrdrv[i].used) {
            e = &g_usrdrv[i];
            usrdrv_clear_entry(e);
            usrdrv_copy_text(e->name, sizeof(e->name), name);
            usrdrv_copy_text(e->version, sizeof(e->version), version);
            usrdrv_copy_text(e->path, sizeof(e->path), path);
            e->ver_major = major;
            e->ver_minor = minor;
            e->ver_patch = patch;
            e->api_version = api_version;
            e->max_restarts = max_restarts;
            e->used = 1;
            return (int)i + 1;
        }
    }
    return -1;
}

int usrdrv_set_ring(const char *name, unsigned ring)
{
    usrdrv_entry_t *e = usrdrv_find(name, NULL);

    if (!e || !ringpolicy_manifest_ring_valid(ring))
        return -1;
    e->ring = ring;
    return 0;
}

int usrdrv_load(const char *name, unsigned arg)
{
    usrdrv_entry_t *e;
    int idx = -1;
    int pid;

    if (!g_usrdrv_ready)
        return -1;
    e = usrdrv_find(name, &idx);
    if (!e || e->state != USRDRV_STATE_STOPPED || e->pid > 0)
        return -1;
    e->restarts = 0;
    e->crashes = 0;
    e->sandbox_denials = 0;
    e->last_status = 0;
    e->unload_requested = 0;
    e->restart_at_ticks = 0;
    e->arg = arg;
    /* ELF-загрузка и I/O могут быть длительными — не держим прерывания
     * отключёнными вокруг proc_spawn; atomic-обновление записи короткое. */
    pid = proc_spawn_elf_driver_ring(usrdrv_parent_pid(), e->path, arg,
                                     idx + 1, (int)e->ring);
    {
        uint64_t flags = usrdrv_irq_save();

        if (pid <= 0) {
            e->state = USRDRV_STATE_FAILED;
            e->pid = 0;
            usrdrv_irq_restore(flags);
            return -1;
        }
        e->state = USRDRV_STATE_RUNNING;
        e->pid = pid;
        usrdrv_irq_restore(flags);
    }
    driver_event_emit(e->name, DRIVER_EVENT_LOAD, (uint32_t)pid, pid);
    return pid;
}

int usrdrv_unload(const char *name)
{
    usrdrv_entry_t *e = usrdrv_find(name, NULL);

    if (!e)
        return -1;
    if (e->state == USRDRV_STATE_RUNNING && e->pid > 0) {
        e->unload_requested = 1;
        (void)ipc_mail_send(e->pid, USRDRV_MSG_UNLOAD, NULL, 0);
        return 0;
    }
    if (e->state == USRDRV_STATE_CRASHED && e->pid > 0) {
        /* Пусть usrdrv_poll() сначала пожнёт zombie, а затем остановит
         * драйвер без перезапуска и без учёта как crash. */
        e->unload_requested = 1;
        return 0;
    }
    e->state = USRDRV_STATE_STOPPED;
    e->pid = 0;
    e->unload_requested = 0;
    return 0;
}

int usrdrv_info(const char *name, struct sys_userdrv_info *out)
{
    usrdrv_entry_t *e;
    int idx = -1;

    if (!out)
        return 0;
    e = usrdrv_find(name, &idx);
    if (!e)
        return 0;
    out->id = (uint32_t)(idx + 1);
    out->state = e->state;
    out->pid = e->pid;
    out->api_version = e->api_version;
    out->max_restarts = e->max_restarts;
    out->restarts = e->restarts;
    out->crashes = e->crashes;
    out->sandbox_denials = e->sandbox_denials;
    out->last_status = e->last_status;
    out->reserved = 0;
    usrdrv_copy_text(out->name, sizeof(out->name), e->name);
    usrdrv_copy_text(out->version, sizeof(out->version), e->version);
    usrdrv_copy_text(out->path, sizeof(out->path), e->path);
    return 1;
}

int usrdrv_set_critical(const char *name, int critical)
{
    usrdrv_entry_t *e = usrdrv_find(name, NULL);

    if (!e)
        return -1;
    e->critical = critical ? 1 : 0;
    return 0;
}

static int usrdrv_name_is(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

/* Родитель драйверов — процесс delta-driver(s).elf: драйверы должны быть
 * видны его дочерьми и наследовать защиту. */
static int usrdrv_parent_pid(void)
{
    int pid = proc_current_pid();
    const process_t *cur = proc_find(pid);
    int dpid;

    if (cur && cur->is_user &&
        (usrdrv_name_is(cur->name, "delta-driver.elf") ||
         usrdrv_name_is(cur->name, "delta-drivers.elf") ||
         usrdrv_name_is(cur->name, "delta-driver") ||
         usrdrv_name_is(cur->name, "delta-drivers")))
        return pid;
    dpid = proc_find_by_name("delta-driver.elf");
    if (dpid <= 0)
        dpid = proc_find_by_name("delta-drivers.elf");
    if (dpid <= 0)
        dpid = proc_find_by_name("delta-driver");
    if (dpid <= 0)
        dpid = proc_find_by_name("delta-drivers");
    return dpid > 0 ? dpid : PROC_PID_INIT;
}

void usrdrv_reparent_all(int parent_pid)
{
    unsigned i;

    if (parent_pid <= 0)
        return;
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        if (!e->used || e->pid <= 0 || e->state != USRDRV_STATE_RUNNING)
            continue;
        (void)proc_set_ppid(e->pid, parent_pid);
    }
}

int usrdrv_is_display_pid(int pid)
{
    unsigned i;

    if (pid <= 0)
        return 0;
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        if (!e->used || e->pid != pid)
            continue;
        if (usrdrv_name_is(e->name, "drm-kms") ||
            usrdrv_name_is(e->name, "qemu-vga") ||
            usrdrv_name_is(e->name, "vboxvideo") ||
            usrdrv_name_is(e->name, "stdvga") ||
            usrdrv_name_is(e->name, "virtio-gpu") ||
            usrdrv_name_is(e->name, "amd-gpu") ||
            usrdrv_name_is(e->name, "amd-stoney"))
            return 1;
        return 0;
    }
    return 0;
}

int usrdrv_syscall_allowed(int nr)
{
    switch (nr) {
    case SYS_EXIT:
    case SYS_GETPID:
    case SYS_GET_TIME:
    case SYS_SLEEP:
    case SYS_YIELD:
    case SYS_WRITE_SERIAL:
    case SYS_GET_ARGS:
    case SYS_FILE_READ:
    /* Process-local heap: drivers (в частности NTFS GRUB shim) используют
     * delta_alloc/delta_free для собственных структур. */
    case SYS_MEM_ALLOC:
    case SYS_MEM_FREE:
    case SYS_MEM_REALLOC:
    /* Minimal syscalls required by the musl CRT/TLS layer in drivers. */
    case SYS_THREAD_SELF:
    case SYS_TLS_GET:
    case SYS_TLS_SET:
    /* Поиск процесса log_system.elf для отправки записи журнала действий. */
    case SYS_FIND_PROCESS:
    case SYS_DELTA_IPC_SEND:
    case SYS_DELTA_IPC_RECV:
    case SYS_DELTA_IPC_RECV_FROM:
    case SYS_DELTA_IPC_WAIT:
    case SYS_SHM_ATTACH:
    case SYS_SHM_DETACH:
    case SYS_IPC_SEND_ZC:
    case SYS_IPC_RECV_ZC:
    case SYS_IPC_RING_SETUP:
    case SYS_IPC_RING_ENTER:
    case SYS_IPC_RING_DESTROY:
    case SYS_DRV_PCI_FIND:
    case SYS_DRV_PCI_FIND_CLASS:
    case SYS_DRV_PCI_READ:
    case SYS_DRV_PCI_WRITE:
    case SYS_DRV_IO_READ:
    case SYS_DRV_IO_WRITE:
    case SYS_DRV_MMIO_MAP:
    case SYS_DRV_MAP_WB:
    case SYS_DRV_DMA_ALLOC:
    case SYS_DRV_SHM_PHYS:
    case SYS_DRV_FB_GET:
    case SYS_DRV_FB_SET:
    case SYS_DRV_USB_CLAIM:
    case SYS_DRV_USB_DEVICE_ADD:
    case SYS_DRV_USB_KEY_EVENT:
    case SYS_DRV_USB_REPORT:
    case SYS_DRV_BLOCK_REGISTER:
    case SYS_DRV_BLOCK_UNREGISTER:
    case SYS_DRV_USB_DEV_COUNT:
    case SYS_DRV_USB_DEV_INFO:
    case SYS_DRV_USB_DEVICE_ADD2:
    case SYS_DRV_USB_XFER:
    case SYS_DRV_USB_MOUSE_EVENT:
    case SYS_DRV_USB_MOUSE_ABS_EVENT:
    case SYS_DRV_BLOCK_READ:
    case SYS_DRV_BLOCK_WRITE:
    case SYS_DRV_ACPI_CLAIM:
    case SYS_DRV_ACPI_NOTIFY:
    case SYS_DRV_NET_REGISTER:
    case SYS_DRV_NET_UNREGISTER:
    case SYS_DRV_NET_TX_POP:
    case SYS_DRV_NET_RX_PUSH:
    case SYS_DRV_DISPLAY_EVENT:
    case SYS_DRV_DRM_FLIP_DONE:
    case SYS_GET_UPTIME_MS:
    case SYS_DRM_INFO:
    case SYS_DRM_MODE_GET:
    case SYS_DRM_SET_MODE:
    case SYS_DRM_SET_MODE_AUTO:
    case SYS_INPUT_DEV_COUNT:
    case SYS_INPUT_DEV_INFO:
    case SYS_INPUT_READ:
        return 1;
    default:
        return 0;
    }
}

void usrdrv_sandbox_deny(int id)
{
    usrdrv_entry_t *e;

    if (id < 1 || id > (int)USRDRV_MAX)
        return;
    e = &g_usrdrv[id - 1];
    if (!e->used)
        return;
    e->sandbox_denials++;
    if (e->critical && !kernel_shutdown_in_progress())
        bsod_fatal(BSOD_STOP_DRIVER_SANDBOX_VIOLATION, e->name, 0, 0);
}

void usrdrv_on_process_exit(int pid, int status)
{
    unsigned i;

    if (!g_usrdrv_ready || pid <= 0)
        return;
    /* Сетевой мост не должен оставлять netdev после гибели/выгрузки
     * процесса-драйвера. */
    linuxk_netdev_external_cleanup_pid(pid);
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        if (!e->used || e->pid != pid || e->state != USRDRV_STATE_RUNNING)
            continue;
        e->state = USRDRV_STATE_CRASHED;
        e->last_status = status;
        driver_event_emit(e->name, DRIVER_EVENT_CRASH,
                          (uint32_t)status, status);
        if (e->critical && !e->unload_requested &&
            !kernel_shutdown_in_progress() &&
            !driverpkg_is_display_name(e->name))
            bsod_fatal(BSOD_STOP_DRIVER_CRASHED, e->name, 0, 0);
        return;
    }
}

static uint32_t usrdrv_backoff_ticks(uint32_t crashes)
{
    uint32_t shift = crashes > 1u ? crashes - 1u : 0u;
    uint32_t ms;

    if (shift > 5u)
        shift = 5u;
    ms = 200u << shift;
    if (ms > 5000u)
        ms = 5000u;
    return ms;
}

static void usrdrv_remember_fallback(char *fallback_name, unsigned cap,
                                     const usrdrv_entry_t *e)
{
    unsigned k = 0;

    if (!fallback_name || fallback_name[0] != '\0' || !e ||
        !driverpkg_is_display_name(e->name))
        return;
    while (e->name[k] && k + 1u < cap) {
        fallback_name[k] = e->name[k];
        k++;
    }
    fallback_name[k] = '\0';
}

void usrdrv_poll(void)
{
    unsigned i;
    char fallback_name[DRIVERPKG_NAME_MAX];
    uint32_t now;

    if (!g_usrdrv_ready)
        return;
    now = timer_get_ticks();
    fallback_name[0] = '\0';
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        const process_t *p;
        int pid;
        int status;
        int newpid;

        if (!e->used || e->state != USRDRV_STATE_CRASHED)
            continue;
        if (e->pid > 0) {
            pid = e->pid;
            p = proc_find(pid);
            if (p && p->state != PROC_STATE_ZOMBIE)
                continue;
            status = p ? p->exit_code : e->last_status;
            (void)proc_reap_pid(pid, &status);
            e->last_status = status;
            e->pid = 0;
            if (e->unload_requested) {
                e->state = USRDRV_STATE_STOPPED;
                e->unload_requested = 0;
                e->restart_at_ticks = 0;
                driver_event_emit(e->name, DRIVER_EVENT_UNLOAD, 0u, 0);
                continue;
            }
            e->crashes++;
            if (e->restarts >= e->max_restarts) {
                e->state = USRDRV_STATE_FAILED;
                e->restart_at_ticks = 0;
                driver_event_emit(e->name, DRIVER_EVENT_FAILED, 0u, 0);
                usrdrv_remember_fallback(fallback_name,
                                         sizeof(fallback_name), e);
                continue;
            }
            e->restart_at_ticks = now + usrdrv_backoff_ticks(e->crashes);
            continue;
        }
        if (e->unload_requested) {
            e->state = USRDRV_STATE_STOPPED;
            e->unload_requested = 0;
            e->restart_at_ticks = 0;
            driver_event_emit(e->name, DRIVER_EVENT_UNLOAD, 0u, 0);
            continue;
        }
        if (e->restart_at_ticks != 0 &&
            (int32_t)(now - e->restart_at_ticks) < 0)
            continue;
        e->restart_at_ticks = 0;
        if (e->restarts < e->max_restarts) {
            e->restarts++;
            newpid = proc_spawn_elf_driver_ring(usrdrv_parent_pid(), e->path,
                                                e->arg, (int)i + 1,
                                                (int)e->ring);
            if (newpid > 0) {
                uint64_t flags = usrdrv_irq_save();

                e->state = USRDRV_STATE_RUNNING;
                e->pid = newpid;
                usrdrv_irq_restore(flags);
                driver_event_emit(e->name, DRIVER_EVENT_RESTART,
                                  (uint32_t)newpid, newpid);
                drm_kms_driver_changed(e->name);
            } else {
                uint64_t flags = usrdrv_irq_save();

                e->state = USRDRV_STATE_FAILED;
                e->pid = 0;
                usrdrv_irq_restore(flags);
                driver_event_emit(e->name, DRIVER_EVENT_FAILED, 0u, 0);
                usrdrv_remember_fallback(fallback_name,
                                         sizeof(fallback_name), e);
            }
        } else {
            e->state = USRDRV_STATE_FAILED;
            e->pid = 0;
            driver_event_emit(e->name, DRIVER_EVENT_FAILED, 0u, 0);
            usrdrv_remember_fallback(fallback_name,
                                     sizeof(fallback_name), e);
        }
    }
    if (fallback_name[0])
        (void)driverpkg_display_fallback(fallback_name);
}

static void usrdrv_watchdog(void *arg)
{
    (void)arg;
    for (;;) {
        usrdrv_poll();
        lcompat_poll();
        sys_sleep_idle_ms(100u);
    }
}

void usrdrv_watchdog_start(void)
{
    static int started;

    if (started || !g_usrdrv_ready)
        return;
    if (sched_create_task_prio("drvwatch", usrdrv_watchdog, 0,
                               SCHED_PRIO_MAX) >= 0)
        started = 1;
}

void usrdrv_shutdown_all(void)
{
    unsigned i, live;
    uint32_t start;

    if (!g_usrdrv_ready)
        return;
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        if (!e->used)
            continue;
        e->unload_requested = 1;
        if ((e->state == USRDRV_STATE_RUNNING ||
             e->state == USRDRV_STATE_CRASHED) && e->pid > 0)
            (void)ipc_mail_send(e->pid, USRDRV_MSG_UNLOAD, 0, 0);
    }
    start = timer_get_ticks();
    for (;;) {
        usrdrv_poll();
        live = 0;
        for (i = 0; i < USRDRV_MAX; i++) {
            usrdrv_entry_t *e = &g_usrdrv[i];
            if (!e->used)
                continue;
            if (e->state == USRDRV_STATE_RUNNING ||
                e->state == USRDRV_STATE_CRASHED)
                live++;
        }
        if (!live)
            break;
        if ((uint32_t)(timer_get_ticks() - start) >= 1500u)
            break;
        if (!sched_block_wait(0u, 0, 0u, 1u))
            sched_yield();
    }
    /* Force-stop drivers that ignored the unload request. */
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        int pid = e->pid;
        if (!e->used || pid <= 0)
            continue;
        if (e->state == USRDRV_STATE_RUNNING ||
            e->state == USRDRV_STATE_CRASHED) {
            int task_id = proc_task_id(pid);
            if (task_id > 0 && sched_terminate_task(task_id) != 0)
                continue;
            e->unload_requested = 1;
            (void)proc_exit(pid, 0);
        }
    }
    usrdrv_poll();
    for (i = 0; i < USRDRV_MAX; i++) {
        usrdrv_entry_t *e = &g_usrdrv[i];
        if (!e->used)
            continue;
        if (e->state != USRDRV_STATE_STOPPED) {
            e->state = USRDRV_STATE_STOPPED;
            e->pid = 0;
            e->unload_requested = 1;
        }
    }
    klog_print(KLOG_INFO, "[shutdown] usrdrv unloaded\n");
}
