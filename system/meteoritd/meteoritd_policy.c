#include "meteoritd_policy.h"

#include "system/meteoritd/meteoritd_ipc.h"

int md_policy_generation_allowed(uint16_t op, uint32_t req_gen,
                                 uint32_t server_gen)
{
    if (server_gen == 0u)
        return 0;
    if (op == MD_OP_PING || op == MD_OP_GET_INFO || op == MD_OP_GET_STATS ||
        op == MD_OP_ABI_INFO || op == MD_OP_STATS_V2 || op == MD_OP_HELLO ||
        op == MD_OP_WM_ATTACH || op == MD_OP_WM_LAUNCH ||
        op == MD_OP_SERVICE_REGISTER ||
        /* Чтение списка окон и управление ими из внешнего shell:
         * доступ проверяется в обработчике (md_wm_may_manage). */
        op == MD_OP_WM_COUNT || op == MD_OP_WM_SURFACE ||
        op == MD_OP_WM_FOCUS || op == MD_OP_WM_RAISE ||
        op == MD_OP_WM_MINIMIZE || op == MD_OP_WM_MAXIMIZE ||
        op == MD_OP_WM_CLOSE)
        return 1;
    return req_gen != 0u && req_gen == server_gen;
}

static uint32_t md_policy_right_for_op(uint16_t op)
{
    switch (op) {
    case MD_OP_ATTACH:
    case MD_OP_ATTACH_MEM:
    case MD_OP_DAMAGE:
    case MD_OP_COMMIT:
    case MD_OP_DESTROY_SURFACE:
    case MD_OP_MOVE:
    case MD_OP_RESIZE:
    case MD_OP_MINIMIZE:
    case MD_OP_FOCUS:
    case MD_OP_RAISE:
    case MD_OP_LOWER:
    case MD_OP_SET_TITLE:
    case MD_OP_SET_ICON:
    case MD_OP_SET_BUTTONS:
    case MD_OP_SET_CURSOR:
    case MD_OP_REQUEST_FRAME:
        return MD_RIGHT_WRITE;
    case MD_OP_FRAME_DONE:
        return MD_RIGHT_DISPLAY;
    case MD_OP_FENCE_WAIT:
        return MD_RIGHT_READ;
    default:
        return 0u;
    }
}

int md_policy_authorize(const md_compositor_t *c, int32_t sender_pid,
                        uint16_t op, uint32_t surface_id,
                        int32_t claimed_pid)
{
    const md_surface_t *s;
    uint32_t need;

    if (sender_pid <= 0)
        return MD_ERR_DENIED;
    if (claimed_pid > 0 && claimed_pid != sender_pid)
        return MD_ERR_DENIED;
    switch (op) {
    case MD_OP_PING:
    case MD_OP_GET_INFO:
    case MD_OP_GET_STATS:
    case MD_OP_ABI_INFO:
    case MD_OP_STATS_V2:
    case MD_OP_HELLO:
    case MD_OP_WM_ATTACH:
    case MD_OP_WM_COUNT:
    case MD_OP_WM_SURFACE:
    case MD_OP_WM_FOCUS:
    case MD_OP_WM_MOVE:
    case MD_OP_WM_RAISE:
    case MD_OP_WM_DECOR:
    case MD_OP_WM_MINIMIZE:
    case MD_OP_WM_MAXIMIZE:
    case MD_OP_WM_CLOSE:
    case MD_OP_WM_CONFIGURE:
    case MD_OP_WM_LOWER:
    case MD_OP_WM_BEGIN_MOVE:
    case MD_OP_WM_BEGIN_RESIZE:
    case MD_OP_WM_CANCEL_GRAB:
    case MD_OP_WM_METRICS:
    case MD_OP_WM_LAUNCH:
    case MD_OP_SERVICE_REGISTER:
    case MD_OP_ACQUIRE_DISPLAY:
    case MD_OP_CREATE_SURFACE:
    case MD_OP_SET_RESOLUTION:
        return MD_OK;
    case MD_OP_FENCE_SIGNAL:
        return MD_OK;
    case MD_OP_DESTROY_SURFACE:
    case MD_OP_ATTACH:
    case MD_OP_ATTACH_MEM:
    case MD_OP_DAMAGE:
    case MD_OP_COMMIT:
    case MD_OP_FRAME_DONE:
    case MD_OP_FENCE_WAIT:
    case MD_OP_FOCUS:
    case MD_OP_MOVE:
    case MD_OP_RESIZE:
    case MD_OP_MINIMIZE:
    case MD_OP_RAISE:
    case MD_OP_LOWER:
    case MD_OP_SET_TITLE:
    case MD_OP_SET_ICON:
    case MD_OP_SET_BUTTONS:
    case MD_OP_SET_CURSOR:
    case MD_OP_REQUEST_FRAME:
        s = md_surface_get_const(c, surface_id);
        if (!s)
            return MD_ERR_NOT_FOUND;
        if (s->owner_pid != sender_pid)
            return MD_ERR_DENIED;
        if (s->generation != c->generation)
            return MD_ERR_STALE_GEN;
        need = md_policy_right_for_op(op);
        if (need != 0u && (s->rights & need) != need)
            return MD_ERR_DENIED;
        return MD_OK;
    default:
        return MD_ERR_UNSUPPORTED;
    }
}

