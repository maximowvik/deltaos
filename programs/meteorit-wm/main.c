/* programs/meteorit-wm/main.c — оконный менеджер Meteorit (Wayland-роль WM).
 *
 * Композитор meteorit-compositor владеет поверхностями, буферами, damage,
 * композитингом содержимого, DRM и маршрутизацией ввода. Этот процесс —
 * отдельный WM-клиент: получает события ввода/окон по MD_IPC, принимает
 * политику фокуса, стека, перемещения/ресайза, maximize/minimize/close и
 * сообщает решения композитору через MD_OP_WM_*. */
#include "libdelta.h"
#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"

static int32_t g_server_pid;
static uint32_t g_generation;
static uint32_t g_seq;
static uint32_t g_screen_w, g_screen_h;
static uint32_t g_taskbar_h, g_border_w, g_titlebar_h, g_title_gap;

static void wm_zero(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0u;
}

static void wm_put_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s && *pos + 1u < cap)
        buf[(*pos)++] = *s++;
    if (pos && *pos < cap)
        buf[*pos] = '\0';
}

static void wm_put_uint(char *buf, unsigned *pos, unsigned cap, uint32_t v)
{
    char tmp[12];
    unsigned n = 0u, i;
    if (v == 0u)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0u; i < n && *pos + 1u < cap; i++)
        buf[(*pos)++] = tmp[n - 1u - i];
    if (pos && *pos < cap)
        buf[*pos] = '\0';
}

static void wm_log(const char *s)
{
    delta_serial_print(s);
}

static void wm_log_kv(const char *tag, const char *key, uint32_t v)
{
    char line[160];
    unsigned pos = 0u;
    wm_put_str(line, &pos, sizeof(line), tag);
    wm_put_str(line, &pos, sizeof(line), key);
    wm_put_uint(line, &pos, sizeof(line), v);
    wm_put_str(line, &pos, sizeof(line), "\n");
    wm_log(line);
}

/* Пока WM ждёт синхронный ответ (wm_call), входящие EVENT-сообщения
 * нельзя оставлять в mailbox: при переполнении 64 слотов сервер не сможет
 * положить ответ, и WM навсегда застрянет в reconnect. Откладываем события
 * в локальную очередь и разбираем их в основном цикле. */
#define WM_PENDING_MAX 64u
static md_ipc_msg_t g_pending[WM_PENDING_MAX];
static unsigned g_pending_head, g_pending_tail, g_pending_count;

static void wm_pending_push(const md_ipc_msg_t *ev)
{
    if (!ev)
        return;
    if (g_pending_count >= WM_PENDING_MAX) {
        g_pending_head = (g_pending_head + 1u) % WM_PENDING_MAX;
        g_pending_count--;
    }
    g_pending[g_pending_tail] = *ev;
    g_pending_tail = (g_pending_tail + 1u) % WM_PENDING_MAX;
    g_pending_count++;
}

static int wm_pending_pop(md_ipc_msg_t *ev)
{
    if (!ev || g_pending_count == 0u)
        return 0;
    *ev = g_pending[g_pending_head];
    g_pending_head = (g_pending_head + 1u) % WM_PENDING_MAX;
    g_pending_count--;
    return 1;
}

/* Запущенные WM приложения — её дочерние процессы: без неблокирующего
 * wait они после выхода остаются зомби в таблице процессов. */
static void wm_reap_children(void)
{
    int status = 0;
    int guard = 0;
    while (guard++ < 16) {
        int pid = delta_try_wait(0, &status);
        if (pid <= 0)
            break;
        wm_log_kv("METEORIT-WM: reaped pid=", "", (uint32_t)pid);
    }
}

static int32_t wm_find_server(void)
{
    int32_t pid = (int32_t)delta_find_process("meteorit-compositor.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteorit-compositor");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd");
    return pid;
}

