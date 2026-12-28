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
#include "drm_wm.h"
#include "ipc.h"
#include "printk.h"
#include "process.h"
#include "sched.h"
#include "status.h"
#include "timer.h"
#include "usrdrv.h"

#define DRM_RPC_TIMEOUT_TICKS 3000u
#define DRM_RPC_MAX_MSGS      8u
#define DRM_MAP_MAX           64u

typedef struct drm_map_entry {
    int used;
    int pid;
    uint32_t virt;
    uint32_t pages;
} drm_map_entry_t;

static drm_map_entry_t g_drm_maps[DRM_MAP_MAX];
static uint32_t g_drm_map_next;

static void drm_map_track(int pid, uint32_t virt, uint32_t pages)
{
    unsigned i;
    drm_map_entry_t *slot = 0;

    if (pages == 0)
        return;
    for (i = 0; i < DRM_MAP_MAX; i++) {
        if (g_drm_maps[i].used && g_drm_maps[i].pid == pid &&
            g_drm_maps[i].virt == virt) {
            g_drm_maps[i].pages = pages;
            return;
        }
        if (!g_drm_maps[i].used && !slot)
            slot = &g_drm_maps[i];
    }
    if (!slot) {
        slot = &g_drm_maps[g_drm_map_next % DRM_MAP_MAX];
        g_drm_map_next++;
    }
    slot->used = 1;
    slot->pid = pid;
    slot->virt = virt;
    slot->pages = pages;
}

static int drm_map_untrack(int pid, uint32_t virt)
{
    unsigned i;

    for (i = 0; i < DRM_MAP_MAX; i++) {
        if (g_drm_maps[i].used && g_drm_maps[i].pid == pid &&
            g_drm_maps[i].virt == virt) {
            uint32_t pages = g_drm_maps[i].pages;
            g_drm_maps[i].used = 0;
            g_drm_maps[i].pages = 0;
            return (int)pages;
        }
    }
    return 0;
}

void drm_map_release_pid(int pid)
{
    unsigned i;

    if (pid <= 0)
        return;
    for (i = 0; i < DRM_MAP_MAX; i++) {
        if (g_drm_maps[i].used && g_drm_maps[i].pid == pid) {
            g_drm_maps[i].used = 0;
            g_drm_maps[i].pages = 0;
            g_drm_maps[i].virt = 0;
            g_drm_maps[i].pid = 0;
        }
    }
}

static uint32_t g_drm_seq = 1u;
static int g_drm_ready;

static int drm_call_once(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS],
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
        {
            uint32_t now = timer_get_ticks();
            uint32_t elapsed = (uint32_t)(now - start);
            if (elapsed >= DRM_RPC_TIMEOUT_TICKS)
                return -1;
            /* L1.5: полностью событийное ожидание — блокируем задачу до
             * прихода ответа в почту (пробуждение в ipc_mail_send_ex) или
             * таймаута. Без sched_yield()-цикла и без hlt-опроса. */
            if (!ipc_mail_has(proc_current_pid(), DRM_RPC_RESP_TYPE)) {
                if (!sched_block_wait(SCHED_WAIT_MAIL, proc_current_pid(),
                                      DRM_RPC_RESP_TYPE,
                                      DRM_RPC_TIMEOUT_TICKS - elapsed))
                    sched_yield(); /* некого было перепланировать */
            }
        }
    }
    if (status_out)
        *status_out = status;
    if (len_out)
        *len_out = got;
    return 0;
}

void drm_kms_init(void)
{
    struct sys_userdrv_info ui;
    int32_t status = -1;

    g_drm_ready = 0;
    drm_wm_init();
    if (!usrdrv_info(DRM_RPC_DRIVER_NAME, &ui) ||
        ui.state != USRDRV_STATE_RUNNING || ui.pid <= 0) {
        klog_print(KLOG_INFO,
                   "[drm] external driver drm-kms not loaded; card0 unavailable\n");
        return;
    }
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
    args[0] = card;
    if (drm_call_once(DRM_RPC_OP_INFO, args, &status, out, sizeof(*out),
                      &got) != 0 || status != 1 ||
        got < sizeof(*out))
        return 0;
    out->caps |= DRM_CAP_RENDER_NODE;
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
        status != 0)
        return -1;
    /* Драйвер сам вызвал SYS_DRV_FB_SET и перенастроил framebuffer-консоль
     * через ядро; modeset сбрасывает пул FB, поэтому окна тоже сбрасываем. */
    drm_wm_reset();
    status_refresh();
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
        status != 0)
        return -1;
    drm_wm_reset();
    status_refresh();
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
    drm_wm_forget_fb(id);
    drm_render_fb_forget(id);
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

