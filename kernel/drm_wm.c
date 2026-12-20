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
 * VRAM доступна ядру напрямую: kernel/vmem.c строит identity-карту
 * [2 MiB, 4 GiB) с PCD для области framebuffer, поэтому указатель
 * phys_lo|phys_hi<<32 из sys_drm_fb_info валиден в ring0 при любом CR3.
 * Внешний драйвер drm-kms по-прежнему владеет режимами, пулом FB и
 * переключением scanout (drm_kms_info/fb_info/flip). */

#include "drm_wm.h"
#include "meteorit_perf.h"

#include <stddef.h>

#include "boot/bootinfo.h"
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

/* --- пиксельные операции ------------------------------------------------ */

static volatile uint32_t *wm_fb_ptr(const struct sys_drm_fb_info *fi)
{
    uint64_t phys = (uint64_t)fi->phys_lo | ((uint64_t)fi->phys_hi << 32);

    if (phys == 0)
        return 0;
    return (volatile uint32_t *)(uintptr_t)phys;
}

static uint32_t wm_pack_color(uint32_t format, uint32_t r, uint32_t g,
                              uint32_t b)
{
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    if (format == FB_FORMAT_RGB)
        return (b << 16) | (g << 8) | r;
    return (r << 16) | (g << 8) | b;
}

static void wm_unpack_color(uint32_t raw, uint32_t format, uint32_t *r,
                            uint32_t *g, uint32_t *b)
{
    if (format == FB_FORMAT_RGB) {
        *r = raw & 0xFFu;
        *g = (raw >> 8) & 0xFFu;
        *b = (raw >> 16) & 0xFFu;
    } else {
        *r = (raw >> 16) & 0xFFu;
        *g = (raw >> 8) & 0xFFu;
        *b = raw & 0xFFu;
    }
}

static uint32_t wm_raw_from_rgb24(uint32_t format, uint32_t rgb)
{
    return wm_pack_color(format, (rgb >> 16) & 0xFFu, (rgb >> 8) & 0xFFu,
                         rgb & 0xFFu);
}

static void wm_fill_rect(volatile uint32_t *dst, uint32_t stride,
                         uint32_t width, uint32_t height, int64_t x, int64_t y,
                         uint32_t w, uint32_t h, uint32_t raw)
{
    int64_t x0 = x, y0 = y;
    int64_t x1 = x0 + (int64_t)w, y1 = y0 + (int64_t)h;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width) x1 = (int64_t)width;
    if (y1 > (int64_t)height) y1 = (int64_t)height;
    if (x1 <= x0 || y1 <= y0)
        return;
    uint64_t pair = ((uint64_t)raw << 32) | raw;
    for (int64_t yy = y0; yy < y1; yy++) {
        volatile uint32_t *row = dst + (uint64_t)yy * stride;
        int64_t xx = x0;
        if ((xx & 1) && xx < x1) row[(uint32_t)xx++] = raw;
        for (; xx + 1 < x1; xx += 2)
            *(volatile uint64_t *)(row + xx) = pair;
        if (xx < x1) row[(uint32_t)xx] = raw;
    }
}

static uint32_t wm_blend_pixel(uint32_t dst_raw, uint32_t src_raw,
                               uint32_t format, uint32_t blend,
                               uint32_t alpha)
{
    uint32_t sr, sg, sb, dr, dg, db;

    if (blend == DRM_WIN_BLEND_NONE)
        return src_raw & 0x00FFFFFFu;
    if (blend == DRM_WIN_BLEND_ALPHA && alpha == 255u)
        return src_raw & 0x00FFFFFFu;
    if (alpha == 0u)
        return dst_raw & 0x00FFFFFFu;
    wm_unpack_color(src_raw, format, &sr, &sg, &sb);
    wm_unpack_color(dst_raw, format, &dr, &dg, &db);
    if (blend == DRM_WIN_BLEND_ALPHA) {
        uint32_t ia = 255u - alpha;
        sr = (uint32_t)(((uint64_t)sr * alpha + (uint64_t)dr * ia) / 255u);
        sg = (uint32_t)(((uint64_t)sg * alpha + (uint64_t)dg * ia) / 255u);
        sb = (uint32_t)(((uint64_t)sb * alpha + (uint64_t)db * ia) / 255u);
    } else {
        sr = dr + (uint32_t)(((uint64_t)sr * alpha) / 255u);
        sg = dg + (uint32_t)(((uint64_t)sg * alpha) / 255u);
        sb = db + (uint32_t)(((uint64_t)sb * alpha) / 255u);
    }
    return wm_pack_color(format, sr, sg, sb);
}