static int wm_call(uint16_t op, const uint32_t args[6], uint32_t out[6],
                   int32_t *status_out)
{
    md_ipc_msg_t req, resp;
    unsigned i;
    if (g_server_pid <= 0)
        return -1;
    wm_zero(&req, (unsigned)sizeof(req));
    req.magic = MD_IPC_MAGIC;
    req.kind = MD_IPC_KIND_REQ;
    req.op = op;
    req.pid = delta_getpid();
    req.seq = ++g_seq;
    req.generation = g_generation;
    req.status = 0;
    req.flags = 0u;
    req.damage_count = 0u;
    req.wire_version = 0u;
    for (i = 0u; i < 6u; i++)
        req.v[i] = args ? args[i] : 0u;
    if (md_ipc_send_msg(g_server_pid, MD_IPC_REQ_TYPE, &req) != 0)
        return -1;
    {
        uint32_t start = delta_uptime_ms();
        while ((uint32_t)(delta_uptime_ms() - start) < 1000u) {
            while (md_ipc_recv_msg(MD_IPC_RESP_TYPE, &resp) == 0) {
                if (resp.seq == req.seq) {
                    if (status_out)
                        *status_out = resp.status;
                    if (out) {
                        for (i = 0u; i < 6u; i++)
                            out[i] = resp.v[i];
                    }
                    return 0;
                }
            }
            {
                md_ipc_msg_t ev;
                unsigned n = 0u;
                while (n++ < 16u &&
                       md_ipc_recv_msg(MD_IPC_EVENT_TYPE, &ev) == 0)
                    wm_pending_push(&ev);
            }
            (void)delta_ipc_wait(0u, 2u);
        }
    }
    return -1;
}