int drm_kms_fb_map(uint32_t card, uint32_t id, uint32_t *virt_out)
{
    struct sys_drm_fb_info fi;
    uint64_t phys;
    uint32_t virt = 0;

    if (!virt_out || card != 0 || !drm_kms_ready())
        return -1;
    if (!drm_kms_fb_info(card, id, &fi) || fi.size == 0)
        return -1;
    phys = (uint64_t)fi.phys_lo | ((uint64_t)fi.phys_hi << 32);
    if (proc_user_map_fb_current(phys, fi.size, &virt) != 0)
        return -1;
    drm_map_track(proc_current_pid(), virt, (fi.size + 4095u) / 4096u);
    *virt_out = virt;
    return 0;
}

int drm_kms_fb_unmap(uint32_t card, uint32_t id, uint32_t virt)
{
    struct sys_drm_fb_info fi;
    int pid = proc_current_pid();
    uint32_t pages = 0;

    if (card != 0 || virt == 0 || !drm_kms_ready())
        return -1;
    /* После modeset таблица FB в drm-kms сбрасывается, и старый id может
     * уже не существовать. Используем сохранённый размер маппинга, чтобы
     * не терять адресное пространство процесса. */
    if (drm_kms_fb_info(card, id, &fi) && fi.size > 0)
        pages = (fi.size + 4095u) / 4096u;
    if (pages == 0) {
        int tracked = drm_map_untrack(pid, virt);
        pages = tracked > 0 ? (uint32_t)tracked : 0u;
    } else {
        (void)drm_map_untrack(pid, virt);
    }
    if (pages == 0)
        return -1;
    return proc_user_unmap_shared(pid, virt, pages) == 0 ? 0 : -1;
}

static int drm_send_async(uint32_t op, const uint32_t args[DRM_RPC_MAX_ARGS])
{
    struct sys_userdrv_info ui;
    drm_rpc_request_t req;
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
    return ipc_mail_send(ui.pid, DRM_RPC_REQ_TYPE, &req, sizeof(req)) == 0
               ? 0 : -1;
}

int drm_kms_flip_fence(uint32_t card, uint32_t id, uint32_t flags,
                       uint32_t fence_id, uint32_t generation)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };

    if (card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = id;
    args[2] = flags;
    args[3] = fence_id;
    args[4] = generation;
    {
        uint64_t perf_t0 = meteorit_perf_now_us();
        int rc = drm_send_async(DRM_RPC_OP_FLIP_ASYNC, args);
        meteorit_perf_record(METEORIT_PERF_PAGE_FLIP, perf_t0, 0);
        if (rc != 0)
            return -1;
    }
    drm_wm_invalidate_card();
    return 0;
}

int drm_kms_flip(uint32_t card, uint32_t id, uint32_t flags)
{
    return drm_kms_flip_fence(card, id, flags, 0u, 0u);
}

int drm_kms_plane_set(uint32_t card, const struct sys_drm_plane_req *req)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;
    uint16_t px, py, pw, ph;

    if (!req || card != 0 || !drm_kms_ready() ||
        req->plane >= DRM_PLANE_COUNT)
        return -1;
    if (req->x < -32768 || req->x > 32767 ||
        req->y < -32768 || req->y > 32767 ||
        req->width > 65535u || req->height > 65535u ||
        req->hot_x < 0 || req->hot_x > 63 ||
        req->hot_y < 0 || req->hot_y > 63)
        return -1;
    px = (uint16_t)(int16_t)req->x;
    py = (uint16_t)(int16_t)req->y;
    pw = (uint16_t)req->width;
    ph = (uint16_t)req->height;
    args[0] = card;
    args[1] = req->plane;
    args[2] = req->fb_id;
    args[3] = (uint32_t)px | ((uint32_t)py << 16);
    args[4] = (uint32_t)pw | ((uint32_t)ph << 16);
    args[5] = ((uint32_t)req->hot_x & 0xFFu) |
              (((uint32_t)req->hot_y & 0xFFu) << 8) |
              ((req->flags & 0xFFFFu) << 16);
    if (drm_call_once(DRM_RPC_OP_PLANE_SET, args, &status, 0, 0, 0) != 0 ||
        status != 0)
        return -1;
    if (req->plane == DRM_PLANE_PRIMARY)
        drm_wm_invalidate_card();
    return 0;
}

