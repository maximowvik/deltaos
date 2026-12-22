/* kernel/drm.c — мост DRM/KMS к внешнему драйверу drm-kms (TODO 4.1.1).
 *
 * Само DRM/KMS-ядро (режимы, Bochs VBE modeset/page flip, пул VRAM-буферов)
 * находится во внешнем пакете /system/drivers/drm-kms/, собираемом из
 * drivers/gpu/drm-kms/.
 * Здесь — только:
 *   - RPC-транспорт через IPC-ящики (drivers/common/deltaipc + kernel/ipc):
 *     запросы кладутся в ящик процесса драйвера, ответы принимаются из
 *     ящика вызывающего процесса чанками по kernel/drm_rpc.h;
 *   - маппинг физического адреса буфера в адресное пространство клиента
 *     (proc_user_map_phys_current/proc_user_unmap_shared) — единственная
 *     операция, требующая привилегий ядра. */

#include "drm.h"
#include "rescue.h"
#include "meteorit_perf.h"
#include "boot/bootinfo.h"
#include "drivers/video/vga.h"
#include "status.h"

#include <stddef.h>
#include <stdint.h>

#include "drm_rpc.h"
#include "drm_ring.h"
#include "drm_wm.h"
#include "driver_event.h"
#include "heap.h"
#include "ipc.h"
#include "printk.h"
#include "process.h"
#include "sched.h"
#include "status.h"
#include "timer.h"
#include "usrdrv.h"

#define DRM_RPC_TIMEOUT_TICKS 3000u
#define DRM_RPC_MAX_MSGS      8u
#define DRM_MAP_MAX_BYTES     (256u * 1024u * 1024u)
#define DRM_MAP_MAX_PAGES     0xFFFFFu

/* Учёт маппингов FB в адресные пространства процессов (8.3.4): связанный
 * список вместо глобального кольцевого массива. */
typedef struct drm_map_rec {
    struct drm_map_rec *next;
    int pid;
    uint32_t virt;
    uint32_t pages;
    uint32_t fb_id;
} drm_map_rec_t;

static drm_map_rec_t *g_drm_maps;
static int g_drm_info_valid;
static struct sys_drm_info g_drm_info_cache;

static void drm_info_invalidate(void)
{
    g_drm_info_valid = 0;
}

static void drm_map_track(int pid, uint32_t virt, uint32_t pages,
                          uint32_t fb_id)
{
    drm_map_rec_t *r;

    if (pages == 0)
        return;
    for (r = g_drm_maps; r; r = r->next) {
        if (r->pid == pid && r->virt == virt) {
            r->pages = pages;
            r->fb_id = fb_id;
            return;
        }
    }
    r = (drm_map_rec_t *)kmalloc((uint32_t)sizeof(*r));
    if (!r)
        return;
    r->pid = pid;
    r->virt = virt;
    r->pages = pages;
    r->fb_id = fb_id;
    r->next = g_drm_maps;
    g_drm_maps = r;
}

static int drm_map_untrack(int pid, uint32_t virt)
{
    drm_map_rec_t **pp = &g_drm_maps;

    while (*pp) {
        drm_map_rec_t *r = *pp;
        if (r->pid == pid && r->virt == virt) {
            uint32_t pages = r->pages;
            *pp = r->next;
            kfree(r);
            return (int)pages;
        }
        pp = &r->next;
    }
    return 0;
}

void drm_map_release_pid(int pid)
{
    drm_map_rec_t **pp = &g_drm_maps;

    if (pid <= 0)
        return;
    while (*pp) {
        drm_map_rec_t *r = *pp;
        if (r->pid == pid) {
            *pp = r->next;
            kfree(r);
        } else {
            pp = &r->next;
        }
    }
}

void drm_map_release_fb(uint32_t fb_id)
{
    drm_map_rec_t **pp = &g_drm_maps;

    while (*pp) {
        drm_map_rec_t *r = *pp;
        if (r->fb_id == fb_id) {
            if (r->pid > 0)
                (void)proc_user_unmap_shared(r->pid, r->virt, r->pages);
            *pp = r->next;
            kfree(r);
        } else {
            pp = &r->next;
        }
    }
}

static void drm_map_release_all(void)
{
    drm_map_rec_t *r = g_drm_maps;

    while (r) {
        drm_map_rec_t *next = r->next;
        if (r->pid > 0)
            (void)proc_user_unmap_shared(r->pid, r->virt, r->pages);
        kfree(r);
        r = next;
    }
    g_drm_maps = 0;
}

