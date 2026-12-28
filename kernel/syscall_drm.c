#include "syscall_internal.h"
#include "meteorit_perf.h"
#include "meteorit_abi.h"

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
    case SYS_GPU_STATS: {
        struct sys_gpu_stats out;
        meteorit_perf_snapshot_t snap;
        if (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1,
                                         (uint32_t)sizeof(out))) {
            ret = 0u;
            break;
        }
        sys_memzero(&out, (uint32_t)sizeof(out));
        meteorit_perf_snapshot(&snap);
        out.active = 1u;
        out.frames = (uint32_t)snap.frames;
        out.fps_x100 = (uint32_t)snap.fps_x100;
        out.frame_us_last = (uint32_t)snap.frame_us_last;
        out.frame_us_avg = snap.frames ?
            (uint32_t)(snap.frame_us_total / snap.frames) : 0u;
        {
            const meteorit_perf_op_t *op = &snap.ops[METEORIT_PERF_COMPOSE];
            uint32_t recent_avg = 0;
            /* Среднее по последним 32 замерам, а не за всю загрузку:
             * стартовые кадры не должны навсегда портить «GPU load». */
            if (op->sample_count > 0u) {
                uint32_t n = op->sample_count > 32u ? 32u : op->sample_count;
                uint64_t sum = 0;
                uint32_t i;
                for (i = 0u; i < n; i++)
                    sum += op->samples[i];
                recent_avg = (uint32_t)(sum / n);
            } else if (op->count) {
                recent_avg = (uint32_t)(op->total_us / op->count);
            }
            out.compose_us_avg = recent_avg;
            out.compose_us_p95 = (uint32_t)op->p95_us;
            op = &snap.ops[METEORIT_PERF_COPY_BACK];
            if (op->count)
                out.copy_back_us_avg = (uint32_t)(op->total_us / op->count);
            op = &snap.ops[METEORIT_PERF_DRAW_SURFACES];
            if (op->count)
                out.draw_us_avg = (uint32_t)(op->total_us / op->count);
            op = &snap.ops[METEORIT_PERF_CURSOR];
            if (op->count)
                out.cursor_us_avg = (uint32_t)(op->total_us / op->count);
        }
        {
            /* Загрузка = время композитинга / бюджет 60 Гц (16.7 мс),
             * в промилле. Ожидание vblank в frame_us сюда не входит. */
            uint32_t load = out.compose_us_avg / 17u;
            if (load > 1000u) load = 1000u;
            out.load_pm = load;
        }
        ret = copy_to_user((uintptr_t)a1, &out, (uint32_t)sizeof(out)) == 0
                  ? 1u : 0u;
        break;
    }
    case SYS_DRM_INFO: {
        struct sys_drm_info info;
        if (!a2 || !is_user_ptr_writable((void *)(uintptr_t)a2, (uint32_t)sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&info, (uint32_t)sizeof(info));
        if (drm_kms_info((uint32_t)a1, &info) != 1) {
            ret = 0u;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &info, (uint32_t)sizeof(info)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRM_MODE_GET: {
        struct sys_drm_mode mode;
        if (!a3 || !is_user_ptr_writable((void *)(uintptr_t)a3, (uint32_t)sizeof(mode))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&mode, (uint32_t)sizeof(mode));
        if (drm_kms_mode_get((uint32_t)a1, (uint32_t)a2, &mode) != 1) {
            ret = 0u;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, &mode, (uint32_t)sizeof(mode)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRM_SET_MODE: {
        struct sys_drm_mode_req req;
        if (!a2 || copy_from_user(&req, (uintptr_t)a2, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_set_mode", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_set_mode((uint32_t)a1, &req) == 0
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
        struct sys_drm_fb_req req;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_create", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a2 || copy_from_user(&req, (uintptr_t)a2, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_fb_create((uint32_t)a1, &req, &id) == 0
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
        struct sys_drm_fb_info info;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_fb_info", cur_pid, 0);
            ret = 0u;
            break;
        }
        if (!a3 || !is_user_ptr_writable((void *)(uintptr_t)a3, (uint32_t)sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&info, (uint32_t)sizeof(info));
        if (drm_kms_fb_info((uint32_t)a1, (uint32_t)a2, &info) != 1) {
            ret = 0u;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, &info, (uint32_t)sizeof(info)) == 0 ? 1u : 0u;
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
        req.fence_id = fence;
        req.generation = gen;
        /* Асинхронная отправка: драйвер выполнит flip в фоне и пришлёт
         * SYS_DRV_DRM_FLIP_DONE, который просигналит fence. */
        rc = drm_kms_flip_fence(req.card, req.fb_id, req.flags, fence, gen);
        if (rc == 0) {
            req.status = 0;
            ret = 0u;
        } else {
            (void)drm_fence_signal(fence, gen);
            ret = (uint32_t)-1;
        }
        if (copy_to_user((uintptr_t)a1, &req, sizeof(req)) != 0)
            ret = (uint32_t)-1;
        break;
    }
    case SYS_DRM_FENCE_WAIT: {
        struct sys_drm_fence_info fi;
        uint32_t id = (uint32_t)a1;
        uint32_t timeout = (uint32_t)a2;
        if (!id || !drm_fence_info(id, &fi)) {
            ret = (uint32_t)-1;
            break;
        }
        if (cur_pid > 0 && fi.owner_pid != cur_pid) {
            ret = (uint32_t)-1;
            break;
        }
        if (timeout == 0u)
            timeout = 1000u;
        ret = drm_fence_wait(id, fi.generation, timeout) == 0
                  ? 0u : (uint32_t)-1;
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
    case SYS_DRM_PLANE_SET: {
        struct sys_drm_plane_req req;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_plane_set", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a2 || copy_from_user(&req, (uintptr_t)a2, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_plane_set((uint32_t)a1, &req) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_PLANE_GET: {
        struct sys_drm_plane_info info;
        if (!a3 || !is_user_ptr_writable((void *)(uintptr_t)a3, (uint32_t)sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&info, (uint32_t)sizeof(info));
        if (drm_kms_plane_get((uint32_t)a1, (uint32_t)a2, &info) != 1) {
            ret = 0u;
            break;
        }
        ret = copy_to_user((uintptr_t)a3, &info, (uint32_t)sizeof(info)) == 0 ? 1u : 0u;
        break;
    }
    case SYS_DRM_VBLANK_WAIT:
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_vblank", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_vblank_wait((uint32_t)a1, (uint32_t)a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    /* L2.4: DRM render-node API (без lease, только offscreen/render BO). */
    case SYS_DRM_RENDER_OPEN:
        ret = drm_kms_ready() ? 0u : (uint32_t)-1;
        break;
    case SYS_DRM_RENDER_CLOSE:
        ret = 0u;
        break;
    case SYS_DRM_RENDER_INFO: {
        struct sys_drm_render_info info;
        struct sys_drm_info di;
        uint32_t i;
        if (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1,
                                         (uint32_t)sizeof(info))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&info, (uint32_t)sizeof(info));
        if (drm_kms_info(0u, &di) != 1) {
            ret = 0u;
            break;
        }
        info.abi_version = DRM_RENDER_ABI_VERSION;
        info.card = 0u;
        info.vram_size = di.vram_size;
        info.vram_used = di.vram_used;
        info.max_width = di.max_width;
        info.max_height = di.max_height;
        info.max_bo_size = di.vram_size;
        info.caps = DRM_RENDER_CAP_OFFSCREEN_BO | DRM_RENDER_CAP_MAP;
        info.flags = 0u;
        for (i = 0u; i < sizeof(info.driver); i++)
            info.driver[i] = di.driver[i];
        for (i = 0u; i < sizeof(info.name); i++)
            info.name[i] = di.name[i];
        info.driver[sizeof(info.driver) - 1u] = '\0';
        info.name[sizeof(info.name) - 1u] = '\0';
        ret = copy_to_user((uintptr_t)a1, &info, (uint32_t)sizeof(info)) == 0
                  ? 1u : 0u;
        break;
    }
    case SYS_DRM_RENDER_FB_CREATE: {
        struct sys_drm_fb_req req;
        uint32_t id = 0u;
        if (!a1 ||
            copy_from_user(&req, (uintptr_t)a1, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (!drm_render_flags_valid(req.flags)) {
            ret = (uint32_t)-1;
            break;
        }
        req.flags = DRM_FB_OFFSCREEN | DRM_FB_RENDER;
        if (drm_kms_fb_create(0u, &req, &id) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (drm_render_fb_track(id, cur_pid) != 0) {
            (void)drm_kms_fb_destroy(0u, id);
            ret = (uint32_t)-1;
            break;
        }
        ret = id;
        break;
    }
    case SYS_DRM_RENDER_FB_DESTROY: {
        uint32_t id = (uint32_t)a1;
        if (!drm_render_fb_owned(id, cur_pid)) {
            ret = (uint32_t)-1;
            break;
        }
        if (drm_kms_fb_destroy(0u, id) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        drm_render_fb_forget(id);
        ret = 0u;
        break;
    }
    case SYS_DRM_RENDER_FB_INFO: {
        struct sys_drm_fb_info info;
        if (!a2 || !is_user_ptr_writable((void *)(uintptr_t)a2,
                                         (uint32_t)sizeof(info)) ||
            !drm_render_fb_owned((uint32_t)a1, cur_pid)) {
            ret = 0u;
            break;
        }
        sys_memzero(&info, (uint32_t)sizeof(info));
        if (drm_kms_fb_info(0u, (uint32_t)a1, &info) != 1 ||
            (info.flags & (DRM_FB_SCANOUT | DRM_FB_CURSOR |
                           DRM_FB_OVERLAY)) != 0u) {
            ret = 0u;
            break;
        }
        ret = copy_to_user((uintptr_t)a2, &info, (uint32_t)sizeof(info)) == 0
                  ? 1u : 0u;
        break;
    }
    case SYS_DRM_RENDER_FB_MAP: {
        uint32_t id = (uint32_t)a1;
        uint32_t virt = 0u;
        if (!drm_render_fb_owned(id, cur_pid)) {
            ret = 0u;
            break;
        }
        ret = drm_kms_fb_map(0u, id, &virt) == 0 ? virt : 0u;
        break;
    }
    case SYS_DRM_RENDER_FB_UNMAP: {
        uint32_t id = (uint32_t)a1;
        if (!drm_render_fb_owned(id, cur_pid)) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_kms_fb_unmap(0u, id, (uint32_t)a2) == 0
                  ? 0u : (uint32_t)-1;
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
        struct sys_drm_win_req req;
        int id;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a2 || copy_from_user(&req, (uintptr_t)a2, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        id = drm_wm_create((uint32_t)a1, &req);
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
        struct sys_drm_win_req req;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a2 || copy_from_user(&req, (uintptr_t)a2, (uint32_t)sizeof(req)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_set_attr((uint32_t)a1, &req) == 0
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
        struct sys_drm_rect rect;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a3 || copy_from_user(&rect, (uintptr_t)a3, (uint32_t)sizeof(rect)) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = drm_wm_compose_rect((uint32_t)a1, (uint32_t)a2,
                                  rect.x, rect.y, rect.w, rect.h) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DRM_WIN_LIST: {
        struct sys_drm_win_info tmp[DRM_WIN_MAX];
        uint32_t max = (uint32_t)a3;
        int n;
        if (!drm_lease_check(cur_pid)) {
            drm_lease_trace("deny_drm_win", cur_pid, 0);
            ret = (uint32_t)-1;
            break;
        }
        if (!a2 || max == 0 || max > DRM_WIN_MAX ||
            !is_user_ptr_writable((void *)(uintptr_t)a2,
                                  max * (uint32_t)sizeof(tmp[0]))) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(tmp, (uint32_t)sizeof(tmp));
        n = drm_wm_list((uint32_t)a1, tmp, max);
        if (n < 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (n > 0 &&
            copy_to_user((uintptr_t)a2, tmp,
                         (uint32_t)n * (uint32_t)sizeof(tmp[0])) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)n;
        break;
    }
    case SYS_METEORIT_ABI: {
        struct meteorit_abi_call call;
        uint32_t ver = 0, sz = 0;
        int st;
        if (!a1 ||
            copy_from_user(&ver, (uintptr_t)a1, 4u) != 0 ||
            copy_from_user(&sz, (uintptr_t)a1 + 4u, 4u) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        if (sz < 8u || sz > (uint32_t)sizeof(call)) {
            ret = (uint32_t)METEORIT_STATUS_INVALID;
            break;
        }
        if (!is_user_ptr_writable((void *)(uintptr_t)a1, sz)) {
            ret = (uint32_t)-1;
            break;
        }
        sys_memzero(&call, (uint32_t)sizeof(call));
        if (copy_from_user(&call, (uintptr_t)a1, sz) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        call.version = ver;
        call.size = sz;
        if (ver != METEORIT_ABI_VERSION) {
            call.status = METEORIT_STATUS_VERSION_MISMATCH;
            st = METEORIT_STATUS_VERSION_MISMATCH;
        } else if (sz < METEORIT_ABI_CALL_MIN_SIZE) {
            call.status = METEORIT_STATUS_INVALID;
            st = METEORIT_STATUS_INVALID;
        } else {
            st = meteorit_abi_dispatch(cur_pid, &call);
        }
        if (sz >= METEORIT_ABI_CALL_MIN_SIZE) {
            uint32_t back = sz > (uint32_t)sizeof(call) ? (uint32_t)sizeof(call) : sz;
            (void)copy_to_user((uintptr_t)a1, &call, back);
        }
        ret = (uint32_t)st;
        break;
    }
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