int drm_kms_plane_get(uint32_t card, uint32_t plane,
                      struct sys_drm_plane_info *out)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;
    uint32_t got = 0;

    if (!out || card != 0 || plane >= DRM_PLANE_COUNT || !drm_kms_ready())
        return 0;
    args[0] = card;
    args[1] = plane;
    if (drm_call_once(DRM_RPC_OP_PLANE_GET, args, &status, out, sizeof(*out),
                      &got) != 0 || status != 1 || got < sizeof(*out))
        return 0;
    return 1;
}

int drm_kms_vblank_wait(uint32_t card, uint32_t timeout_ms)
{
    uint32_t args[DRM_RPC_MAX_ARGS] = { 0 };
    int32_t status = -1;

    if (card != 0 || !drm_kms_ready())
        return -1;
    args[0] = card;
    args[1] = timeout_ms;
    if (drm_call_once(DRM_RPC_OP_VBLANK_WAIT, args, &status, 0, 0, 0) != 0 ||
        status != 0)
        return -1;
    return 0;
}

int drm_kms_release_owner(int pid)
{
    uint32_t id;
    int removed = 0;

    if (pid <= 0 || !drm_kms_ready())
        return 0;
    /* If an owned FB is on scanout, first return scanout to console FB 1
     * so that it can be destroyed and VRAM is released for the next
     * compositor instance. */
    for (id = 2u; id < DRM_MAX_FBS; id++) {
        struct sys_drm_fb_info fi;
        if (drm_kms_fb_info(0, id, &fi) && fi.owner == (uint32_t)pid &&
            (fi.flags & DRM_FB_ACTIVE)) {
            /* Console FB is always fb id 1 (DRM_CONSOLE_FB_ID). */
            (void)drm_kms_flip(0, 1u, 0);
            break;
        }
    }
    for (id = 2u; id < DRM_MAX_FBS; id++) {
        struct sys_drm_fb_info fi;
        if (!drm_kms_fb_info(0, id, &fi))
            continue;
        if (fi.owner != (uint32_t)pid)
            continue;
        if (drm_kms_fb_destroy(0, id) == 0)
            removed++;
    }
    drm_render_release_owner(pid);
    return removed;
}

/* --- L2.4: render-node BO ownership -------------------------------------- */
#define DRM_RENDER_FB_MAX 32u

typedef struct drm_render_fb {
    uint32_t id;
    int owner_pid;
} drm_render_fb_t;

static drm_render_fb_t g_render_fbs[DRM_RENDER_FB_MAX];

int drm_render_fb_track(uint32_t id, int owner_pid)
{
    unsigned i;
    int free_slot = -1;

    if (!id || owner_pid <= 0)
        return -1;
    for (i = 0u; i < DRM_RENDER_FB_MAX; i++) {
        if (g_render_fbs[i].id == id) {
            g_render_fbs[i].owner_pid = owner_pid;
            return 0;
        }
        if (g_render_fbs[i].id == 0u && free_slot < 0)
            free_slot = (int)i;
    }
    if (free_slot < 0)
        return -1;
    g_render_fbs[free_slot].id = id;
    g_render_fbs[free_slot].owner_pid = owner_pid;
    return 0;
}

int drm_render_fb_owned(uint32_t id, int owner_pid)
{
    unsigned i;

    if (!id || owner_pid <= 0)
        return 0;
    for (i = 0u; i < DRM_RENDER_FB_MAX; i++) {
        if (g_render_fbs[i].id == id)
            return g_render_fbs[i].owner_pid == owner_pid;
    }
    return 0;
}

void drm_render_fb_forget(uint32_t id)
{
    unsigned i;

    if (!id)
        return;
    for (i = 0u; i < DRM_RENDER_FB_MAX; i++) {
        if (g_render_fbs[i].id == id) {
            g_render_fbs[i].id = 0u;
            g_render_fbs[i].owner_pid = 0;
        }
    }
}

void drm_render_release_owner(int pid)
{
    unsigned i;

    if (pid <= 0)
        return;
    for (i = 0u; i < DRM_RENDER_FB_MAX; i++) {
        if (g_render_fbs[i].id != 0u && g_render_fbs[i].owner_pid == pid) {
            g_render_fbs[i].id = 0u;
            g_render_fbs[i].owner_pid = 0;
        }
    }
}