static void wm_clear_rect(volatile uint32_t *dst, uint32_t stride,
                          uint32_t width, uint32_t height,
                          int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    int64_t x0 = x, y0 = y;
    int64_t x1 = x0 + (int64_t)w, y1 = y0 + (int64_t)h;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width) x1 = (int64_t)width;
    if (y1 > (int64_t)height) y1 = (int64_t)height;
    if (x1 <= x0 || y1 <= y0)
        return;
    {
        uint64_t perf_t0 = meteorit_perf_now_us();
        for (int64_t yy = y0; yy < y1; yy++) {
            volatile uint32_t *row = dst + (uint64_t)yy * stride;
            int64_t xx = x0;
            if ((xx & 1) && xx < x1) row[(uint32_t)xx++] = 0;
            for (; xx + 1 < x1; xx += 2)
                *(volatile uint64_t *)(row + xx) = 0;
            if (xx < x1) row[(uint32_t)xx] = 0;
        }
        meteorit_perf_record(METEORIT_PERF_MMIO_COPY, perf_t0,
                             (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0) * 4ull);
    }
}

static void wm_draw_window(const wm_window_t *w, uint32_t frame,
                           volatile uint32_t *dst, uint32_t stride,
                           uint32_t width, uint32_t height, uint32_t format,
                           int32_t clip_x, int32_t clip_y,
                           uint32_t clip_w, uint32_t clip_h)
{
    const struct sys_drm_fb_info *sfi = &w->fi;
    volatile uint32_t *src;
    uint32_t sstride;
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
    int64_t cx0 = clip_x, cy0 = clip_y;
    int64_t cx1 = (int64_t)clip_x + clip_w;
    int64_t cy1 = (int64_t)clip_y + clip_h;

    if (w->attr.shader == DRM_WIN_SHADER_SLIDE)
        bw += (int64_t)w->attr.w;
    if (clip_w == 0u || clip_h == 0u ||
        bx >= cx1 || by >= cy1 || bx + bw <= cx0 || by + bh <= cy0)
        return;
    if (sfi->width == 0 || sfi->height == 0 || sfi->bpp != 32u ||
        sfi->pitch < sfi->width * 4u)
        return;
    src = wm_fb_ptr(sfi);
    if (!src)
        return;
    sstride = sfi->pitch / 4u;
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
        uint32_t decor_raw = wm_raw_from_rgb24(format, w->attr.decor_color);
        int64_t ox = dx - (int64_t)DRM_WIN_DECOR_BORDER;
        int64_t oy = dy - (int64_t)DRM_WIN_DECOR_BORDER -
                     (int64_t)DRM_WIN_DECOR_TITLE_H;
        int64_t ox1 = ox + (int64_t)dw + 2 * (int64_t)DRM_WIN_DECOR_BORDER;
        int64_t oy1 = oy + (int64_t)dh + 2 * (int64_t)DRM_WIN_DECOR_BORDER +
                      (int64_t)DRM_WIN_DECOR_TITLE_H;
        if (ox < cx0) ox = cx0;
        if (oy < cy0) oy = cy0;
        if (ox1 > cx1) ox1 = cx1;
        if (oy1 > cy1) oy1 = cy1;
        if (ox1 > ox && oy1 > oy)
            wm_fill_rect(dst, stride, width, height, ox, oy,
                         (uint32_t)(ox1 - ox), (uint32_t)(oy1 - oy),
                         decor_raw);
    }

    visible_dw = dw;
    if (w->attr.shader == DRM_WIN_SHADER_WIPE)
        visible_dw = (uint32_t)(((uint64_t)dw * fn) / frames);
    if (visible_dw == 0u || dh == 0u)
        return;

    if (w->attr.blend == DRM_WIN_BLEND_NONE && eff_alpha == 255u &&
        w->attr.shader == DRM_WIN_SHADER_NONE &&
        dw == w->attr.src_w && dh == w->attr.src_h &&
        dx >= 0 && dy >= 0 && dx + dw <= cx1 && dy + dh <= cy1 &&
        (int64_t)dx >= cx0 && (int64_t)dy >= cy0) {
        {
            uint64_t perf_t0 = meteorit_perf_now_us();
            for (uint32_t yy = 0; yy < dh; yy++) {
                const volatile uint32_t *srow = src + (uint64_t)(w->attr.src_y + yy) * sstride;
                volatile uint32_t *drow = dst + (uint64_t)(dy + yy) * stride;
                uint32_t xx = 0;
                if ((dx & 1) && dw > 0) { drow[dx] = srow[w->attr.src_x]; xx = 1; }
                for (; xx + 1 < dw; xx += 2)
                    *(volatile uint64_t *)(drow + dx + xx) =
                        *(const volatile uint64_t *)(srow + w->attr.src_x + xx);
                if (xx < dw) drow[dx + xx] = srow[w->attr.src_x + xx];
            }
            meteorit_perf_record(METEORIT_PERF_MMIO_COPY, perf_t0,
                                 (uint64_t)dw * (uint64_t)dh * 4ull);
        }
        return;
    }
    for (uint32_t yy = 0; yy < dh; yy++) {
        int64_t sy_screen = dy + (int64_t)yy;
        uint32_t sy_off;
        const volatile uint32_t *srow;
        volatile uint32_t *drow;

        if (sy_screen < cy0 || sy_screen >= cy1)
            continue;
        if (sy_screen < 0 || sy_screen >= (int64_t)height)
            continue;
        if (dh == w->attr.src_h)
            sy_off = w->attr.src_y + yy;
        else
            sy_off = w->attr.src_y +
                     (uint32_t)(((uint64_t)yy * w->attr.src_h) / dh);
        if (sy_off >= sfi->height)
            sy_off = sfi->height - 1u;
        srow = src + (uint64_t)sy_off * sstride;
        drow = dst + (uint64_t)sy_screen * stride;

        int64_t xx_lo = cx0 - dx;
        int64_t xx_hi = cx1 - dx;
        if (xx_lo < 0) xx_lo = 0;
        if (xx_hi > (int64_t)visible_dw) xx_hi = (int64_t)visible_dw;
        if (xx_hi > (int64_t)width - dx) xx_hi = (int64_t)width - dx;
        if (xx_hi <= xx_lo)
            continue;
        for (uint32_t xx = (uint32_t)xx_lo; xx < (uint32_t)xx_hi; xx++) {
            int64_t sx_screen = dx + (int64_t)xx;
            uint32_t sx_off, src_raw, dst_raw;

            if (sx_screen < 0 || sx_screen >= (int64_t)width)
                continue;
            if (dw == w->attr.src_w)
                sx_off = w->attr.src_x + xx;
            else
                sx_off = w->attr.src_x +
                         (uint32_t)(((uint64_t)xx * w->attr.src_w) / dw);
            if (sx_off >= sfi->width)
                sx_off = sfi->width - 1u;
            src_raw = srow[sx_off];
            dst_raw = drow[(uint32_t)sx_screen];
            drow[(uint32_t)sx_screen] =
                wm_blend_pixel(dst_raw, src_raw, format, w->attr.blend,
                               eff_alpha);
        }
    }
}