static uint32_t g_drm_seq = 1u;
static int g_drm_ready;

/* Общее shm-кольцо kernel <-> drm-kms (8.3.6). */
static drm_ring_t *g_drm_ring;
static int g_drm_ring_shmid;
static int g_drm_ring_pid;
static uint32_t g_drm_ring_virt;
static volatile int g_drm_ring_lock;

static void drm_ring_lock(void)
{
    while (__atomic_exchange_n(&g_drm_ring_lock, 1, __ATOMIC_ACQUIRE) != 0)
        sched_yield();
}

static void drm_ring_unlock(void)
{
    __atomic_store_n(&g_drm_ring_lock, 0, __ATOMIC_RELEASE);
}

static void drm_ring_teardown(void)
{
    if (g_drm_ring_shmid > 0) {
        if (g_drm_ring_pid > 0 && g_drm_ring_virt != 0u) {
            (void)proc_user_unmap_shared(g_drm_ring_pid, g_drm_ring_virt, 1u);
            (void)ipc_shm_remove_attach(g_drm_ring_pid, g_drm_ring_virt,
                                        0, 0);
        }
        (void)ipc_shm_destroy(g_drm_ring_shmid);
    }
    g_drm_ring = 0;
    g_drm_ring_shmid = 0;
    g_drm_ring_pid = 0;
    g_drm_ring_virt = 0;
    g_drm_ring_lock = 0;
}

static int drm_ring_setup(int driver_pid)
{
    uint32_t size = 0, pages = 0, virt = 0;
    uint64_t phys = 0;
    int id;
    drm_rpc_request_t req;
    drm_ring_t *ring;
    uint32_t start;

    drm_ring_teardown();
    id = ipc_shm_create(0u, DRM_RING_BYTES);
    if (id <= 0)
        return -1;
    if (ipc_shm_get_info(id, &size, &pages, 0) != 0 || pages != 1u ||
        ipc_shm_get_page(id, 0u, &phys) != 0 || phys == 0) {
        (void)ipc_shm_destroy(id);
        return -1;
    }
    if (proc_user_map_shared(driver_pid, &phys, 1u, &virt) != 0) {
        (void)ipc_shm_destroy(id);
        return -1;
    }
    if (ipc_shm_add_attach(id, driver_pid, virt) != 0) {
        (void)proc_user_unmap_shared(driver_pid, virt, 1u);
        (void)ipc_shm_destroy(id);
        return -1;
    }
    ring = (drm_ring_t *)(uintptr_t)phys;
    __builtin_memset(ring, 0, (uint32_t)sizeof(*ring));
    ring->magic = DRM_RING_MAGIC;
    ring->version = DRM_RING_VERSION;
    ring->slots = DRM_RING_SLOTS;
    g_drm_ring = ring;
    g_drm_ring_shmid = id;
    g_drm_ring_pid = driver_pid;
    g_drm_ring_virt = virt;

    __builtin_memset(&req, 0, (uint32_t)sizeof(req));
    req.op = DRM_RPC_OP_RING_ATTACH;
    req.pid = 0u;
    req.args[0] = virt;
    req.args[1] = (uint32_t)sizeof(drm_ring_t);
    req.args[2] = (uint32_t)id;
    if (ipc_mail_send(driver_pid, DRM_RPC_REQ_TYPE, &req,
                      (uint32_t)sizeof(req)) != 0) {
        drm_ring_teardown();
        return -1;
    }
    start = timer_get_ticks();
    while (!__atomic_load_n(&ring->attached, __ATOMIC_ACQUIRE)) {
        if ((uint32_t)(timer_get_ticks() - start) >= 200u)
            break;
        sched_yield();
    }
    if (!__atomic_load_n(&ring->attached, __ATOMIC_ACQUIRE)) {
        drm_ring_teardown();
        return -1;
    }
    return 0;
}

