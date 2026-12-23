#include "syscall_internal.h"
#include "meteorit_perf.h"

int syscall_drm_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_METEORIT_PERF_RECORD:
        if ((uint32_t)a1 >= METEORIT_PERF_OPS) {
            ret = (uint32_t)-1;
            break;
        }
        meteorit_perf_record_duration((int)(uint32_t)a1, a2, a3);
        ret = 0;
        break;
    case SYS_METEORIT_PERF_NOW:
        ret = (uint32_t)meteorit_perf_now_us();
        break;
    case SYS_METEORIT_PERF_FRAME:
        meteorit_perf_frame(a1);
        ret = 0;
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
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