static int wm_query_metrics(void)
{
    uint32_t a[6] = {0, 0, 0, 0, 0, 0};
    uint32_t out[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    if (wm_call(MD_OP_WM_METRICS, a, out, &st) != 0 || st != MD_OK)
        return -1;
    g_screen_w = out[0];
    g_screen_h = out[1];
    g_taskbar_h = out[2];
    g_border_w = out[3];
    g_titlebar_h = out[4];
    g_title_gap = out[5];
    {
        char line[160];
        unsigned pos = 0u;
        wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: metrics ");
        wm_put_uint(line, &pos, sizeof(line), g_screen_w);
        wm_put_str(line, &pos, sizeof(line), "x");
        wm_put_uint(line, &pos, sizeof(line), g_screen_h);
        wm_put_str(line, &pos, sizeof(line), " taskbar=");
        wm_put_uint(line, &pos, sizeof(line), g_taskbar_h);
        wm_put_str(line, &pos, sizeof(line), " border=");
        wm_put_uint(line, &pos, sizeof(line), g_border_w);
        wm_put_str(line, &pos, sizeof(line), " title=");
        wm_put_uint(line, &pos, sizeof(line), g_titlebar_h + g_title_gap);
        wm_put_str(line, &pos, sizeof(line), "\n");
        wm_log(line);
    }
    return 0;
}

static int wm_attach(void)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t out[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    char line[192];
    unsigned pos = 0u;

    g_generation = 0u;
    if (wm_call(MD_OP_WM_ATTACH, args, out, &st) != 0 || st != MD_OK)
        return -1;
    g_generation = out[0];
    wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: ATTACHED pid=");
    wm_put_uint(line, &pos, sizeof(line), (uint32_t)delta_getpid());
    wm_put_str(line, &pos, sizeof(line), " gen=");
    wm_put_uint(line, &pos, sizeof(line), out[0]);
    wm_put_str(line, &pos, sizeof(line), " size=");
    wm_put_uint(line, &pos, sizeof(line), out[1]);
    wm_put_str(line, &pos, sizeof(line), "x");
    wm_put_uint(line, &pos, sizeof(line), out[2]);
    wm_put_str(line, &pos, sizeof(line), " windows=");
    wm_put_uint(line, &pos, sizeof(line), out[3]);
    wm_put_str(line, &pos, sizeof(line), " focus=");
    wm_put_uint(line, &pos, sizeof(line), out[4]);
    wm_put_str(line, &pos, sizeof(line), "\n");
    wm_log(line);
    (void)wm_query_metrics();
    return 0;
}

static void wm_launch_program(uint32_t program_id, uint32_t requester)
{
    const char *path = 0;
    const char *args = "";
    char saved[160];
    char line[160];
    unsigned pos = 0u, n;
    int32_t pid;

    switch (program_id) {
    case MD_PROGRAM_TERMINAL:
        path = "/system/bin/cmd.elf"; args = ""; break;
    case MD_PROGRAM_BTOP:
        path = "/system/bin/cmd.elf"; args = "--open=/programs/btop.elf"; break;
    case MD_PROGRAM_MC:
    case MD_PROGRAM_FILES:
        path = "/system/bin/apps/filemanager.elf"; args = ""; break;
    case MD_PROGRAM_GLCUBE:
        path = "/programs/windows_gl_cube.elf"; break;
    case MD_PROGRAM_NOTEPAD:
        path = "/system/bin/apps/notepad.elf"; break;
    case MD_PROGRAM_GALLERY:
        path = "/programs/widgets-gallery.elf"; break;
    case MD_PROGRAM_SOUND:
        path = "/system/bin/meteorit/meteorit-sound.elf"; break;
    case MD_PROGRAM_PLAYER:
        path = "/system/bin/meteorit/meteorit-player.elf"; break;
    case MD_PROGRAM_VIEWER:
        path = "/system/bin/meteorit/meteorit-viewer.elf"; break;
    case MD_PROGRAM_ENV_DESKTOP:
        path = "/system/bin/env-desktop.elf"; break;
    case MD_PROGRAM_SHUTDOWN:
        path = "/system/bin/meteorit/meteorit-power-dialog.elf"; break;
    default:
        wm_log_kv("METEORIT-WM: launch unknown id=", "", program_id);
        return;
    }
    saved[0] = '\0';
    n = delta_prog_args(saved, (unsigned)sizeof(saved) - 1u);
    if (n >= sizeof(saved)) n = (unsigned)sizeof(saved) - 1u;
    saved[n] = '\0';
    (void)delta_set_prog_args(args);
    pid = delta_spawn(path, 0u);
    (void)delta_set_prog_args(saved);
    wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: launch id=");
    wm_put_uint(line, &pos, sizeof(line), program_id);
    wm_put_str(line, &pos, sizeof(line), " pid=");
    wm_put_uint(line, &pos, sizeof(line), (uint32_t)(pid > 0 ? pid : 0));
    wm_put_str(line, &pos, sizeof(line), " from=");
    wm_put_uint(line, &pos, sizeof(line), requester);
    wm_put_str(line, &pos, sizeof(line), "\n");
    wm_log(line);
}

static int wm_connect(void)
{
    for (;;) {
        int32_t pid = wm_find_server();
        if (pid > 0) {
            g_server_pid = pid;
            if (wm_attach() == 0) {
                uint32_t a[6] = {MD_SERVICE_WM, 0, 0, 0, 0, 0};
                uint32_t o[6] = {0, 0, 0, 0, 0, 0};
                int32_t st = 0;
                (void)wm_call(MD_OP_SERVICE_REGISTER, a, o, &st);
                return 0;
            }
        }
        delta_sleep(50u);
        delta_yield();
    }
}

static void wm_surface_p0(uint32_t idx, uint32_t out[6])
{
    uint32_t a[6] = {idx, 0u, 0u, 0u, 0u, 0u};
    int32_t st = 0;
    wm_zero(out, 6u * sizeof(uint32_t));
    (void)wm_call(MD_OP_WM_SURFACE, a, out, &st);
}

static void wm_surface_p1(uint32_t idx, uint32_t out[6])
{
    uint32_t a[6] = {idx, 1u, 0u, 0u, 0u, 0u};
    int32_t st = 0;
    wm_zero(out, 6u * sizeof(uint32_t));
    (void)wm_call(MD_OP_WM_SURFACE, a, out, &st);
}

static int wm_info_by_sid(uint32_t sid, int32_t *x, int32_t *y,
                          uint32_t *w, uint32_t *h, uint32_t *flags,
                          uint32_t *minimized, uint32_t *focused)
{
    uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
    uint32_t co[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    uint32_t n, i;
    if (!sid || wm_call(MD_OP_WM_COUNT, ca, co, &st) != 0 || st != MD_OK)
        return 0;
    n = co[3];
    if (n > MD_MAX_SURFACES)
        n = MD_MAX_SURFACES;
    for (i = 0u; i < n; i++) {
        uint32_t p[6], f[6];
        wm_surface_p0(i, p);
        if (p[0] != sid)
            continue;
        wm_surface_p1(i, f);
        if (x) *x = (int32_t)p[2];
        if (y) *y = (int32_t)p[3];
        if (w) *w = p[4];
        if (h) *h = p[5];
        if (flags) *flags = f[0];
        if (minimized) *minimized = f[2];
        if (focused) *focused = f[3];
        return 1;
    }
    return 0;
}

static void wm_log_surfaces(uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count && i < 16u; i++) {
        uint32_t p[6], f[6];
        char line[224];
        unsigned pos = 0u;
        wm_surface_p0(i, p);
        wm_surface_p1(i, f);
        if (!p[0])
            continue;
        wm_put_str(line, &pos, sizeof(line), "METEORIT-WM: window id=");
        wm_put_uint(line, &pos, sizeof(line), p[0]);
        wm_put_str(line, &pos, sizeof(line), " owner=");
        wm_put_uint(line, &pos, sizeof(line), p[1]);
        wm_put_str(line, &pos, sizeof(line), " geom=");
        wm_put_uint(line, &pos, sizeof(line), p[2]);
        wm_put_str(line, &pos, sizeof(line), ",");
        wm_put_uint(line, &pos, sizeof(line), p[3]);
        wm_put_str(line, &pos, sizeof(line), ",");
        wm_put_uint(line, &pos, sizeof(line), p[4]);
        wm_put_str(line, &pos, sizeof(line), "x");
        wm_put_uint(line, &pos, sizeof(line), p[5]);
        wm_put_str(line, &pos, sizeof(line), " flags=");
        wm_put_uint(line, &pos, sizeof(line), f[0]);
        wm_put_str(line, &pos, sizeof(line), " focused=");
        wm_put_uint(line, &pos, sizeof(line), f[3]);
        wm_put_str(line, &pos, sizeof(line), "\n");
        wm_log(line);
    }
}

static int wm_focus_raise(uint32_t sid)
{
    uint32_t a[6] = {sid, 0, 0, 0, 0, 0};
    uint32_t o[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    if (!sid)
        return -1;
    if (wm_call(MD_OP_WM_FOCUS, a, o, &st) != 0 || st != MD_OK)
        return -1;
    (void)wm_call(MD_OP_WM_RAISE, a, o, &st);
    return 0;
}

static uint32_t wm_topmost(uint32_t exclude_sid)
{
    uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
    uint32_t co[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    uint32_t n, i;
    if (wm_call(MD_OP_WM_COUNT, ca, co, &st) != 0 || st != MD_OK)
        return 0u;
    n = co[3];
    if (n > MD_MAX_SURFACES)
        n = MD_MAX_SURFACES;
    for (i = n; i > 0u; i--) {
        uint32_t p[6], f[6];
        wm_surface_p0(i - 1u, p);
        wm_surface_p1(i - 1u, f);
        if (!p[0] || p[0] == exclude_sid)
            continue;
        if (!f[1] || f[2] || (f[0] & MD_SURF_OVERRIDE_REDIRECT))
            continue;
        return p[0];
    }
    return 0u;
}

static void wm_cycle_focus(int forward)
{
    uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
    uint32_t co[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0, idx = -1;
    uint32_t n, i, cur;
    if (wm_call(MD_OP_WM_COUNT, ca, co, &st) != 0 || st != MD_OK)
        return;
    cur = co[1];
    n = co[3];
    if (n > MD_MAX_SURFACES)
        n = MD_MAX_SURFACES;
    for (i = 0u; i < n; i++) {
        uint32_t p[6];
        wm_surface_p0(i, p);
        if (p[0] == cur) { idx = (int)i; break; }
    }
    for (i = 1u; i <= n; i++) {
        int j;
        uint32_t p[6], f[6];
        if (idx < 0)
            j = forward ? (int)n - 1 : 0;
        else if (forward)
            j = (int)((idx + (int)i) % (int)n);
        else
            j = (int)((idx + (int)n - (int)(i % n)) % (int)n);
        wm_surface_p0((uint32_t)j, p);
        wm_surface_p1((uint32_t)j, f);
        if (!p[0] || !f[1] || f[2] || (f[0] & MD_SURF_OVERRIDE_REDIRECT))
            continue;
        (void)wm_focus_raise(p[0]);
        wm_log_kv("METEORIT-WM: cycle id=", "", p[0]);
        return;
    }
}

static void wm_relayout(void)
{
    uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
    uint32_t co[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    int32_t screen_w = (int32_t)g_screen_w;
    int32_t screen_h = (int32_t)g_screen_h;
    int32_t work_h = screen_h - (int32_t)g_taskbar_h;
    int32_t border = (int32_t)g_border_w;
    int32_t top_off = (int32_t)(g_titlebar_h + g_title_gap);
    uint32_t n, i;
    if (screen_w <= 0 || work_h <= 0)
        return;
    if (wm_call(MD_OP_WM_COUNT, ca, co, &st) != 0 || st != MD_OK)
        return;
    n = co[3];
    if (n > MD_MAX_SURFACES)
        n = MD_MAX_SURFACES;
    for (i = 0u; i < n; i++) {
        uint32_t p[6], f[6];
        md_ipc_msg_t dummy;
        uint32_t a[6], o[6] = {0, 0, 0, 0, 0, 0};
        int32_t nx, ny, ow, oh, nw, nh;
        uint32_t flags;
        (void)dummy;
        wm_surface_p0(i, p);
        wm_surface_p1(i, f);
        if (!p[0] || f[2])
            continue;
        flags = f[0];
        nx = (int32_t)p[2];
        ny = (int32_t)p[3];
        nw = (int32_t)p[4];
        nh = (int32_t)p[5];
        ow = nw;
        oh = nh;
        if (flags & MD_SURF_FULLSCREEN) {
            nw = screen_w;
            nh = screen_h;
            nx = 0;
            ny = 0;
        } else if (flags & MD_SURF_DECORATED) {
            int32_t max_w = screen_w > border * 2 ? screen_w - border * 2 : 1;
            int32_t max_h = work_h > top_off + border ?
                            work_h - top_off - border : 1;
            if (max_w < 120) max_w = 120;
            if (max_h < 80 && work_h > top_off + border) max_h = 80;
            if (flags & MD_SURF_MAXIMIZED) {
                nw = max_w;
                nh = max_h;
                nx = border;
                ny = top_off;
            } else {
                int32_t min_x = border;
                int32_t max_x = screen_w - nw - border;
                int32_t min_y = top_off;
                int32_t max_y = work_h - nh - border;
                if (nw > max_w) nw = max_w;
                if (nh > max_h) nh = max_h;
                max_x = screen_w - nw - border;
                max_y = work_h - nh - border;
                if (max_x < min_x) max_x = min_x;
                if (max_y < min_y) max_y = min_y;
                if (nx < min_x) nx = min_x;
                if (nx > max_x) nx = max_x;
                if (ny < min_y) ny = min_y;
                if (ny > max_y) ny = max_y;
            }
        } else if (flags & (MD_SURF_POPUP | MD_SURF_MENU |
                            MD_SURF_OVERRIDE_REDIRECT)) {
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx + nw > screen_w && nw <= screen_w)
                nx = screen_w - nw;
            if (ny + nh > screen_h && nh <= screen_h)
                ny = screen_h - nh;
        }
        if (nx == (int32_t)p[2] && ny == (int32_t)p[3] &&
            nw == ow && nh == oh)
            continue;
        a[0] = p[0];
        a[1] = (uint32_t)nx;
        a[2] = (uint32_t)ny;
        a[3] = (uint32_t)nw;
        a[4] = (uint32_t)nh;
        a[5] = 0u;
        if (wm_call(MD_OP_WM_CONFIGURE, a, o, &st) == 0 && st == MD_OK)
            wm_log_kv("METEORIT-WM: relayout id=", "", p[0]);
    }
}

static void wm_handle_input(const md_ipc_msg_t *ev)
{
    uint32_t kind = ev->v[0];
    if (kind == 2u) {
        if (ev->v[1] == 1u) {
            uint32_t a[6] = {0, 0, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            (void)wm_call(MD_OP_WM_CANCEL_GRAB, a, o, &st);
        }
        return;
    }
    if (kind == 1u || kind == 2u) {
        uint32_t btn = ev->v[1];
        uint32_t sid = ev->v[4];
        uint32_t part = ev->v[5];
        if (kind != 1u || btn != 1u)
            return;
        if (part >= 0x100u) {
            uint32_t tk = part - 0x100u;
            if (tk == MD_TASKBAR_WINDOW && sid) {
                uint32_t flags = 0, minv = 0, foc = 0;
                if (wm_info_by_sid(sid, 0, 0, 0, 0, &flags, &minv, &foc)) {
                    if (minv) {
                        uint32_t a[6] = {sid, 0u, 0, 0, 0, 0};
                        uint32_t o[6] = {0, 0, 0, 0, 0, 0};
                        int32_t st = 0;
                        (void)wm_call(MD_OP_WM_MINIMIZE, a, o, &st);
                        (void)wm_focus_raise(sid);
                    } else if (foc) {
                        uint32_t a[6] = {sid, 1u, 0, 0, 0, 0};
                        uint32_t o[6] = {0, 0, 0, 0, 0, 0};
                        int32_t st = 0;
                        uint32_t top;
                        (void)wm_call(MD_OP_WM_MINIMIZE, a, o, &st);
                        top = wm_topmost(sid);
                        if (top)
                            (void)wm_focus_raise(top);
                    } else {
                        (void)wm_focus_raise(sid);
                    }
                    wm_log_kv("METEORIT-WM: taskbar id=", "", sid);
                }
            }
            return;
        }
        if (!sid)
            return;
        if (part == MD_HIT_CONTENT) {
            (void)wm_focus_raise(sid);
            return;
        }
        if (part == MD_HIT_TITLE) {
            uint32_t a[6] = {sid, 0, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            (void)wm_focus_raise(sid);
            (void)wm_call(MD_OP_WM_BEGIN_MOVE, a, o, &st);
            return;
        }
        if (part >= MD_HIT_RESIZE_E && part <= MD_HIT_RESIZE_NE) {
            uint32_t a[6] = {sid, part, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            (void)wm_focus_raise(sid);
            (void)wm_call(MD_OP_WM_BEGIN_RESIZE, a, o, &st);
            return;
        }
        if (part == MD_HIT_MIN) {
            uint32_t a[6] = {sid, 1u, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            uint32_t top;
            (void)wm_focus_raise(sid);
            (void)wm_call(MD_OP_WM_MINIMIZE, a, o, &st);
            top = wm_topmost(sid);
            if (top)
                (void)wm_focus_raise(top);
            return;
        }
        if (part == MD_HIT_MAX) {
            uint32_t a[6] = {sid, 2u, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            (void)wm_focus_raise(sid);
            (void)wm_call(MD_OP_WM_MAXIMIZE, a, o, &st);
            wm_log_kv("METEORIT-WM: maximize id=", "", sid);
            return;
        }
        if (part == MD_HIT_CLOSE) {
            uint32_t a[6] = {sid, 0, 0, 0, 0, 0};
            uint32_t o[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            (void)wm_focus_raise(sid);
            (void)wm_call(MD_OP_WM_CLOSE, a, o, &st);
            wm_log_kv("METEORIT-WM: close id=", "", sid);
            return;
        }
        return;
    }
    if (kind == 3u) {
        uint32_t key = ev->v[1];
        uint32_t mods = ev->v[2];
        if ((mods & MD_MOD_ALT) && key == 15u) {
            wm_cycle_focus(!(mods & MD_MOD_SHIFT));
        } else if ((mods & MD_MOD_ALT) && key == 62u) {
            uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
            uint32_t co[6] = {0, 0, 0, 0, 0, 0};
            int32_t st = 0;
            if (wm_call(MD_OP_WM_COUNT, ca, co, &st) == 0 && st == MD_OK &&
                co[1] != 0u) {
                uint32_t a[6] = {co[1], 0, 0, 0, 0, 0};
                uint32_t o[6] = {0, 0, 0, 0, 0, 0};
                (void)wm_call(MD_OP_WM_CLOSE, a, o, &st);
            }
        }
    }
}

static void wm_handle_window(const md_ipc_msg_t *ev)
{
    uint32_t subtype = ev->v[0];
    uint32_t sid = ev->v[1];
    if (subtype == 1u) {
        wm_log_kv("METEORIT-WM: map id=", "", sid);
    } else if (subtype == 2u) {
        uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
        uint32_t co[6] = {0, 0, 0, 0, 0, 0};
        int32_t st = 0;
        wm_log_kv("METEORIT-WM: unmap id=", "", sid);
        if (wm_call(MD_OP_WM_COUNT, ca, co, &st) == 0 && st == MD_OK &&
            co[1] == sid) {
            uint32_t top = wm_topmost(sid);
            if (top)
                (void)wm_focus_raise(top);
        }
    }
}

static int wm_next_event(md_ipc_msg_t *ev)
{
    if (wm_pending_pop(ev))
        return 0;
    return md_ipc_recv_msg(MD_IPC_EVENT_TYPE, ev);
}

static void wm_dispatch_event(const md_ipc_msg_t *ev)
{
    if (!ev || ev->magic != MD_IPC_MAGIC ||
        ev->kind != MD_IPC_KIND_EVENT)
        return;
    if (ev->op == MD_EVENT_WM_INPUT)
        wm_handle_input(ev);
    else if (ev->op == MD_EVENT_WM_WINDOW)
        wm_handle_window(ev);
    else if (ev->op == MD_EVENT_WM_LAUNCH)
        wm_launch_program(ev->v[0], ev->v[1]);
    else if (ev->op == MD_EVENT_WM_OUTPUT) {
        (void)wm_query_metrics();
        wm_relayout();
    }
}

int delta_main(unsigned drive)
{
    uint32_t last_count = 0xFFFFFFFFu;
    uint32_t last_focus = 0xFFFFFFFFu;
    uint32_t last_status_ms = 0u;
    int focus_tested = 0;
    (void)drive;

    wm_connect();
    for (;;) {
        md_ipc_msg_t ev;
        int guard = 0;
        int had = 0;
        wm_reap_children();
        while (guard++ < 64 && wm_next_event(&ev) == 0) {
            had = 1;
            wm_dispatch_event(&ev);
        }
        {
            uint32_t now = delta_uptime_ms();
            if (now - last_status_ms >= 500u) {
                uint32_t args[6] = {0, 0, 0, 0, 0, 0};
                uint32_t out[6] = {0, 0, 0, 0, 0, 0};
                int32_t st = 0;
                last_status_ms = now;
                if (wm_call(MD_OP_WM_COUNT, args, out, &st) != 0 ||
                    st != MD_OK) {
                    g_generation = 0u;
                    g_server_pid = 0;
                    wm_connect();
                    last_count = 0xFFFFFFFFu;
                    last_focus = 0xFFFFFFFFu;
                    focus_tested = 0;
                    continue;
                }
                {
                    uint32_t count = out[0], focus = out[1];
                    if (count != last_count || focus != last_focus) {
                        char line[128];
                        unsigned pos = 0u;
                        last_count = count;
                        last_focus = focus;
                        wm_put_str(line, &pos, sizeof(line),
                                   "METEORIT-WM: COUNT n=");
                        wm_put_uint(line, &pos, sizeof(line), count);
                        wm_put_str(line, &pos, sizeof(line), " focus=");
                        wm_put_uint(line, &pos, sizeof(line), focus);
                        wm_put_str(line, &pos, sizeof(line), "\n");
                        wm_log(line);
                        wm_log_surfaces(count);
                    }
                    if (!focus_tested && focus != 0u) {
                        uint32_t fa[6] = {focus, 0, 0, 0, 0, 0};
                        uint32_t fo[6] = {0, 0, 0, 0, 0, 0};
                        if (wm_call(MD_OP_WM_FOCUS, fa, fo, &st) == 0 &&
                            st == MD_OK) {
                            char line[96];
                            unsigned pos = 0u;
                            wm_put_str(line, &pos, sizeof(line),
                                       "METEORIT-WM: focus ok id=");
                            wm_put_uint(line, &pos, sizeof(line), focus);
                            wm_put_str(line, &pos, sizeof(line), "\n");
                            wm_log(line);
                        }
                        focus_tested = 1;
                    }
                }
            }
        }
        if (!had)
            (void)delta_ipc_wait(MD_IPC_EVENT_TYPE, 100u);
        else
            delta_yield();
    }
    return 0;
}