static int drm_ring_call(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS],
                         const void *req_data, uint32_t req_len,
                         int32_t *status_out, void *out, uint32_t cap,
                         uint32_t *len_out)
{
    struct sys_userdrv_info ui;
    drm_ring_t *ring = g_drm_ring;
    drm_ring_slot_t *slot = 0;
    uint32_t seq, start, wake;
    unsigned i;

    if (!ring || !__atomic_load_n(&ring->attached, __ATOMIC_ACQUIRE) ||
        req_len > DRM_RING_REQ_MAX)
        return -1;
    if (!usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) ||
        ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0)
        return -1;
    drm_ring_lock();
    for (i = 0; i < DRM_RING_SLOTS; i++) {
        if (__atomic_load_n(&ring->slot[i].state, __ATOMIC_ACQUIRE) ==
            DRM_RING_FREE) {
            slot = &ring->slot[i];
            break;
        }
    }
    if (!slot) {
        __atomic_fetch_add(&ring->dropped, 1u, __ATOMIC_RELAXED);
        drm_ring_unlock();
        return -1;
    }
    seq = g_drm_seq++;
    if (seq == 0u)
        seq = g_drm_seq++;
    slot->seq = seq;
    slot->op = op;
    slot->priority = drm_rpc_priority_for_op(op);
    slot->pid = (uint32_t)proc_current_pid();
    if (args) {
        for (i = 0; i < DRM_RPC_MAX_ARGS; i++)
            slot->args[i] = args[i];
    } else {
        for (i = 0; i < DRM_RPC_MAX_ARGS; i++)
            slot->args[i] = 0u;
    }
    slot->req_len = req_len;
    slot->resp_len = 0u;
    slot->status = -1;
    if (req_data && req_len)
        __builtin_memcpy(slot->req, req_data, req_len);
    __atomic_store_n(&slot->state, DRM_RING_REQUEST, __ATOMIC_RELEASE);
    drm_ring_unlock();

    wake = seq;
    (void)ipc_mail_send(ui.pid, DRM_RPC_RING_WAKE_TYPE, &wake,
                        (uint32_t)sizeof(wake));

    start = timer_get_ticks();
    while (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) != DRM_RING_DONE) {
        if ((uint32_t)(timer_get_ticks() - start) >= DRM_RPC_TIMEOUT_TICKS) {
            uint32_t expected = DRM_RING_REQUEST;
            (void)__atomic_compare_exchange_n(&slot->state, &expected,
                                              DRM_RING_FREE, 1,
                                              __ATOMIC_ACQ_REL,
                                              __ATOMIC_RELAXED);
            return -1;
        }
        sched_yield();
    }
    {
        int32_t status = slot->status;
        uint32_t rlen = slot->resp_len;
        if (rlen > DRM_RING_RESP_MAX)
            rlen = DRM_RING_RESP_MAX;
        if (out && cap && rlen) {
            uint32_t copy = rlen < cap ? rlen : cap;
            __builtin_memcpy(out, slot->resp, copy);
        }
        drm_ring_lock();
        __atomic_store_n(&slot->state, DRM_RING_FREE, __ATOMIC_RELEASE);
        drm_ring_unlock();
        if (status_out)
            *status_out = status;
        if (len_out)
            *len_out = rlen;
    }
    return 0;
}

static int drm_legacy_call(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS],
                           int32_t *status_out, void *out, uint32_t cap,
                           uint32_t *len_out)
{
    struct sys_userdrv_info ui;
    drm_rpc_request_t req;
    ipc_msg_t msg;
    uint8_t buf[256];
    uint32_t want = cap < sizeof(buf) ? cap : (uint32_t)sizeof(buf);
    uint32_t got = 0, total = 0;
    int saw_total = 0;
    int32_t status = -1;
    uint32_t start;
    uint32_t seq;
    unsigned i;

    if (!usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) ||
        ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0)
        return -1;
    (void)__builtin_memset(&req, 0, sizeof(req));
    seq = g_drm_seq++;
    if (seq == 0)
        seq = g_drm_seq++;
    req.seq = seq;
    req.op = op;
    req.pid = (uint32_t)proc_current_pid();
    if (args)
        for (i = 0; i < DRM_RPC_MAX_ARGS; i++)
            req.args[i] = args[i];
    if (ipc_mail_send(ui.pid, DRM_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;

    start = timer_get_ticks();
    while (!saw_total || got < total) {
        for (i = 0; i < DRM_RPC_MAX_MSGS; i++) {
            int r = ipc_mail_recv(proc_current_pid(), DRM_RPC_RESP_TYPE, &msg);
            const drm_rpc_chunk_t *h;
            uint32_t chunk;

            if (r != 1)
                break;
            if (msg.len < DRM_RPC_CHUNK_HDR_SIZE)
                continue;
            h = (const drm_rpc_chunk_t *)msg.data;
            if (h->seq != seq)
                continue;
            status = h->status;
            total = h->total;
            saw_total = 1;
            if (h->offset != got)
                continue;
            chunk = msg.len - DRM_RPC_CHUNK_HDR_SIZE;
            if (chunk > total - got)
                chunk = total - got;
            if (out && chunk && got < want) {
                uint32_t room = want - got;
                uint32_t copy = chunk < room ? chunk : room;
                uint8_t *dst = (uint8_t *)out;
                const uint8_t *src = msg.data + DRM_RPC_CHUNK_HDR_SIZE;
                for (uint32_t k = 0; k < copy; k++)
                    dst[got + k] = src[k];
            }
            got += chunk;
        }
        if (saw_total && got >= total)
            break;
        if ((uint32_t)(timer_get_ticks() - start) >= DRM_RPC_TIMEOUT_TICKS)
            return -1;
        sched_yield();
    }
    if (status_out)
        *status_out = status;
    if (len_out)
        *len_out = got;
    return 0;
}

static int drm_call_ex(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS],
                       const void *req_data, uint32_t req_len,
                       int32_t *status_out, void *out, uint32_t cap,
                       uint32_t *len_out)
{
    if (g_drm_ring && __atomic_load_n(&g_drm_ring->attached, __ATOMIC_ACQUIRE))
        return drm_ring_call(op, args, req_data, req_len, status_out, out,
                             cap, len_out);
    if (req_data || req_len)
        return -1;
    return drm_legacy_call(op, args, status_out, out, cap, len_out);
}

