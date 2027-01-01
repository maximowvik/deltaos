/* kernel/drm_wm.c — software-композитор и менеджер окон DeltaOS (4.1.2/4.1.3).
 *
 * Состояние окон и рендеринг полностью программные и детерминированные:
 *   - compositing: окна рисуются в z-порядке back -> front в консольный FB
 *     (id=1), фон очищается в чёрный;
 *   - alpha blending: src-over (DRM_WIN_BLEND_ALPHA) или saturating add;
 *   - scaling: nearest-neighbour по src/dst-прямоугольникам (stretch/fit);
 *   - shaders: fade / slide / wipe по номеру кадра compose(frame);
 *   - окна: stacking и z-order (raise/lower/top/bottom/above/below),
 *     декорации (рамка + title bar), fullscreen (flip на FB окна).
 *
 * Пиксельный путь (GFX-009): WM не обращается к VRAM напрямую. Framebuffer-ы
 * описываются как dgx_surface_t backend-ом kernel/drm_gfx.c (единственное
 * место преобразования phys_lo/phys_hi в указатель), а fill/blit/blend/present
 * выполняются через независимый Graphics API (programs/common/deltagfx.c).
 * Внешний драйвер drm-kms по-прежнему владеет режимами, пулом FB и
 * переключением scanout (drm_kms_info/fb_info/flip). */

#include "drm_wm.h"
#include "drm_gfx.h"
#include "meteorit_perf.h"

#include <stddef.h>

#include "drm.h"
#include "drivers/video/vga.h"

typedef struct wm_window {
    int used;
    struct sys_drm_win_req attr;
    struct sys_drm_fb_info fi;
} wm_window_t;

static wm_window_t g_wm_wins[DRM_WIN_MAX];
static uint32_t g_wm_order[DRM_WIN_MAX]; /* ids back -> front */
static uint32_t g_wm_count;
static struct sys_drm_info g_wm_card;
static int g_wm_card_valid;
static struct sys_drm_fb_info g_wm_console_fi;
static int g_wm_console_valid;

static void wm_zero(void *dst, unsigned len)
{
    uint8_t *p = (uint8_t *)dst;

    while (len--)
        *p++ = 0;
}