static int md_policy_size_ok(uint32_t w, uint32_t h)
{
    return w > 0u && h > 0u && w <= 8192u && h <= 4320u &&
           (uint64_t)w * h <= (uint64_t)MD_MAX_BUFFER_BYTES / 4u;
}

static int md_policy_damage_ok(const md_ipc_msg_t *req)
{
    uint32_t i;
    if (!req || req->damage_count > MD_IPC_MAX_DAMAGE)
        return 0;
    for (i = 0; i < req->damage_count; i++) {
        int32_t x = req->damage[i][0], y = req->damage[i][1];
        int32_t w = req->damage[i][2], h = req->damage[i][3];
        if (w < 0 || h < 0 || w > 16384 || h > 16384)
            return 0;
        if ((int64_t)x + (int64_t)w > 0x7FFFFFFFLL ||
            (int64_t)y + (int64_t)h > 0x7FFFFFFFLL ||
            (int64_t)x + (int64_t)w < -0x7FFFFFFFLL ||
            (int64_t)y + (int64_t)h < -0x7FFFFFFFLL)
            return 0;
    }
    return 1;
}

int md_policy_validate_request(const md_ipc_msg_t *req)
{
    if (!req)
        return MD_ERR_INVALID;
    if (req->magic != MD_IPC_MAGIC ||
        req->damage_count > MD_IPC_MAX_DAMAGE)
        return MD_ERR_INVALID;
    /* 9.6.3: one-way COMMIT допускает флаг NO_REPLY; прочие биты flags
     * по-прежнему запрещены. */
    if (req->flags & ~MD_FLAG_NO_REPLY)
        return MD_ERR_INVALID;
    switch (req->op) {
    case MD_OP_PING:
    case MD_OP_GET_INFO:
    case MD_OP_GET_STATS:
    case MD_OP_ABI_INFO:
        return MD_OK;
    case MD_OP_HELLO:
        if (req->v[0] == 0u || req->v[0] > MD_IPC_V4_VERSION)
            return MD_ERR_INVALID;
        if (req->v[1] & ~MD_IPC_CAP_ALL)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_STATS_V2:
        return req->v[0] <= 2u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_WM_ATTACH:
    case MD_OP_WM_COUNT:
        return MD_OK;
    case MD_OP_WM_SURFACE:
        /* page 0/1 — геометрия/флаги, page 2/3 — заголовок/иконка окна. */
        return req->v[1] <= 3u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_WM_FOCUS:
    case MD_OP_WM_RAISE:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_WM_MOVE:
        if (req->v[0] == 0u)
            return MD_ERR_INVALID;
        if ((int32_t)req->v[1] < -1048576 || (int32_t)req->v[1] > 1048576 ||
            (int32_t)req->v[2] < -1048576 || (int32_t)req->v[2] > 1048576)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_WM_DECOR:
        return (req->v[0] != 0u && req->v[1] <= 1u) ? MD_OK
                                                     : MD_ERR_INVALID;
    case MD_OP_WM_MINIMIZE:
        return (req->v[0] != 0u && req->v[1] <= 1u) ? MD_OK
                                                     : MD_ERR_INVALID;
    case MD_OP_WM_MAXIMIZE:
        return (req->v[0] != 0u && req->v[1] <= 2u) ? MD_OK
                                                     : MD_ERR_INVALID;
    case MD_OP_WM_CLOSE:
    case MD_OP_WM_LOWER:
    case MD_OP_WM_BEGIN_MOVE:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_WM_BEGIN_RESIZE:
        return (req->v[0] != 0u && req->v[1] >= MD_HIT_RESIZE_E &&
                req->v[1] <= MD_HIT_RESIZE_NE) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_WM_CONFIGURE:
        if (req->v[0] == 0u ||
            !md_policy_size_ok(req->v[3], req->v[4]))
            return MD_ERR_INVALID;
        if ((int32_t)req->v[1] < -1048576 || (int32_t)req->v[1] > 1048576 ||
            (int32_t)req->v[2] < -1048576 || (int32_t)req->v[2] > 1048576)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_WM_CANCEL_GRAB:
    case MD_OP_WM_METRICS:
        return MD_OK;
    case MD_OP_WM_LAUNCH:
        return (req->v[0] >= MD_PROGRAM_TERMINAL &&
                req->v[0] <= MD_PROGRAM_MAX) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_SERVICE_REGISTER:
        return (req->v[0] >= MD_SERVICE_SHELL &&
                req->v[0] <= MD_SERVICE_WM) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_ACQUIRE_DISPLAY:
        return MD_OK;
    case MD_OP_CREATE_SURFACE:
        if (!md_policy_size_ok(req->v[0], req->v[1]))
            return MD_ERR_INVALID;
        if (req->v[2] & ~(MD_SURF_FOCUSABLE | MD_SURF_FULLSCREEN |
                          MD_SURF_DECORATED | MD_SURF_DIALOG |
                          MD_SURF_POPUP | MD_SURF_MENU |
                          MD_SURF_OVERRIDE_REDIRECT | MD_SURF_MAXIMIZED |
                          MD_SURF_MINIMIZED | MD_SURF_TRANSIENT |
                          MD_SURF_MODAL | MD_SURF_PARENT_MODAL))
            return MD_ERR_INVALID;
        if (req->v[3] > DELTA_FMT_ARGB8888_LE)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_DESTROY_SURFACE:
    case MD_OP_FOCUS:
    case MD_OP_RAISE:
    case MD_OP_LOWER:
    case MD_OP_FRAME_DONE:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_SET_TITLE:
    case MD_OP_SET_ICON:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_SET_BUTTONS:
        return (req->v[0] != 0u && req->v[1] <= 7u) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_REQUEST_FRAME:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_FENCE_SIGNAL:
        return req->v[0] != 0u ? MD_OK : MD_ERR_INVALID;
    case MD_OP_ATTACH:
    case MD_OP_ATTACH_MEM:
        if (req->v[0] == 0u || req->v[1] == 0u || req->v[2] == 0u ||
            req->v[2] > MD_MAX_BUFFER_BYTES)
            return MD_ERR_INVALID;
        if (req->v[3] != 0u &&
            (req->v[3] < 4u || (req->v[3] & 3u) != 0u ||
             req->v[3] > MD_MAX_BUFFER_BYTES))
            return MD_ERR_INVALID;
        if (req->v[4] > DELTA_FMT_ARGB8888_LE)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_DAMAGE:
        if (req->v[0] == 0u || req->damage_count == 0u)
            return MD_ERR_INVALID;
        return md_policy_damage_ok(req) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_COMMIT:
        if (req->v[0] == 0u || req->v[1] == 0u ||
            req->v[3] >= MD_MAX_BUFFERS)
            return MD_ERR_INVALID;
        return md_policy_damage_ok(req) ? MD_OK : MD_ERR_INVALID;
    case MD_OP_FENCE_WAIT:
        return (req->v[0] != 0u && req->v[1] != 0u) ? MD_OK
                                                       : MD_ERR_INVALID;
    case MD_OP_MOVE:
        if (req->v[0] == 0u)
            return MD_ERR_INVALID;
        if ((int32_t)req->v[1] < -1048576 || (int32_t)req->v[1] > 1048576 ||
            (int32_t)req->v[2] < -1048576 || (int32_t)req->v[2] > 1048576)
            return MD_ERR_INVALID;
        return MD_OK;
    case MD_OP_RESIZE:
        return (req->v[0] != 0u && md_policy_size_ok(req->v[1], req->v[2]))
                   ? MD_OK : MD_ERR_INVALID;
    case MD_OP_MINIMIZE:
        return (req->v[0] != 0u && req->v[1] <= 1u) ? MD_OK
                                                       : MD_ERR_INVALID;
    case MD_OP_SET_CURSOR:
        return (req->v[0] != 0u && req->v[1] < MD_CURSOR_COUNT) ? MD_OK :
               MD_ERR_INVALID;
    case MD_OP_SET_RESOLUTION:
        return md_policy_size_ok(req->v[0], req->v[1]) ? MD_OK
                                                        : MD_ERR_INVALID;
    default:
        return MD_ERR_UNSUPPORTED;
    }
}

int md_policy_check_request(const md_compositor_t *c, int32_t sender_pid,
                            const md_ipc_msg_t *req)
{
    int st;
    if (!c || !req)
        return MD_ERR_INVALID;
    if (sender_pid <= 0)
        return MD_ERR_DENIED;
    if (req->pid > 0 && req->pid != sender_pid)
        return MD_ERR_DENIED;
    if (!md_policy_generation_allowed(req->op, req->generation,
                                      md_generation(c)))
        return MD_ERR_STALE_GEN;
    st = md_policy_validate_request(req);
    if (st != MD_OK)
        return st;
    return md_policy_authorize(c, sender_pid, req->op, req->v[0],
                               sender_pid);
}