static int drm_call_once(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS],
                         int32_t *status_out, void *out, uint32_t cap,
                         uint32_t *len_out)
{
    return drm_call_ex(op, args, 0, 0, status_out, out, cap, len_out);
}

void drm_kms_init(void)
{
    struct sys_userdrv_info ui;
    int32_t status = -1;

    g_drm_ready = 0;
    drm_info_invalidate();
    drm_ring_teardown();
    drm_wm_init();
    if (!usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) ||
        ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0) {
        klog_print(KLOG_INFO,
                   "[drm] external driver drm-kms not loaded; card0 unavailable\n");
        return;
    }
    (void)drm_ring_setup(ui.pid);
    if (drm_call_once(DRM_RPC_OP_INIT, 0, &status, 0, 0, 0) != 0 ||
        status <= 0) {
        klog_print(KLOG_WARNING, "[drm] drm-kms init failed\n");
        return;
    }
    g_drm_ready = 1;
    vga_set_fallback_com1(0);
    {
        struct sys_drm_info info;
        if (drm_kms_info(0, &info))
            klog_print(KLOG_INFO,
                       "[drm] card0 external=%s driver=%s mode=%ux%ux%u\n",
                       DRM_RPC_DRIVER_NAME, info.driver,
                       info.width, info.height, info.bpp);
    }
}

int drm_kms_ready(void)
{
    struct sys_userdrv_info ui;

    if (!g_drm_ready)
        return 0;
    if (!usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) ||
        ui.state != USRDRV_STATE_RUNNING)
        return 0;
    return 1;
}