static int wm_compose_impl(uint32_t card, uint32_t frame, uint32_t flags)
{
    struct sys_drm_info di;
    struct sys_drm_fb_info tfi;
    volatile uint32_t *target;
    uint32_t stride;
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
    if (tfi.width == 0 || tfi.height == 0 || tfi.bpp != 32u ||
        tfi.pitch < tfi.width * 4u)
        return -1;
    target = wm_fb_ptr(&tfi);
    if (!target)
        return -1;
    stride = tfi.pitch / 4u;

    vga_mouse_overlay_hide();
    compose_t0 = meteorit_perf_now_us();
    wm_clear_rect(target, stride, tfi.width, tfi.height, 0, 0,
                  tfi.width, tfi.height);
    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *w = wm_get(g_wm_order[i]);
        if (w)
            wm_draw_window(w, frame, target, stride, tfi.width, tfi.height,
                           tfi.format, 0, 0, tfi.width, tfi.height);
    }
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
    volatile uint32_t *target;
    uint32_t stride;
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
    if (tfi.width == 0 || tfi.height == 0 || tfi.bpp != 32u ||
        tfi.pitch < tfi.width * 4u)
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

    target = wm_fb_ptr(&tfi);
    if (!target)
        return -1;
    stride = tfi.pitch / 4u;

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
    if (!covered)
        wm_clear_rect(target, stride, tfi.width, tfi.height, cx, cy, cw, ch);
    for (uint32_t i = 0; i < g_wm_count; i++) {
        wm_window_t *wn = wm_get(g_wm_order[i]);
        if (wn)
            wm_draw_window(wn, frame, target, stride, tfi.width, tfi.height,
                           tfi.format, cx, cy, cw, ch);
    }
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