static void wm_copy_title(char *dst, const char *src)
{
    unsigned i = 0;

    if (!dst)
        return;
    if (src) {
        while (src[i] && i + 1 < DRM_WIN_TITLE_MAX) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static wm_window_t *wm_get(uint32_t id)
{
    if (id == 0 || id > DRM_WIN_MAX)
        return 0;
    if (!g_wm_wins[id - 1u].used)
        return 0;
    return &g_wm_wins[id - 1u];
}

static int wm_order_find(uint32_t id)
{
    for (uint32_t i = 0; i < g_wm_count; i++) {
        if (g_wm_order[i] == id)
            return (int)i;
    }
    return -1;
}

static void wm_order_remove_at(uint32_t idx)
{
    if (idx >= g_wm_count)
        return;
    for (uint32_t i = idx + 1u; i < g_wm_count; i++)
        g_wm_order[i - 1u] = g_wm_order[i];
    g_wm_count--;
}

static void wm_order_insert_at(uint32_t idx, uint32_t id)
{
    if (g_wm_count >= DRM_WIN_MAX || idx > g_wm_count)
        return;
    for (uint32_t i = g_wm_count; i > idx; i--)
        g_wm_order[i] = g_wm_order[i - 1u];
    g_wm_order[idx] = id;
    g_wm_count++;
}

void drm_wm_init(void)
{
    drm_wm_reset();
}

void drm_wm_reset(void)
{
    wm_zero(g_wm_wins, sizeof(g_wm_wins));
    wm_zero(g_wm_order, sizeof(g_wm_order));
    g_wm_count = 0;
    g_wm_card_valid = 0;
    g_wm_console_valid = 0;
}

void drm_wm_invalidate_card(void)
{
    g_wm_card_valid = 0;
}

static int wm_card_info(struct sys_drm_info *out)
{
    if (!g_wm_card_valid) {
        if (!drm_kms_info(0, &g_wm_card))
            return 0;
        g_wm_card_valid = 1;
    }
    *out = g_wm_card;
    return 1;
}

static int wm_console_fb_info(struct sys_drm_fb_info *out)
{
    if (!g_wm_console_valid) {
        if (!drm_kms_fb_info(0, 1u, &g_wm_console_fi))
            return 0;
        g_wm_console_valid = 1;
    }
    *out = g_wm_console_fi;
    return 1;
}

void drm_wm_forget_fb(uint32_t fb_id)
{
    uint32_t out = 0;

    for (uint32_t i = 0; i < g_wm_count; i++) {
        uint32_t id = g_wm_order[i];
        wm_window_t *w = wm_get(id);

        if (w && w->attr.fb_id == fb_id) {
            w->used = 0;
            continue;
        }
        g_wm_order[out++] = id;
    }
    g_wm_count = out;
}

static int wm_normalize(uint32_t card, const struct sys_drm_win_req *req,
                        struct sys_drm_win_req *out,
                        struct sys_drm_fb_info *fi_out)
{
    struct sys_drm_fb_info fi;
    uint32_t sw, sh, w, h;

    if (!req || !out || card != 0)
        return -1;
    if (req->fb_id < 2u || req->fb_id > DRM_MAX_FBS)
        return -1;
    if (req->alpha > 255u)
        return -1;
    if (req->blend > DRM_WIN_BLEND_ADD)
        return -1;
    if (req->scale_mode > DRM_WIN_SCALE_FIT)
        return -1;
    if (req->shader > DRM_WIN_SHADER_WIPE)
        return -1;
    if ((req->flags & ~(DRM_WIN_F_DECORATED | DRM_WIN_F_FULLSCREEN)) != 0)
        return -1;
    if (!drm_kms_fb_info(0, req->fb_id, &fi))
        return -1;
    if (fi.width == 0 || fi.height == 0 || fi.bpp != 32u ||
        fi.pitch < fi.width * 4u)
        return -1;

    sw = req->src_w ? req->src_w : fi.width;
    sh = req->src_h ? req->src_h : fi.height;
    if (req->src_x >= fi.width || req->src_y >= fi.height)
        return -1;
    if (sw == 0 || sh == 0 || sw > fi.width - req->src_x ||
        sh > fi.height - req->src_y)
        return -1;
    w = req->w ? req->w : sw;
    h = req->h ? req->h : sh;
    if (w == 0 || h == 0 || w > 8192u || h > 8192u)
        return -1;

    wm_zero(out, sizeof(*out));
    *out = *req;
    out->src_w = sw;
    out->src_h = sh;
    out->w = w;
    out->h = h;
    out->shader_frames = req->shader_frames ? req->shader_frames : 1u;
    wm_copy_title(out->title, req->title);
    if (fi_out)
        *fi_out = fi;
    return 0;
}

int drm_wm_create(uint32_t card, const struct sys_drm_win_req *req)
{
    struct sys_drm_win_req norm;
    struct sys_drm_fb_info fi;
    uint32_t slot = DRM_WIN_MAX;

    if (wm_normalize(card, req, &norm, &fi) != 0)
        return -1;
    for (uint32_t i = 0; i < DRM_WIN_MAX; i++) {
        if (!g_wm_wins[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == DRM_WIN_MAX || g_wm_count >= DRM_WIN_MAX)
        return -1;
    g_wm_wins[slot].used = 1;
    g_wm_wins[slot].attr = norm;
    g_wm_wins[slot].fi = fi;
    wm_order_insert_at(g_wm_count, slot + 1u);
    return (int)(slot + 1u);
}

int drm_wm_destroy(uint32_t win_id)
{
    wm_window_t *w = wm_get(win_id);
    int idx;

    if (!w)
        return -1;
    idx = wm_order_find(win_id);
    if (idx >= 0)
        wm_order_remove_at((uint32_t)idx);
    wm_zero(w, sizeof(*w));
    return 0;
}

int drm_wm_set_attr(uint32_t win_id, const struct sys_drm_win_req *req)
{
    struct sys_drm_win_req norm;
    struct sys_drm_fb_info fi;
    wm_window_t *w = wm_get(win_id);

    if (!w)
        return -1;
    if (wm_normalize(0, req, &norm, &fi) != 0)
        return -1;
    w->attr = norm;
    w->fi = fi;
    return 0;
}

int drm_wm_zorder(uint32_t win_id, uint32_t op, uint32_t ref_win_id)
{
    int idx;
    uint32_t id = win_id;

    if (!wm_get(win_id))
        return -1;
    idx = wm_order_find(win_id);
    if (idx < 0)
        return -1;

    switch (op) {
    case DRM_ZOP_RAISE:
        if ((uint32_t)(idx + 1) < g_wm_count) {
            g_wm_order[idx] = g_wm_order[idx + 1];
            g_wm_order[idx + 1] = id;
        }
        return 0;
    case DRM_ZOP_LOWER:
        if (idx > 0) {
            g_wm_order[idx] = g_wm_order[idx - 1];
            g_wm_order[idx - 1] = id;
        }
        return 0;
    case DRM_ZOP_TOP:
        wm_order_remove_at((uint32_t)idx);
        wm_order_insert_at(g_wm_count, id);
        return 0;
    case DRM_ZOP_BOTTOM:
        wm_order_remove_at((uint32_t)idx);
        wm_order_insert_at(0, id);
        return 0;
    case DRM_ZOP_ABOVE:
    case DRM_ZOP_BELOW: {
        int ridx;
        if (ref_win_id == win_id || !wm_get(ref_win_id))
            return -1;
        wm_order_remove_at((uint32_t)idx);
        ridx = wm_order_find(ref_win_id);
        if (ridx < 0)
            return -1;
        if (op == DRM_ZOP_ABOVE)
            wm_order_insert_at((uint32_t)ridx + 1u, id);
        else
            wm_order_insert_at((uint32_t)ridx, id);
        return 0;
    }
    default:
        return -1;
    }
}

int drm_wm_list(uint32_t card, struct sys_drm_win_info *out, uint32_t max)
{
    uint32_t n;

    if (card != 0 || !out || max == 0)
        return -1;
    if (max > DRM_WIN_MAX)
        max = DRM_WIN_MAX;
    n = g_wm_count < max ? g_wm_count : max;
    for (uint32_t i = 0; i < n; i++) {
        wm_window_t *w = wm_get(g_wm_order[i]);
        struct sys_drm_win_info *info = &out[i];

        wm_zero(info, sizeof(*info));
        if (!w)
            continue;
        info->id = g_wm_order[i];
        info->fb_id = w->attr.fb_id;
        info->x = w->attr.x;
        info->y = w->attr.y;
        info->w = w->attr.w;
        info->h = w->attr.h;
        info->src_x = w->attr.src_x;
        info->src_y = w->attr.src_y;
        info->src_w = w->attr.src_w;
        info->src_h = w->attr.src_h;
        info->alpha = w->attr.alpha;
        info->blend = w->attr.blend;
        info->scale_mode = w->attr.scale_mode;
        info->shader = w->attr.shader;
        info->shader_frames = w->attr.shader_frames;
        info->flags = w->attr.flags;
        info->decor_color = w->attr.decor_color;
        info->z_index = i;
        wm_copy_title(info->title, w->attr.title);
    }
    return (int)n;
}

/* --- пиксельные операции через libdeltagfx/drm_gfx backend -------------- */

static void wm_fill_target(dgx_backend_t *be, dgx_surface_t *target,
                           dgx_rect_t r, uint32_t color)
{
    uint64_t perf_t0 = meteorit_perf_now_us();

    (void)dgx_backend_fill(be, target, r, color);
    meteorit_perf_record(METEORIT_PERF_MMIO_COPY, perf_t0,
                         (uint64_t)r.w * (uint64_t)r.h * 4ull);
}

static void wm_draw_window(const wm_window_t *w, uint32_t frame,
                           dgx_backend_t *be, dgx_surface_t *target)
{
    dgx_surface_t src;
    dgx_rect_t cr = target->clip;
    uint32_t frames, fn, eff_alpha;
    int64_t dx, dy;
    uint32_t dw, dh, visible_dw;
    int decor = (w->attr.flags & DRM_WIN_F_DECORATED) != 0;
    int64_t bx = (int64_t)w->attr.x -
                 (decor ? (int64_t)DRM_WIN_DECOR_BORDER : 0);
    int64_t by = (int64_t)w->attr.y -
                 (decor ? (int64_t)DRM_WIN_DECOR_BORDER +
                          (int64_t)DRM_WIN_DECOR_TITLE_H : 0);
    int64_t bw = (int64_t)w->attr.w +
                 (decor ? 2 * (int64_t)DRM_WIN_DECOR_BORDER : 0);
    int64_t bh = (int64_t)w->attr.h +
                 (decor ? 2 * (int64_t)DRM_WIN_DECOR_BORDER +
                          (int64_t)DRM_WIN_DECOR_TITLE_H : 0);
    int64_t cx0 = cr.x, cy0 = cr.y;
    int64_t cx1 = cx0 + (int64_t)cr.w;
    int64_t cy1 = cy0 + (int64_t)cr.h;

    if (w->attr.shader == DRM_WIN_SHADER_SLIDE)
        bw += (int64_t)w->attr.w;
    if (cr.w == 0u || cr.h == 0u ||
        bx >= cx1 || by >= cy1 || bx + bw <= cx0 || by + bh <= cy0)
        return;
    if (drm_gfx_surface_from_fb(&w->fi, 0, &src) != DGX_OK)
        return;
    frames = w->attr.shader_frames ? w->attr.shader_frames : 1u;
    fn = frame > frames ? frames : frame;
    eff_alpha = w->attr.alpha;
    dx = w->attr.x;
    dy = w->attr.y;
    dw = w->attr.w;
    dh = w->attr.h;

    if (w->attr.shader == DRM_WIN_SHADER_FADE) {
        eff_alpha = (uint32_t)(((uint64_t)w->attr.alpha * fn) / frames);
    } else if (w->attr.shader == DRM_WIN_SHADER_SLIDE) {
        dx += (int64_t)(((uint64_t)(frames - fn) * dw) / frames);
    }

    if (w->attr.scale_mode == DRM_WIN_SCALE_FIT) {
        if ((uint64_t)dw * w->attr.src_h <=
            (uint64_t)dh * w->attr.src_w) {
            uint32_t fh = (uint32_t)(((uint64_t)dw * w->attr.src_h) /
                                     w->attr.src_w);
            if (fh == 0) fh = 1;
            if (fh > dh) fh = dh;
            dy += (int64_t)((dh - fh) / 2u);
            dh = fh;
        } else {
            uint32_t fw = (uint32_t)(((uint64_t)dh * w->attr.src_w) /
                                     w->attr.src_h);
            if (fw == 0) fw = 1;
            if (fw > dw) fw = dw;
            dx += (int64_t)((dw - fw) / 2u);
            dw = fw;
        }
    }

    if (decor) {
        dgx_rect_t dr;
        uint32_t decor_color = 0xFF000000u | (w->attr.decor_color & 0xFFFFFFu);
        int64_t ox = dx - (int64_t)DRM_WIN_DECOR_BORDER;
        int64_t oy = dy - (int64_t)DRM_WIN_DECOR_BORDER -
                     (int64_t)DRM_WIN_DECOR_TITLE_H;
        int64_t ox1 = ox + (int64_t)dw + 2 * (int64_t)DRM_WIN_DECOR_BORDER;
        int64_t oy1 = oy + (int64_t)dh + 2 * (int64_t)DRM_WIN_DECOR_BORDER +
                      (int64_t)DRM_WIN_DECOR_TITLE_H;
        dr.x = (int32_t)ox;
        dr.y = (int32_t)oy;
        dr.w = (uint32_t)(ox1 - ox);
        dr.h = (uint32_t)(oy1 - oy);
        (void)dgx_backend_fill(be, target, dr, decor_color);
    }

    visible_dw = dw;
    if (w->attr.shader == DRM_WIN_SHADER_WIPE)
        visible_dw = (uint32_t)(((uint64_t)dw * fn) / frames);
    if (visible_dw == 0u || dh == 0u)
        return;

    {
        dgx_surface_t tgt = *target;
        dgx_rect_t dr = { (int32_t)dx, (int32_t)dy, dw, dh };
        dgx_rect_t sr = { (int32_t)w->attr.src_x, (int32_t)w->attr.src_y,
                          w->attr.src_w, w->attr.src_h };
        int fast_ok = w->attr.blend == DRM_WIN_BLEND_NONE &&
                      eff_alpha == 255u &&
                      w->attr.shader == DRM_WIN_SHADER_NONE &&
                      dw == w->attr.src_w && dh == w->attr.src_h &&
                      dx >= 0 && dy >= 0 &&
                      dx + dw <= cx1 && dy + dh <= cy1 &&
                      dx >= cx0 && dy >= cy0;

        if (w->attr.shader == DRM_WIN_SHADER_WIPE) {
            int64_t wx0 = dx;
            int64_t wx1 = dx + (int64_t)visible_dw;
            int64_t ix0 = wx0 > cx0 ? wx0 : cx0;
            int64_t ix1 = wx1 < cx1 ? wx1 : cx1;
            if (ix1 <= ix0)
                return;
            dgx_surface_set_clip(&tgt, (int32_t)ix0, cr.y,
                                 (uint32_t)(ix1 - ix0), cr.h);
        }

        if (w->attr.blend == DRM_WIN_BLEND_NONE) {
            uint64_t perf_t0 = fast_ok ? meteorit_perf_now_us() : 0u;
            (void)dgx_backend_blit(be, &tgt, &src, dr, sr);
            if (fast_ok)
                meteorit_perf_record(METEORIT_PERF_MMIO_COPY, perf_t0,
                                     (uint64_t)dw * (uint64_t)dh * 4ull);
        } else if (w->attr.blend == DRM_WIN_BLEND_ADD) {
            (void)dgx_backend_blend_add(be, &tgt, &src, dr, sr, eff_alpha);
        } else {
            (void)dgx_backend_blend(be, &tgt, &src, dr, sr, eff_alpha);
        }
    }
}

static int wm_compose_impl(uint32_t card, uint32_t frame, uint32_t flags)
{
    struct sys_drm_info di;
    struct sys_drm_fb_info tfi;
    dgx_surface_t target;
    dgx_backend_t *be = drm_gfx_backend();
    dgx_rect_t full;
    uint32_t fswin_id = 0;
    uint64_t compose_t0;

    if (card != 0 || flags != 0)
        return -1;
    if (!wm_card_info(&di))
        return -1;

    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *w = wm_get(g_wm_order[i]);
        if (w && (w->attr.flags & DRM_WIN_F_FULLSCREEN))
            fswin_id = g_wm_order[i];
    }
    if (fswin_id) {
        wm_window_t *w = wm_get(fswin_id);

        if (!w)
            return -1;
        if (w->fi.width != di.width || w->fi.height != di.height ||
            w->fi.bpp != di.bpp || w->fi.format != di.format)
            return -1;
        if (di.current_fb != w->attr.fb_id) {
            if (drm_kms_flip(0, w->attr.fb_id, 0) != 0)
                return -1;
            di.current_fb = w->attr.fb_id;
            g_wm_card = di;
            g_wm_card_valid = 1;
        }
        return 0;
    }

    if (di.current_fb != 1u) {
        if (drm_kms_flip(0, 1u, 0) != 0)
            return -1;
        di.current_fb = 1u;
        g_wm_card = di;
        g_wm_card_valid = 1;
    }
    if (!wm_console_fb_info(&tfi))
        return -1;
    if (drm_gfx_surface_from_fb(&tfi, DGX_SURFACE_SCANOUT, &target) != DGX_OK)
        return -1;
    full.x = 0;
    full.y = 0;
    full.w = target.width;
    full.h = target.height;

    vga_mouse_overlay_hide();
    compose_t0 = meteorit_perf_now_us();
    wm_fill_target(be, &target, full, 0);
    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *w = wm_get(g_wm_order[i]);
        if (w)
            wm_draw_window(w, frame, be, &target);
    }
    dgx_backend_flush(be);
    meteorit_perf_record(METEORIT_PERF_COMPOSE, compose_t0, 0);
    vga_mouse_overlay_show();
    vga_status_invalidate();
    return 0;
}

static int wm_compose_rect_impl(uint32_t card, uint32_t frame,
                                int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    struct sys_drm_info di;
    struct sys_drm_fb_info tfi;
    dgx_surface_t target;
    dgx_backend_t *be = drm_gfx_backend();
    int32_t cx, cy;
    uint32_t cw, ch;
    int64_t x0, y0, x1, y1;
    int covered = 0;
    uint64_t compose_t0;

    if (card != 0 || w == 0u || h == 0u)
        return -1;
    if (!wm_card_info(&di))
        return -1;
    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *fw = wm_get(g_wm_order[i]);
        if (fw && (fw->attr.flags & DRM_WIN_F_FULLSCREEN))
            return wm_compose_impl(card, frame, 0);
    }
    if (di.current_fb != 1u) {
        if (drm_kms_flip(0, 1u, 0) != 0)
            return -1;
        di.current_fb = 1u;
        g_wm_card = di;
        g_wm_card_valid = 1;
    }
    if (!wm_console_fb_info(&tfi))
        return -1;
    if (drm_gfx_surface_from_fb(&tfi, DGX_SURFACE_SCANOUT, &target) != DGX_OK)
        return -1;

    x0 = x;
    y0 = y;
    x1 = (int64_t)x + (int64_t)w;
    y1 = (int64_t)y + (int64_t)h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)tfi.width) x1 = tfi.width;
    if (y1 > (int64_t)tfi.height) y1 = tfi.height;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    cx = (int32_t)x0;
    cy = (int32_t)y0;
    cw = (uint32_t)(x1 - x0);
    ch = (uint32_t)(y1 - y0);
    dgx_surface_set_clip(&target, cx, cy, cw, ch);

    if (g_wm_count > 0u) {
        wm_window_t *bottom = wm_get(g_wm_order[0]);
        if (bottom && !(bottom->attr.flags & DRM_WIN_F_DECORATED) &&
            bottom->attr.blend == DRM_WIN_BLEND_NONE &&
            bottom->attr.alpha == 255u &&
            bottom->attr.shader == DRM_WIN_SHADER_NONE &&
            bottom->attr.x <= cx && bottom->attr.y <= cy &&
            (int64_t)bottom->attr.x + (int64_t)bottom->attr.w >=
                (int64_t)cx + (int64_t)cw &&
            (int64_t)bottom->attr.y + (int64_t)bottom->attr.h >=
                (int64_t)cy + (int64_t)ch)
            covered = 1;
    }

    vga_mouse_overlay_hide();
    compose_t0 = meteorit_perf_now_us();
    if (!covered) {
        dgx_rect_t cr = { cx, cy, cw, ch };
        wm_fill_target(be, &target, cr, 0);
    }
    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *wn = wm_get(g_wm_order[i]);
        if (wn)
            wm_draw_window(wn, frame, be, &target);
    }
    dgx_backend_flush(be);
    meteorit_perf_record(METEORIT_PERF_COMPOSE, compose_t0, 0);
    vga_mouse_overlay_show();
    vga_status_invalidate();
    return 0;
}

int drm_wm_compose(uint32_t card, uint32_t frame, uint32_t flags)
{
    uint64_t perf_t0 = meteorit_perf_now_us();
    int rc = wm_compose_impl(card, frame, flags);
    meteorit_perf_record(METEORIT_PERF_SURF_COMMIT, perf_t0, 0);
    if (rc == 0)
        meteorit_perf_frame(perf_t0);
    return rc;
}

int drm_wm_compose_rect(uint32_t card, uint32_t frame,
                        int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    uint64_t perf_t0 = meteorit_perf_now_us();
    int rc = wm_compose_rect_impl(card, frame, x, y, w, h);
    meteorit_perf_record(METEORIT_PERF_SURF_COMMIT, perf_t0, 0);
    if (rc == 0)
        meteorit_perf_frame(perf_t0);
    return rc;
}