static int drm_name_is(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

void drm_kms_fallback_standard(void)
{
    boot_info_t *bi = (boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;

    static int fallback_logged;
    g_drm_ready = 0;
    drm_info_invalidate();
    drm_map_release_all();
    drm_ring_teardown();
    drm_wm_init();
    if (rescue_enabled()) {
        vga_set_fallback_com1(0);
        if (bi->magic == BOOTINFO_MAGIC &&
            (bi->fb.addr != 0 || bi->fb_addr_hi != 0) &&
            bi->fb.width != 0 && bi->fb.height != 0 && bi->fb.pitch != 0 &&
            (bi->fb.bpp == 8u || bi->fb.bpp == 32u)) {
            uint64_t addr = (uint64_t)bi->fb.addr |
                            ((uint64_t)bi->fb_addr_hi << 32);
            vga_init_framebuffer(addr, bi->fb.pitch, bi->fb.width,
                                 bi->fb.height, bi->fb.bpp, bi->fb_format);
            status_init();
        }
    } else {
        vga_set_fallback_com1(1);
    }
    if (!fallback_logged) {
        fallback_logged = 1;
        if (rescue_enabled())
            klog_print(KLOG_WARNING,
                       "[drm] DRM unavailable: rescue VGA framebuffer console active\n");
        else
            klog_print(KLOG_WARNING,
                       "[drm] DRM unavailable: fallback output routed to COM1 (boot rescue for local tty)\n");
    }
}

void drm_kms_driver_changed(const char *name)
{
    static int reinit_busy;
    struct sys_userdrv_info ui;

    if (!name || reinit_busy)
        return;
    if (!(drm_name_is(name, "drm-kms") ||
          drm_name_is(name, "qemu-vga") ||
          drm_name_is(name, "vboxvideo") ||
          drm_name_is(name, "stdvga")))
        return;
    reinit_busy = 1;
    drm_info_invalidate();
    drm_map_release_all();
    drm_ring_teardown();
    if (usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) &&
        ui.state == USRDRV_STATE_RUNNING)
        drm_kms_init();
    else
        drm_kms_fallback_standard();
    reinit_busy = 0;
}

int drm_kms_info(uint32_t card, struct sys_drm_info *out)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;
    uint32_t got = 0;

    if (!out || card != 0 || !g_drm_ready)
        return 0;
    if (g_drm_info_valid) {
        *out = g_drm_info_cache;
        return 1;
    }
    args[0] = card;
    if (drm_call_once(DRM_RPC_OP_INFO, args, &status, out, sizeof(*out),
                      &got) != 0 || status != 1 ||
        got < sizeof(*out))
        return 0;
    g_drm_info_cache = *out;
    g_drm_info_valid = 1;
    return 1;
}

int drm_kms_mode_get(uint32_t card, uint32_t index, struct sys_drm_mode *out)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;
    uint32_t got = 0;

    if (!out || card != 0 || !g_drm_ready)
        return 0;
    args[0] = card;
    args[1] = index;
    if (drm_call_once(DRM_RPC_OP_MODE_GET, args, &status, out, sizeof(*out),
                      &got) != 0 || status != 1 || got < sizeof(*out))
        return 0;
    return 1;
}

int drm_kms_set_mode(uint32_t card, const struct sys_drm_mode_req *req)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (!req || card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = req->width;
    args[2] = req->height;
    args[3] = req->bpp;
    if (drm_call_once(DRM_RPC_OP_SET_MODE, args, &status, 0, 0, 0) != 0 ||
        (status != 0 && status != 1))
        return -1;
    drm_info_invalidate();
    /* status==1: режим не изменился — пул/окна не трогаем (8.3.1). */
    if (status == 0) {
        drm_wm_reset();
        status_refresh();
        driver_event_emit("display", DRIVER_EVENT_OUTPUT_CHANGED, 0u, 0);
    }
    return 0;
}

int drm_kms_set_mode_auto(uint32_t card, uint32_t width, uint32_t height,
                          uint32_t bpp)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (card != 0 || width == 0 || height == 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = width;
    args[2] = height;
    args[3] = bpp;
    if (drm_call_once(DRM_RPC_OP_SET_MODE_AUTO, args, &status, 0, 0, 0) != 0 ||
        (status != 0 && status != 1))
        return -1;
    drm_info_invalidate();
    if (status == 0) {
        drm_wm_reset();
        status_refresh();
        driver_event_emit("display", DRIVER_EVENT_OUTPUT_CHANGED, 0u, 0);
    }
    return 0;
}

int drm_kms_fb_create(uint32_t card, const struct sys_drm_fb_req *req,
                      uint32_t *id_out)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (!req || !id_out || card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = req->width;
    args[2] = req->height;
    args[3] = req->bpp;
    args[4] = req->format;
    args[5] = req->flags;
    if (drm_call_once(DRM_RPC_OP_FB_CREATE, args, &status, 0, 0, 0) != 0 ||
        status <= 0)
        return -1;
    *id_out = (uint32_t)status;
    drm_info_invalidate();
    return 0;
}

int drm_kms_fb_destroy(uint32_t card, uint32_t id)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = id;
    if (drm_call_once(DRM_RPC_OP_FB_DESTROY, args, &status, 0, 0, 0) != 0 ||
        status != 0)
        return -1;
    drm_map_release_fb(id);
    drm_wm_forget_fb(id);
    drm_info_invalidate();
    return 0;
}

int drm_kms_fb_info(uint32_t card, uint32_t id, struct sys_drm_fb_info *out)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;
    uint32_t got = 0;

    if (!out || card != 0 || !drm_kms_ready())
        return 0;
    args[0] = card;
    args[1] = id;
    if (drm_call_once(DRM_RPC_OP_FB_INFO, args, &status, out, sizeof(*out),
                      &got) != 0 || status != 1 || got < sizeof(*out))
        return 0;
    return 1;
}

int drm_kms_fb_info_batch(uint32_t card, const uint32_t *ids,
                           uint32_t count, struct sys_drm_fb_info *out)
{
    int ok_total = 0;
    uint32_t done = 0, i;

    if (!ids || !out || card != 0 || count == 0 || !drm_kms_ready())
        return -1;
    __builtin_memset(out, 0, count * (uint32_t)sizeof(*out));
    if (g_drm_ring &&
        __atomic_load_n(&g_drm_ring->attached, __ATOMIC_ACQUIRE)) {
        while (done < count) {
            uint32_t n = count - done;
            drm_rpc_fb_info_batch_req_t req;
            drm_rpc_fb_info_batch_resp_t resp;
            uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
            int32_t status = -1;
            uint32_t got = 0;

            if (n > DRM_RPC_MAX_BATCH)
                n = DRM_RPC_MAX_BATCH;
            __builtin_memset(&req, 0, (uint32_t)sizeof(req));
            __builtin_memset(&resp, 0, (uint32_t)sizeof(resp));
            req.card = card;
            req.count = n;
            for (i = 0; i < n; i++)
                req.ids[i] = ids[done + i];
            args[0] = card;
            args[1] = n;
            if (drm_call_ex(DRM_RPC_OP_FB_INFO_BATCH, args, &req,
                            (uint32_t)sizeof(req), &status, &resp,
                            (uint32_t)sizeof(resp), &got) != 0 ||
                status < 0 || got < sizeof(resp))
                return -1;
            for (i = 0; i < n; i++) {
                if (resp.status[i] == 1) {
                    out[done + i] = resp.info[i];
                    ok_total++;
                }
            }
            done += n;
        }
        return ok_total;
    }
    for (i = 0; i < count; i++) {
        if (drm_kms_fb_info(card, ids[i], &out[i]) == 1)
            ok_total++;
    }
    return ok_total;
}

int drm_kms_fb_map(uint32_t card, uint32_t id, uint32_t *virt_out)
{
    struct sys_drm_fb_info fi;
    uint64_t phys, pages64;
    uint32_t virt = 0;

    if (!virt_out || card != 0 || !drm_kms_ready())
        return -1;
    if (!drm_kms_fb_info(card, id, &fi) || fi.size == 0 ||
        fi.size > DRM_MAP_MAX_BYTES)
        return -1;
    pages64 = ((uint64_t)fi.size + 4095u) / 4096u;
    if (pages64 == 0 || pages64 > DRM_MAP_MAX_PAGES)
        return -1;
    phys = (uint64_t)fi.phys_lo | ((uint64_t)fi.phys_hi << 32);
    if (phys == 0 || (phys & 4095u) != 0 ||
        phys + (uint64_t)fi.size < phys)
        return -1;
    if (proc_user_map_phys_current(phys, fi.size, &virt) != 0)
        return -1;
    drm_map_track(proc_current_pid(), virt, (uint32_t)pages64, id);
    *virt_out = virt;
    return 0;
}

int drm_kms_fb_unmap(uint32_t card, uint32_t id, uint32_t virt)
{
    int pid = proc_current_pid();
    uint32_t pages = 0;

    if (card != 0 || virt == 0 || !drm_kms_ready())
        return -1;
    pages = (uint32_t)drm_map_untrack(pid, virt);
    if (pages == 0) {
        struct sys_drm_fb_info fi;
        if (drm_kms_fb_info(card, id, &fi) && fi.size > 0 &&
            fi.size <= DRM_MAP_MAX_BYTES) {
            uint64_t pages64 = ((uint64_t)fi.size + 4095u) / 4096u;
            if (pages64 > 0 && pages64 <= DRM_MAP_MAX_PAGES)
                pages = (uint32_t)pages64;
        }
    }
    if (pages == 0)
        return -1;
    return proc_user_unmap_shared(pid, virt, pages) == 0 ? 0 : -1;
}

int drm_kms_flip(uint32_t card, uint32_t id, uint32_t flags)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = id;
    args[2] = flags;
    {
        uint64_t perf_t0 = meteorit_perf_now_us();
        int rc = drm_call_once(DRM_RPC_OP_FLIP, args, &status, 0, 0, 0);
        meteorit_perf_record(METEORIT_PERF_PAGE_FLIP, perf_t0, 0);
        if (rc != 0 || status != 0)
            return -1;
    }
    drm_wm_invalidate_card();
    drm_info_invalidate();
    return 0;
}

int drm_kms_flip_batch(uint32_t card, const uint32_t *ids,
                        const uint32_t *flags, uint32_t count)
{
    int ok_total = 0;
    uint32_t done = 0, i;
    int any = 0;

    if (!ids || !flags || card != 0 || count == 0 || !drm_kms_ready())
        return -1;
    if (g_drm_ring &&
        __atomic_load_n(&g_drm_ring->attached, __ATOMIC_ACQUIRE)) {
        while (done < count) {
            uint32_t n = count - done;
            drm_rpc_flip_batch_req_t req;
            drm_rpc_flip_batch_resp_t resp;
            uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
            int32_t status = -1;
            uint32_t got = 0;

            if (n > DRM_RPC_MAX_BATCH)
                n = DRM_RPC_MAX_BATCH;
            __builtin_memset(&req, 0, (uint32_t)sizeof(req));
            __builtin_memset(&resp, 0, (uint32_t)sizeof(resp));
            req.card = card;
            req.count = n;
            for (i = 0; i < n; i++) {
                req.ids[i] = ids[done + i];
                req.flags[i] = flags[done + i];
            }
            args[0] = card;
            args[1] = n;
            if (drm_call_ex(DRM_RPC_OP_FLIP_BATCH, args, &req,
                            (uint32_t)sizeof(req), &status, &resp,
                            (uint32_t)sizeof(resp), &got) != 0 ||
                status < 0 || got < sizeof(resp))
                return -1;
            for (i = 0; i < n; i++) {
                if (resp.status[i] == 0) {
                    ok_total++;
                    any = 1;
                }
            }
            done += n;
        }
        if (any) {
            drm_wm_invalidate_card();
            drm_info_invalidate();
        }
        return ok_total;
    }
    for (i = 0; i < count; i++) {
        if (drm_kms_flip(card, ids[i], flags[i]) == 0) {
            ok_total++;
            any = 1;
        }
    }
    (void)any;
    return ok_total;
}

int drm_kms_sync(uint32_t card, uint32_t timeout_ms)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = timeout_ms;
    if (drm_call_once(DRM_RPC_OP_SYNC, args, &status, 0, 0, 0) != 0 ||
        status != 0)
        return -1;
    drm_info_invalidate();
    return 0;
}

int drm_kms_release_owner(int pid)
{
    uint32_t owned[DRM_MAX_FBS];
    uint32_t owned_n = 0, base, i;
    int removed = 0, active_owned = 0;

    if (pid <= 0 || !drm_kms_ready())
        return 0;
    /* Пакетно получаем сведения о FB (8.3.6), чтобы освободить все
     * объекты процесса и при необходимости вернуть scanout на консоль. */
    for (base = 2u; base <= DRM_MAX_FBS; base += DRM_RPC_MAX_BATCH) {
        uint32_t ids[DRM_RPC_MAX_BATCH];
        struct sys_drm_fb_info infos[DRM_RPC_MAX_BATCH];
        uint32_t n = DRM_MAX_FBS - base + 1u;
        int got;

        if (n > DRM_RPC_MAX_BATCH)
            n = DRM_RPC_MAX_BATCH;
        for (i = 0; i < n; i++)
            ids[i] = base + i;
        __builtin_memset(infos, 0, (uint32_t)sizeof(infos));
        got = drm_kms_fb_info_batch(0, ids, n, infos);
        if (got < 0) {
            for (i = 0; i < n; i++) {
                __builtin_memset(&infos[i], 0, (uint32_t)sizeof(infos[i]));
                (void)drm_kms_fb_info(0, ids[i], &infos[i]);
            }
        }
        for (i = 0; i < n; i++) {
            if (infos[i].id != ids[i] ||
                infos[i].owner != (uint32_t)pid)
                continue;
            if (infos[i].flags & DRM_FB_ACTIVE)
                active_owned = 1;
            if (owned_n < DRM_MAX_FBS)
                owned[owned_n++] = ids[i];
        }
    }
    if (active_owned)
        (void)drm_kms_flip(0, 1u, 0);
    for (i = 0; i < owned_n; i++) {
        if (drm_kms_fb_destroy(0, owned[i]) == 0)
            removed++;
    }
    if (removed)
        drm_info_invalidate();
    return removed;
}
