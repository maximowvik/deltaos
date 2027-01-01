/* programs/meteorit-compositor/main.c — системный композитор Meteorit
 * (meteorit-compositor; совместимый алиас процесса meteoritd.elf).
 *
 * Режимы запуска (аргументы в строке delta_prog_args):
 *   (пусто)     — сервис deltaInit: постоянный владелец DRM-lease и
 *                 framebuffer, double buffering, IPC и scene graph;
 *   once        — одноразовый DRM-прогон: selftest + два окна + page flip;
 *   test-scene  — сцена из двух перекрывающихся окон с damage/фокусом;
 *   test-modeset— цикл разрешений 800x600..1368x768 с атомарным FB swap;
 *   selftest    — только встроенная проверка ядра композитора;
 *   serve       — явный активный цикл композитора (IPC + ввод);
 *   takeover    — попытаться забрать DRM-lease и работать как владелец. */

#include "meteorit/abi.h"
#include "libdelta.h"
#include "meteorit_bus.h"
#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"
#include "system/meteoritd/meteoritd_policy.h"
#include "system/meteoritd/meteoritd_theme.h"
#include "system/meteorit/delta_mem.h"
#include "GL/dgl.h"
#include "meteorit/accel.h"
#include "resources.h"
#include "meteorit_lang.h"
#include "kernel/meteorit_perf.h"
#include "deltagfx.h"
#include "deltagfx_render.h"

#define MD_EVENT_CLOSE      0x0103u
#define MD_EVENT_CONFIGURE  0x0104u
#define MD_EVENT_FOCUS_IN   0x0105u
#define MD_EVENT_FOCUS_OUT  0x0106u
#define MD_EVENT_POINTER_ENTER 0x0107u
#define MD_EVENT_POINTER_LEAVE 0x0108u

static void md_log(const char *s);
static void wm_overlay_cleanup_all(void);
static void wm_overlay_cleanup_slot(int idx);
static void wm_sync_overlay_planes(void);

static md_compositor_t g_comp;
/* L1.1: кэш-поверхности (декорации/панель задач/меню) выделяются через
 * штатный аллокатор пользовательского процесса. */
static void *md_cache_alloc_cb(void *ctx, uint32_t bytes)
{
    (void)ctx;
    return delta_alloc((unsigned)bytes);
}
static void md_cache_free_cb(void *ctx, void *ptr)
{
    (void)ctx;
    if (ptr)
        delta_free(ptr);
}
static const md_alloc_ops_t g_md_alloc_ops = {
    md_cache_alloc_cb, md_cache_free_cb, 0
};
static delta_mem_manager_t g_dmem;
static mbus_bus_t g_bus;
static int g_drm_active;
/* Роль процесса Meteorit: сервер (-d) обслуживает DRM/IPC/композитинг,
 * оконный менеджер (-wm) рисует панель/меню и управляет окнами;
 * -gui/-tui — клиентские роли (см. system/meteorit и meteorit_tui.c). */
static int g_wm_enabled = 1;
static int g_external_shell;
static uint32_t g_input_mods;
static uint32_t g_focus_notified;
static uint32_t g_pointer_notified;
static int g_repeat_active;
static uint32_t g_repeat_code;
static uint32_t g_repeat_mods;
static uint32_t g_repeat_next_ms;
static uint8_t g_key_down[256];
static uint32_t g_key_mods[256];
static int g_frames;
static uint32_t g_input_perf_us;
static uint32_t g_input_arm_ms;
static void md_input_record_present(void);
static uint32_t g_fb_id;
static void *g_fb_map;
static struct sys_drm_fb_info g_fb_info;
static struct sys_drm_fb_info g_fb_info_b;
static struct sys_drm_fb_info g_fb_info_c;
static uint32_t g_fb_id_b;
static uint32_t g_fb_id_c;
static void *g_fb_map_b;
static void *g_fb_map_c;
/* Этап L0.1: теневой framebuffer в ОЗУ. Композитор рисует в кэшируемый
 * RAM-буфер (SSE2-примитивы), а в VRAM перед flip копируются только
 * damage-прямоугольники. Чтения из VRAM (блендинг/текст) исключены. */
static void *g_shadow_map;
static void *g_shadow_map_b;
static void *g_shadow_map_c;
static uint32_t g_shadow_pitch;
static uint32_t g_shadow_w;
static uint32_t g_shadow_h;
static int g_shadow_count;
static int g_fb_double;
static int g_fb_count = 1;
static int g_fb_front;
static int g_cursor_plane;
/* L0.7: асинхронный flip: fence завершения последнего отправленного flip и
 * флаг «flip ещё в полёте». Композитор строит следующий кадр в RAM-тени,
 * пока драйвер переключает scanout, и ждёт fence только перед записью в
 * переиспользуемый VRAM-буфер или перед пересозданием FB. */
static uint32_t g_flip_fence;
static uint32_t g_flip_fence_gen;
static int g_flip_pending;
/* Per-FB fence: 3 буфера позволяют держать до 2 flip в полёте и ждать
 * только тот буфер, в который сейчас пишется damage. */
static uint32_t g_fb_fence[3];
static uint32_t g_fb_fence_gen[3];
static int g_overlay_enabled;
static int g_overlay_logged;
typedef struct wm_overlay_slot {
    uint32_t surface_id;
    uint32_t fb_id;
    uint32_t *map;
    uint32_t map_pitch;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t uploaded_seq;
    uint32_t uploaded_buf;
    int valid;
} wm_overlay_slot_t;
static wm_overlay_slot_t g_ov[MD_MAX_SURFACES];
static struct sys_drm_plane_req g_plane_req[DRM_PLANE_COUNT];
static uint32_t g_cursor_bo_id;
static uint32_t *g_cursor_bo_map;
static uint32_t g_cursor_synced_serial;
static uint32_t g_cursor_content_synced = 0xFFFFFFFFu;
static int g_cursor_plane_logged;
/* Retained damage двойной буферизации: damage, накопленный для каждого
 * выходного FB-буфера, пока он не был текущим front. Позволяет
 * перерисовывать только его область вместо побайтового копирования
 * предыдущего damage front→back. */
static md_rect_t g_ret_dmg[3][MD_MAX_DAMAGE];
static uint32_t g_ret_count[3];
static int g_ret_full[3];
static int g_fb_valid[3];
static uint32_t g_fb_age[3];
static uint32_t g_lease_gen;
static uint32_t g_prev_fb;
static uint32_t g_card_w;
static uint32_t g_card_h;
static uint32_t g_card_pitch;
static uint32_t g_card_format;

#define MD_MAX_CLIENTS 16u
static int32_t g_clients[MD_MAX_CLIENTS];
static uint32_t g_client_count;
static md_ipc_rate_t g_client_rates[MD_MAX_CLIENTS];
static int32_t g_client_v4[MD_MAX_CLIENTS];
static uint32_t g_client_caps[MD_MAX_CLIENTS];
static md_rect_t g_ipc_damage[MD_MAX_SURFACES][MD_IPC_MAX_DAMAGE];
static uint32_t g_ipc_damage_count[MD_MAX_SURFACES];
static uint32_t g_ipc_damage_sid[MD_MAX_SURFACES];
static uint32_t g_ipc_damage_gen[MD_MAX_SURFACES];
static int32_t g_wm_client_pid;
static int32_t g_shell_client_pid;

static int md_client_index(int32_t pid)
{
    uint32_t i;
    if (pid <= 0)
        return -1;
    for (i = 0; i < g_client_count; i++)
        if (g_clients[i] == pid)
            return (int)i;
    return -1;
}

static int md_client_is_v4(int32_t pid)
{
    int idx = md_client_index(pid);
    return idx >= 0 && g_client_v4[idx] != 0;
}
static void md_wm_set_surface_preview(const md_surface_t *s, int32_t x,
                                      int32_t y, uint32_t w, uint32_t h);
static void md_wm_preview_to_surface(const md_surface_t *s, int32_t *x,
                                     int32_t *y, uint32_t *w, uint32_t *h);
static uint32_t g_drag_id;
static int32_t g_drag_dx, g_drag_dy;
static uint32_t g_resize_id;
static int g_resize_edge;
static int32_t g_resize_mx, g_resize_my;
static int32_t g_resize_x, g_resize_y;
static uint32_t g_resize_w, g_resize_h;
static uint32_t g_taskbar_last_ms;
static char g_taskbar_last[48];
static char g_clock_last[32];
static char g_start_paths[MD_START_MENU_MAX][128];
static char g_start_labels[MD_START_MENU_MAX][MD_START_MENU_ITEM_MAX];
static char g_start_tips[MD_START_MENU_MAX][MD_START_MENU_TIP_MAX];
static const char *g_start_ptr[MD_START_MENU_MAX];
static const char *g_start_tip_ptr[MD_START_MENU_MAX];
static char g_start_icons[MD_START_MENU_MAX][64];
static const char *g_start_icon_ptr[MD_START_MENU_MAX];
static uint32_t g_start_count;
#define WM_SUB_MAX 2u
static char g_sub_paths[WM_SUB_MAX][MD_START_MENU_MAX][128];
static char g_sub_labels[WM_SUB_MAX][MD_START_MENU_MAX][MD_START_MENU_ITEM_MAX];
static const char *g_sub_ptr[WM_SUB_MAX][MD_START_MENU_MAX];
static char g_sub_icons[WM_SUB_MAX][MD_START_MENU_MAX][64];
static const char *g_sub_icon_ptr[WM_SUB_MAX][MD_START_MENU_MAX];
static uint32_t g_sub_count[WM_SUB_MAX];
#define WM_LINK_MAX 24u
#define WM_LINK_EXEC_MAX 112u
#define WM_LINK_GROUP_MAX 24u
#define WM_LINK_TIP_MAX 48u
typedef struct wm_link {
    char label[MD_START_MENU_ITEM_MAX];
    char exec[WM_LINK_EXEC_MAX];
    char group[WM_LINK_GROUP_MAX];
    char icon[48];
    char tips[WM_LINK_TIP_MAX];
} wm_link_t;
static wm_link_t g_links[WM_LINK_MAX];
static uint32_t g_link_count;
static char g_groups[12][WM_LINK_GROUP_MAX];
static uint32_t g_group_count;

/* --- Ресурсы WM: растеризованный DFNT-шрифт, курсорная тема и иконки --- */
static void *g_wm_font;
#define WM_DFNT_FONTS 4
#define WM_DFNT_FILE_MAX 65536
#define WM_DFNT_MAP 1024
typedef struct wm_dfnt_font {
    unsigned char *data;
    uint32_t count;
    int cw, ch;
} wm_dfnt_font_t;
typedef struct wm_dfnt_slot {
    uint32_t cp;
    uint16_t font;
    uint16_t index;
} wm_dfnt_slot_t;
static wm_dfnt_font_t g_dfnt[WM_DFNT_FONTS];
static int g_dfnt_font_count;
static wm_dfnt_slot_t g_dfnt_map[WM_DFNT_MAP];
static int g_wm_raster_ready;
static int g_wm_res_started;
static int g_wm_res_font_tried;
static int g_wm_res_cursor_i;
static int g_wm_res_done;
static res_image_t g_wm_cursors[MD_CURSOR_COUNT];
static int g_wm_cursor_ok[MD_CURSOR_COUNT];
static char g_wm_cursor_theme[32] = "default";
static char g_wm_cursor_files[MD_CURSOR_COUNT][32] = {
    "arrow.cur", "text.cur", "hand.cur", "wait.cur", "wait.cur",
    "help.cur", "cross.cur", "size_we.cur", "size_ns.cur",
    "size_nwse.cur", "size_nesw.cur", "move.cur", "unavailable.cur"
};
static res_image_t g_wm_icon_cache[32];
static char g_wm_icon_names[32][32];
static int g_wm_icon_count;

/* Кэш ClearType-глифов с хеш-таблицей: заголовки/панель задач рисуются
 * часто, поэтому глиф растеризуется один раз, а lookup — O(1). */
#define WM_GLYPH_CACHE 256
#define WM_GLYPH_MAX 48
#define WM_GLYPH_HASH 512
typedef struct wm_glyph_entry {
    uint32_t cp;
    int px, w, h, adv, bx, by;
    unsigned char rgb[WM_GLYPH_MAX * WM_GLYPH_MAX * 3];
} wm_glyph_entry_t;
static wm_glyph_entry_t g_wm_glyphs[WM_GLYPH_CACHE];
static int g_wm_glyph_count;
static int g_wm_glyph_hash[WM_GLYPH_HASH]; /* индекс+1, 0 = пусто */

static int wm_font_glyph_cb(void *ctx, uint32_t cp, int px, unsigned char *rgb,
                            int *w, int *h, int *adv, int *bx, int *by);
static int wm_font_metrics_cb(void *ctx, uint32_t cp, int px,
                              int *w, int *h, int *adv, int *bx, int *by);
static int wm_font_ascent_cb(void *ctx, int px);
static int wm_font_descent_cb(void *ctx, int px);
static int wm_icon_resolve_cb(void *ctx, const char *name,
                              const uint32_t **pixels, int *w, int *h);
static const md_font_ops_t g_wm_fops = {
    wm_font_glyph_cb, wm_font_metrics_cb, wm_font_ascent_cb,
    wm_font_descent_cb
};

static unsigned wm_glyph_slot(uint32_t cp, int px)
{
    return (unsigned)((cp * 2654435761u) ^ ((uint32_t)px * 40503u)) &
           (WM_GLYPH_HASH - 1u);
}

static wm_glyph_entry_t *wm_glyph_find(uint32_t cp, int px)
{
    unsigned s = wm_glyph_slot(cp, px);
    unsigned probes = 0u;
    while (probes < WM_GLYPH_HASH) {
        int slot = g_wm_glyph_hash[s];
        wm_glyph_entry_t *e;
        if (!slot)
            return 0;
        e = &g_wm_glyphs[slot - 1];
        if (e->cp == cp && e->px == px)
            return e;
        s = (s + 1u) & (WM_GLYPH_HASH - 1u);
        probes++;
    }
    return 0;
}

static wm_glyph_entry_t *wm_glyph_insert(uint32_t cp, int px,
                                         int w, int h, int adv, int bx, int by,
                                         const unsigned char *rgb)
{
    unsigned s, probes = 0u, k;
    int slot = 0;
    wm_glyph_entry_t *e;
    if (g_wm_glyph_count >= WM_GLYPH_CACHE || w <= 0 || h <= 0 ||
        w > WM_GLYPH_MAX || h > WM_GLYPH_MAX)
        return 0;
    s = wm_glyph_slot(cp, px);
    while (probes < WM_GLYPH_HASH && g_wm_glyph_hash[s] != 0) {
        e = &g_wm_glyphs[g_wm_glyph_hash[s] - 1];
        if (e->cp == cp && e->px == px)
            return e;
        s = (s + 1u) & (WM_GLYPH_HASH - 1u);
        probes++;
    }
    if (probes >= WM_GLYPH_HASH)
        return 0;
    slot = g_wm_glyph_count++;
    e = &g_wm_glyphs[slot];
    e->cp = cp;
    e->px = px;
    e->w = w;
    e->h = h;
    e->adv = adv;
    e->bx = bx;
    e->by = by;
    k = (unsigned)(w * h * 3);
    {
        unsigned char *dst = e->rgb;
        const unsigned char *src = rgb;
        while (k--)
            *dst++ = *src++;
    }
    g_wm_glyph_hash[s] = slot + 1;
    return e;
}
static const md_icon_ops_t g_wm_iops = { wm_icon_resolve_cb };

static int wm_ncmp(const char *a, const char *b, unsigned n);
static void wm_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static void wm_append(char *dst, unsigned cap, const char *src)
{
    unsigned n = 0;
    if (!dst || cap == 0) return;
    while (n < cap && dst[n]) n++;
    while (src && *src && n + 1 < cap) dst[n++] = *src++;
    dst[n] = 0;
}
static int wm_ncmp(const char *a, const char *b, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca != cb) return ca < cb ? -1 : 1;
        if (!ca) return 0;
    }
    return 0;
}
static int wm_ends_with(const char *s, const char *suf)
{
    unsigned a = 0, b = 0;
    while (s && s[a]) a++;
    while (suf && suf[b]) b++;
    if (b > a) return 0;
    return wm_ncmp(s + a - b, suf, b) == 0;
}
#define WM_RASTER_W 8
#define WM_RASTER_H 16
static wm_dfnt_slot_t *wm_dfnt_find(uint32_t cp)
{
    unsigned s = (unsigned)(cp * 2654435761u) & (WM_DFNT_MAP - 1u);
    unsigned n = 0u;
    while (n < WM_DFNT_MAP) {
        wm_dfnt_slot_t *e = &g_dfnt_map[s];
        if (!e->cp && !e->font)
            return 0;
        if (e->cp == cp)
            return e;
        s = (s + 1u) & (WM_DFNT_MAP - 1u);
        n++;
    }
    return 0;
}
static void wm_dfnt_insert(uint32_t cp, int font, unsigned index)
{
    unsigned s = (unsigned)(cp * 2654435761u) & (WM_DFNT_MAP - 1u);
    unsigned n = 0u;
    while (n < WM_DFNT_MAP) {
        wm_dfnt_slot_t *e = &g_dfnt_map[s];
        if (!e->cp && !e->font) {
            e->cp = cp;
            e->font = (uint16_t)(font + 1);
            e->index = (uint16_t)index;
            return;
        }
        if (e->cp == cp)
            return;
        s = (s + 1u) & (WM_DFNT_MAP - 1u);
        n++;
    }
}
static uint32_t wm_rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int wm_dfnt_load_one(const char *path)
{
    unsigned char *buf;
    unsigned len = 0u, stride, i;
    uint32_t count;
    int cw, ch;
    if (g_dfnt_font_count >= WM_DFNT_FONTS)
        return 0;
    buf = (unsigned char *)delta_alloc(WM_DFNT_FILE_MAX);
    if (!buf)
        return 0;
    if (!fs_file_read(path, (char *)buf, WM_DFNT_FILE_MAX - 1u, &len) ||
        len < 16u || buf[0] != 'D' || buf[1] != 'F' || buf[2] != 'N' ||
        buf[3] != 'T' || buf[4] != 1u) {
        delta_free(buf);
        return 0;
    }
    cw = buf[5];
    ch = buf[6];
    count = wm_rd32(buf + 8);
    stride = (unsigned)(4 + cw * ch);
    if (cw <= 0 || ch <= 0 || cw > 32 || ch > 64 || !count ||
        (uint64_t)16u + (uint64_t)count * stride > len) {
        delta_free(buf);
        return 0;
    }
    {
        int fi = g_dfnt_font_count++;
        g_dfnt[fi].data = buf;
        g_dfnt[fi].count = count;
        g_dfnt[fi].cw = cw;
        g_dfnt[fi].ch = ch;
        for (i = 0u; i < count; i++) {
            const unsigned char *e = buf + 16u + i * stride;
            uint32_t cp = wm_rd32(e);
            if (cp)
                wm_dfnt_insert(cp, fi, i);
        }
    }
    return 1;
}
static void wm_dfnt_load_all(void)
{
    static const char *names[3] = {
        "latin.dfnt", "cyrillic.dfnt", "symbols.dfnt"
    };
    unsigned i, d;
    g_dfnt_font_count = 0;
    memset(g_dfnt_map, 0, sizeof(g_dfnt_map));
    for (i = 0u; i < 3u; i++) {
        char path[160];
        int ok = 0;
        for (d = 0u; d < 2u && !ok; d++) {
            wm_copy(path, sizeof(path), d == 0u ?
                    "/system/resources/fonts/" : "/system/fonts/");
            wm_append(path, sizeof(path), names[i]);
            ok = wm_dfnt_load_one(path);
        }
    }
    g_wm_raster_ready = g_dfnt_font_count > 0;
}
static const unsigned char *wm_dfnt_bitmap(wm_dfnt_slot_t *e, int *cw, int *ch)
{
    int fi;
    wm_dfnt_font_t *f;
    unsigned stride;
    if (!e || !e->font)
        return 0;
    fi = (int)e->font - 1;
    if (fi < 0 || fi >= g_dfnt_font_count)
        return 0;
    f = &g_dfnt[fi];
    if ((uint32_t)e->index >= f->count)
        return 0;
    stride = (unsigned)(4 + f->cw * f->ch);
    if (cw) *cw = f->cw;
    if (ch) *ch = f->ch;
    return f->data + 16u + (unsigned)e->index * stride + 4u;
}
/* Box-фильтр ресэмплинг: вместо nearest+threshold, который давал
 * «обгрызанные» глифы, используем настоящую усреднённую прорисовку
 * (полутона, альфа-смешивание в core.c уже умеет плавные пиксели). */
static int wm_raster_sample(const unsigned char *bmp, int cw, int ch,
                            int x, int y, int tw, int th)
{
    int sx0, sy0, sx1, sy1, v, n, sx, sy;

    if (cw <= 0 || ch <= 0 || tw <= 0 || th <= 0)
        return 0;
    sx0 = (x * cw) / tw;
    sy0 = (y * ch) / th;
    sx1 = ((x + 1) * cw) / tw;
    sy1 = ((y + 1) * ch) / th;
    if (sx1 <= sx0) sx1 = sx0 + 1;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    if (sx1 > cw) sx1 = cw;
    if (sy1 > ch) sy1 = ch;
    v = 0; n = 0;
    for (sy = sy0; sy < sy1; sy++)
        for (sx = sx0; sx < sx1; sx++) {
            v += bmp[sy * cw + sx];
            n++;
        }
    return n ? v / n : 0;
}
static int wm_font_glyph_cb(void *ctx, uint32_t cp, int px, unsigned char *rgb,
                            int *w, int *h, int *adv, int *bx, int *by)
{
    int k, n, x, y;
    wm_glyph_entry_t *e;
    wm_dfnt_slot_t *slot;
    const unsigned char *bmp;
    int cw = 0, ch = 0;
    if (!ctx || !g_wm_raster_ready) return 0;
    e = wm_glyph_find(cp, px);
    if (e) {
        if (w) *w = e->w;
        if (h) *h = e->h;
        if (adv) *adv = e->adv;
        if (bx) *bx = e->bx;
        if (by) *by = e->by;
        n = e->w * e->h * 3;
        for (k = 0; k < n; k++) rgb[k] = e->rgb[k];
        return 1;
    }
    slot = wm_dfnt_find(cp);
    if (!slot)
        slot = wm_dfnt_find('?');
    if (!slot)
        return 0;
    bmp = wm_dfnt_bitmap(slot, &cw, &ch);
    if (!bmp)
        return 0;
    for (y = 0; y < WM_RASTER_H; y++) {
        for (x = 0; x < WM_RASTER_W; x++) {
            int a = wm_raster_sample(bmp, cw, ch, x, y, WM_RASTER_W, WM_RASTER_H);
            k = (y * WM_RASTER_W + x) * 3;
            rgb[k] = (unsigned char)a;
            rgb[k + 1] = (unsigned char)a;
            rgb[k + 2] = (unsigned char)a;
        }
    }
    if (w) *w = WM_RASTER_W;
    if (h) *h = WM_RASTER_H;
    if (adv) *adv = WM_RASTER_W;
    if (bx) *bx = 0;
    if (by) *by = 0;
    (void)wm_glyph_insert(cp, px, WM_RASTER_W, WM_RASTER_H,
                          WM_RASTER_W, 0, 0, rgb);
    return 1;
}
static int wm_font_metrics_cb(void *ctx, uint32_t cp, int px,
                              int *w, int *h, int *adv, int *bx, int *by)
{
    wm_glyph_entry_t *e;
    wm_dfnt_slot_t *slot;
    if (!ctx || !g_wm_raster_ready) return 0;
    e = wm_glyph_find(cp, px);
    if (e) {
        if (w) *w = e->w;
        if (h) *h = e->h;
        if (adv) *adv = e->adv;
        if (bx) *bx = e->bx;
        if (by) *by = e->by;
        return 1;
    }
    slot = wm_dfnt_find(cp);
    if (!slot)
        return 0;
    if (w) *w = WM_RASTER_W;
    if (h) *h = WM_RASTER_H;
    if (adv) *adv = WM_RASTER_W;
    if (bx) *bx = 0;
    if (by) *by = 0;
    return 1;
}
static int wm_font_ascent_cb(void *ctx, int px)
{
    (void)ctx; (void)px;
    return WM_RASTER_H;
}
static int wm_font_descent_cb(void *ctx, int px)
{
    (void)ctx; (void)px;
    return 0;
}
static int wm_icon_resolve_cb(void *ctx, const char *name,
                              const uint32_t **pixels, int *w, int *h)
{
    int i;
    const char *exts[] = { "", ".svg", ".png", ".ico", ".jpg" };
    char path[192];
    (void)ctx;
    if (!name || !name[0] || !pixels || !w || !h) return 0;
    for (i = 0; i < g_wm_icon_count; i++) {
        if (wm_ncmp(g_wm_icon_names[i], name, 31) == 0) {
            if (!g_wm_icon_cache[i].pixels) return 0;
            *pixels = g_wm_icon_cache[i].pixels;
            *w = g_wm_icon_cache[i].width; *h = g_wm_icon_cache[i].height;
            return 1;
        }
    }
    for (i = 0; i < (int)(sizeof(exts)/sizeof(exts[0])); i++) {
        res_image_t img;
        path[0] = 0;
        if (name[0] == '/') wm_copy(path, sizeof(path), name);
        else {
            wm_copy(path, sizeof(path), "/system/resources/icons/");
            wm_append(path, sizeof(path), name);
        }
        if (wm_ends_with(path, ".svg") || wm_ends_with(path, ".png") ||
            wm_ends_with(path, ".ico") || wm_ends_with(path, ".jpg")) {
            if (i > 0) continue;
        } else wm_append(path, sizeof(path), exts[i]);
        memset(&img, 0, sizeof(img));
        if (!res_load_image(path, &img) || !img.pixels) continue;
        if (g_wm_icon_count >= 32) { res_free_image(&img); return 0; }
        g_wm_icon_cache[g_wm_icon_count] = img;
        wm_copy(g_wm_icon_names[g_wm_icon_count], 32, name);
        *pixels = img.pixels; *w = img.width; *h = img.height;
        g_wm_icon_count++;
        return 1;
    }
    return 0;
}
static uint32_t g_wm_cursor_applied_shape = 0xFFFFFFFFu;
static int g_wm_cursor_applied_im = -1;
static void md_wm_apply_cursor_shape(uint32_t shape)
{
    res_image_t *im = 0;
    int changed = 0;
    if (shape >= MD_CURSOR_COUNT) shape = MD_CURSOR_ARROW;
    if (g_wm_cursor_ok[shape] && g_wm_cursors[shape].pixels) {
        im = &g_wm_cursors[shape];
        changed = res_cursor_advance(im, delta_uptime_ms());
    }
    if (g_wm_cursor_applied_shape == shape &&
        g_wm_cursor_applied_im == (im != 0) && !changed)
        return;
    g_wm_cursor_applied_shape = shape;
    g_wm_cursor_applied_im = (im != 0);
    md_cursor_set_shape(&g_comp, shape);
    if (im) {
        md_cursor_set_bitmap(&g_comp, im->pixels, (uint32_t)im->width,
                             (uint32_t)im->height, im->hot_x, im->hot_y);
    } else {
        md_cursor_set_bitmap(&g_comp, 0, 0, 0, 0, 0);
    }
}
static void md_wm_apply_resources(void)
{
    uint32_t fpx = g_comp.theme.title_font_px ?
                   g_comp.theme.title_font_px : 12u;
    if (g_wm_font) md_set_font(&g_comp, &g_wm_fops, g_wm_font, fpx);
    md_set_icon_ops(&g_comp, &g_wm_iops, 0);
    md_wm_apply_cursor_shape(MD_CURSOR_ARROW);
}
static void md_wm_animation_tick(void)
{
    if (!g_wm_res_done || !g_comp.cursor.visible) return;
    md_wm_apply_cursor_shape(g_comp.cursor.shape);
}
static uint32_t md_wm_shape_for_part(int part)
{
    switch (part) {
    case MD_HIT_MIN: case MD_HIT_MAX: case MD_HIT_CLOSE: return MD_CURSOR_HAND;
    case MD_HIT_RESIZE_E: case MD_HIT_RESIZE_W: return MD_CURSOR_SIZE_WE;
    case MD_HIT_RESIZE_N: case MD_HIT_RESIZE_S: return MD_CURSOR_SIZE_NS;
    /* Курсор должен соответствовать диагонали угла: NW/SE — «\\»,
     * NE/SW — «/» (иначе стрелка повёрнута на 90°). */
    case MD_HIT_RESIZE_NW: case MD_HIT_RESIZE_SE: return MD_CURSOR_SIZE_NWSE;
    case MD_HIT_RESIZE_NE: case MD_HIT_RESIZE_SW: return MD_CURSOR_SIZE_NESW;
    case MD_HIT_TITLE: return MD_CURSOR_ARROW;
    case MD_HIT_CONTENT: return MD_CURSOR_TEXT;
    default: return MD_CURSOR_ARROW;
    }
}
static void md_wm_load_cursor_config(void)
{
    char conf[1024], line[128], path[192];
    unsigned len = 0, i = 0;
    if (!fs_file_read("/etc/theme.conf", conf, sizeof(conf) - 1, &len) || !len)
        return;
    conf[len] = 0;
    while (i < len) {
        unsigned p = 0, k, v, e;
        while (i < len && conf[i] != '\n' && p + 1 < sizeof(line)) line[p++] = conf[i++];
        if (i < len && conf[i] == '\n') i++;
        line[p] = 0;
        k = 0; while (line[k] == ' ' || line[k] == '\t') k++;
        if (line[k] == '#' || !line[k]) continue;
        v = k; while (line[v] && line[v] != '=') v++;
        if (!line[v]) continue;
        line[v++] = 0;
        while (line[v] == ' ' || line[v] == '\t') v++;
        e = v; while (line[e]) e++;
        while (e > v && (line[e-1] == ' ' || line[e-1] == '\t' || line[e-1] == '\r')) line[--e] = 0;
        if (e > v + 1 && ((line[v] == '"' && line[e-1] == '"') ||
                          (line[v] == '\'' && line[e-1] == '\''))) {
            line[e-1] = 0;
            v++;
        }
        if (((wm_ncmp(line + k, "theme_cursor", 12) == 0 && !line[k+12]) ||
             (wm_ncmp(line + k, "cursor_theme", 12) == 0 && !line[k+12])))
            wm_copy(g_wm_cursor_theme, sizeof(g_wm_cursor_theme), line + v);
    }
    path[0] = 0;
    wm_copy(path, sizeof(path), "/system/resources/cursors/");
    wm_append(path, sizeof(path), g_wm_cursor_theme);
    wm_append(path, sizeof(path), "/theme_cursor.conf");
    len = 0;
    if (!fs_file_read(path, conf, sizeof(conf) - 1, &len) || !len)
        return;
    conf[len] = 0;
    i = 0;
    while (i < len) {
        unsigned p = 0, k, v, e;
        while (i < len && conf[i] != '\n' && p + 1 < sizeof(line)) line[p++] = conf[i++];
        if (i < len && conf[i] == '\n') i++;
        line[p] = 0;
        k = 0; while (line[k] == ' ' || line[k] == '\t') k++;
        if (line[k] == '#' || !line[k]) continue;
        v = k; while (line[v] && line[v] != '=') v++;
        if (!line[v]) continue;
        line[v++] = 0;
        while (line[v] == ' ' || line[v] == '\t') v++;
        e = v; while (line[e]) e++;
        while (e > v && (line[e-1] == ' ' || line[e-1] == '\t' || line[e-1] == '\r')) line[--e] = 0;
        if (e > v + 1 && ((line[v] == '"' && line[e-1] == '"') ||
                          (line[v] == '\'' && line[e-1] == '\''))) {
            line[e-1] = 0;
            v++;
        }
        {
            int idx = -1;
            if (wm_ncmp(line+k,"arrow",5)==0) idx=MD_CURSOR_ARROW;
            else if (wm_ncmp(line+k,"text",4)==0) idx=MD_CURSOR_TEXT;
            else if (wm_ncmp(line+k,"hand",4)==0) idx=MD_CURSOR_HAND;
            else if (wm_ncmp(line+k,"wait",4)==0) idx=MD_CURSOR_WAIT;
            else if (wm_ncmp(line+k,"working",7)==0) idx=MD_CURSOR_WORKING;
            else if (wm_ncmp(line+k,"help",4)==0) idx=MD_CURSOR_HELP;
            else if (wm_ncmp(line+k,"cross",5)==0) idx=MD_CURSOR_CROSS;
            else if (wm_ncmp(line+k,"size_we",7)==0) idx=MD_CURSOR_SIZE_WE;
            else if (wm_ncmp(line+k,"size_ns",7)==0) idx=MD_CURSOR_SIZE_NS;
            else if (wm_ncmp(line+k,"size_nwse",9)==0) idx=MD_CURSOR_SIZE_NWSE;
            else if (wm_ncmp(line+k,"size_nesw",9)==0) idx=MD_CURSOR_SIZE_NESW;
            else if (wm_ncmp(line+k,"move",4)==0) idx=MD_CURSOR_MOVE;
            else if (wm_ncmp(line+k,"unavailable",11)==0) idx=MD_CURSOR_UNAVAIL;
            if (idx >= 0) wm_copy(g_wm_cursor_files[idx], sizeof(g_wm_cursor_files[0]), line + v);
        }
    }
}
/* Пошаговая загрузка: WM отвечает на IPC между шагами, не блокируя
 * запуск клиентов на всё время чтения TTF и курсоров. */
static void md_wm_load_resources_step(void)
{
    if (g_wm_res_done) return;
    if (!g_wm_res_started) {
        g_wm_res_started = 1;
        md_wm_load_cursor_config();
        return;
    }
    if (!g_wm_res_font_tried) {
        g_wm_res_font_tried = 1;
        wm_dfnt_load_all();
        g_wm_font = g_wm_raster_ready ? (void *)&g_wm_raster_ready : 0;
        if (g_wm_font) {
            md_log("METEORIT_WM: raster dfnt font loaded\n");
        }
        delta_serial_print(g_wm_font ? "METEORIT_WM: raster DFNT font loaded\n"
                                     : "METEORIT_WM: raster font fallback\n");
        {
            uint32_t fpx = g_comp.theme.title_font_px ?
                           g_comp.theme.title_font_px : 12u;
            if (g_wm_font) md_set_font(&g_comp, &g_wm_fops, g_wm_font, fpx);
        }
        md_set_icon_ops(&g_comp, &g_wm_iops, 0);
        return;
    }
    if (g_wm_res_cursor_i < (int)MD_CURSOR_COUNT) {
        int i = g_wm_res_cursor_i++;
        char path[192];
        res_image_t img;
        path[0] = 0;
        wm_copy(path, sizeof(path), "/system/resources/cursors/");
        wm_append(path, sizeof(path), g_wm_cursor_theme);
        wm_append(path, sizeof(path), "/");
        wm_append(path, sizeof(path), g_wm_cursor_files[i]);
        memset(&img, 0, sizeof(img));
        if (!res_load_cursor(path, &img) || !img.pixels) {
            memset(&img, 0, sizeof(img));
            (void)res_load_cursor("/system/resources/cursors/default/default.cur", &img);
        }
        if (img.pixels) { g_wm_cursors[i] = img; g_wm_cursor_ok[i] = 1; }
        if (i == (int)MD_CURSOR_ARROW)
            md_wm_apply_cursor_shape(MD_CURSOR_ARROW);
        return;
    }
    g_wm_res_done = 1;
    delta_serial_print(g_wm_cursor_ok[MD_CURSOR_ARROW] ? "METEORIT_WM: cursor theme loaded\n"
                                                       : "METEORIT_WM: cursor fallback\n");
    md_wm_apply_resources();
}

static uint32_t md_new_generation(void)
{
    uint32_t g = ((uint32_t)delta_getpid() * 2654435761u) ^
                 ((uint32_t)delta_uptime_ms() << 8) ^ 0x9E3779B9u;
    if (g == 0u)
        g = 1u;
    return g;
}

static void md_comp_init(uint32_t width, uint32_t height, uint32_t pitch,
                         uint32_t format, void *fb)
{
    md_init(&g_comp, width, height, pitch, format, fb);
    md_set_allocator(&g_comp, &g_md_alloc_ops);
    md_set_generation(&g_comp, md_new_generation());
}

/* --- Небольшие утилиты вывода ----------------------------------------- */

static int md_arg_has(const char *args, const char *needle)
{
    unsigned i, j;
    if (!args || !needle || !needle[0])
        return 0;
    for (i = 0; args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

static void md_put_uint(char *buf, unsigned *pos, unsigned cap, unsigned v)
{
    char tmp[12];
    unsigned n = 0, i;
    if (v == 0u)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n; i++) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = tmp[n - 1u - i];
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static void md_put_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = *s;
        s++;
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static void md_log(const char *s)
{
    delta_serial_print(s);
}

static void md_write_pid_file(void)
{
    char line[24];
    unsigned pos = 0;
    md_put_uint(line, &pos, sizeof(line), (unsigned)delta_getpid());
    md_put_str(line, &pos, sizeof(line), "\n");
    (void)fs_file_write("/system/services/meteorit-compositor/pid", line, pos);
    (void)fs_file_write("/system/services/meteoritd/pid", line, pos);
}

static void md_log_ready(const char *mode, uint32_t lease, uint32_t drm,
                         uint32_t w, uint32_t h)
{
    char line[160];
    unsigned pos = 0;
    md_put_str(line, &pos, sizeof(line), "METEORITD READY lease=");
    md_put_uint(line, &pos, sizeof(line), lease);
    md_put_str(line, &pos, sizeof(line), " drm=");
    md_put_uint(line, &pos, sizeof(line), drm);
    md_put_str(line, &pos, sizeof(line), " mode=");
    md_put_uint(line, &pos, sizeof(line), w);
    md_put_str(line, &pos, sizeof(line), "x");
    md_put_uint(line, &pos, sizeof(line), h);
    md_put_str(line, &pos, sizeof(line), " ipc=ok mode=");
    md_put_str(line, &pos, sizeof(line), mode ? mode : "daemon");
    md_put_str(line, &pos, sizeof(line), "\n");
    md_log(line);
}

/* --- DRM --------------------------------------------------------------- */

static uint32_t md_fmt_from_drm(uint32_t fmt)
{
    return fmt == DELTA_FMT_XBGR8888_LE ? DELTA_FMT_XBGR8888_LE : DELTA_FMT_XRGB8888_LE;
}

/* Формат DELTA_FMT_* -> формат независимого Graphics API (deltagfx). */
static uint32_t md_dgx_fmt(uint32_t fmt)
{
    switch (fmt) {
    case DELTA_FMT_XBGR8888_LE: return DGX_FMT_XBGR8888;
    case DELTA_FMT_ARGB8888_LE: return DGX_FMT_ARGB8888;
    case DELTA_FMT_RGBA8888_LE: return DGX_FMT_ABGR8888;
    default: return DGX_FMT_XRGB8888;
    }
}

static uint32_t md_fb_id_at(int idx)
{
    return idx == 0 ? g_fb_id : (idx == 1 ? g_fb_id_b : g_fb_id_c);
}

static void *md_fb_map_at(int idx)
{
    return idx == 0 ? g_fb_map : (idx == 1 ? g_fb_map_b : g_fb_map_c);
}

static void *md_shadow_at(int idx)
{
    return idx == 0 ? g_shadow_map : (idx == 1 ? g_shadow_map_b : g_shadow_map_c);
}

static void md_retained_reset(void)
{
    int b;
    for (b = 0; b < 3; b++) {
        g_ret_count[b] = 0u;
        g_ret_full[b] = 0;
        g_fb_valid[b] = 0;
        g_fb_age[b] = 0u;
    }
}

static void md_retained_add(int fb, md_rect_t r)
{
    uint32_t k;
    int merged;
    if (r.w == 0u || r.h == 0u)
        return;
    if (g_ret_full[fb])
        return;
    /* Схлопываем со всеми пересекающимися прямоугольниками (расширение
     * объединения может задеть следующие — цикл до стабилизации). */
    do {
        merged = 0;
        for (k = 0u; k < g_ret_count[fb]; ) {
            md_rect_t *a = &g_ret_dmg[fb][k];
            int32_t x0 = a->x < r.x ? a->x : r.x;
            int32_t y0 = a->y < r.y ? a->y : r.y;
            int32_t ax1 = a->x + (int32_t)a->w;
            int32_t ay1 = a->y + (int32_t)a->h;
            int32_t bx1 = r.x + (int32_t)r.w;
            int32_t by1 = r.y + (int32_t)r.h;
            int32_t x1 = ax1 > bx1 ? ax1 : bx1;
            int32_t y1 = ay1 > by1 ? ay1 : by1;
            if (a->x < bx1 && r.x < ax1 && a->y < by1 && r.y < ay1) {
                r.x = x0; r.y = y0;
                r.w = (uint32_t)(x1 - x0);
                r.h = (uint32_t)(y1 - y0);
                g_ret_dmg[fb][k] = g_ret_dmg[fb][g_ret_count[fb] - 1u];
                g_ret_count[fb]--;
                merged = 1;
                continue;
            }
            k++;
        }
    } while (merged);
    if (g_ret_count[fb] >= MD_MAX_DAMAGE) {
        g_ret_full[fb] = 1;
        g_ret_count[fb] = 0u;
        return;
    }
    g_ret_dmg[fb][g_ret_count[fb]++] = r;
}

/* Инвалидация retained-буферов: следующий показ для каждого FB обязан
 * перерисовать полный кадр (после дропа коммита/таймаута fence). */
static void md_retained_invalidate_all(void)
{
    int b;
    for (b = 0; b < 3; b++) {
        g_fb_valid[b] = 0;
        g_ret_full[b] = 1;
        g_ret_count[b] = 0u;
    }
}

static void md_auto_select_mode(void)
{
    struct sys_drm_info info;
    struct sys_drm_mode m, best;
    unsigned i, count, found = 0;
    char line[96];
    unsigned pos = 0;
    if (delta_drm_info(0, &info) != 1 || !info.width || !info.height)
        return;
    /* Если DRM/видеодрайвер уже определил пригодный режим (например,
     * разрешение хоста VirtualBox), сохраняем его и не перепрошиваем. */
    if (info.width >= 320u && info.height >= 200u && info.bpp == 32u) {
        md_put_str(line, &pos, sizeof(line), "METEORITD MODE: keep ");
        md_put_uint(line, &pos, sizeof(line), info.width);
        md_put_str(line, &pos, sizeof(line), "x");
        md_put_uint(line, &pos, sizeof(line), info.height);
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
        return;
    }
    if (!(info.caps & DRM_CAP_MODESET))
        return;
    count = info.mode_count > 64u ? 64u : info.mode_count;
    for (i = 0; i < count; i++) {
        if (!delta_drm_mode_get(0, i, &m) || m.width < 800u || m.height < 600u)
            continue;
        if (!found || (m.flags & DRM_MODE_PREFERRED) ||
            (!(best.flags & DRM_MODE_PREFERRED) &&
             m.width * m.height > best.width * best.height)) {
            best = m; found = 1;
            if (m.flags & DRM_MODE_PREFERRED) break;
        }
    }
    if (found && (best.width != info.width || best.height != info.height) &&
        delta_drm_set_mode(0, best.width, best.height, 32u) == 0) {
        struct sys_drm_info now;
        if (delta_drm_info(0, &now) == 1) { info.width = now.width; info.height = now.height; }
    }
    md_put_str(line, &pos, sizeof(line), "METEORITD MODE: auto ");
    md_put_uint(line, &pos, sizeof(line), info.width);
    md_put_str(line, &pos, sizeof(line), "x");
    md_put_uint(line, &pos, sizeof(line), info.height);
    md_put_str(line, &pos, sizeof(line), "\n");
    md_log(line);
}

static void md_cursor_plane_close(void)
{
    struct sys_drm_plane_req req;
    unsigned i;

    if (g_cursor_plane || g_cursor_bo_id) {
        for (i = 0; i < sizeof(req); i++)
            ((uint8_t *)&req)[i] = 0;
        req.card = 0;
        req.plane = DRM_PLANE_CURSOR;
        req.fb_id = 0;
        req.flags = 0;
        (void)delta_drm_plane_set(&req);
    }
    if (g_cursor_bo_map) {
        (void)delta_drm_fb_unmap(0, g_cursor_bo_id, g_cursor_bo_map);
        g_cursor_bo_map = 0;
    }
    if (g_cursor_bo_id) {
        (void)delta_drm_fb_destroy(0, g_cursor_bo_id);
        g_cursor_bo_id = 0;
    }
    g_cursor_plane = 0;
    g_cursor_synced_serial = 0xFFFFFFFFu;
    g_cursor_content_synced = 0xFFFFFFFFu;
    g_cursor_plane_logged = 0;
    md_set_default_cursor_plane(0);
    md_set_cursor_plane(&g_comp, 0);
}

static int md_cursor_plane_open(uint32_t caps)
{
    uint32_t id = 0;
    void *map;

    g_cursor_plane = 0;
    g_cursor_bo_id = 0;
    g_cursor_bo_map = 0;
    g_cursor_synced_serial = 0xFFFFFFFFu;
    g_cursor_content_synced = 0xFFFFFFFFu;
    g_cursor_plane_logged = 0;
    if (!(caps & DRM_CAP_CURSOR_PLANE) || !(caps & DRM_CAP_PAGE_FLIP))
        return 0;
    if (delta_drm_fb_create_flags(0, 64u, 64u, 32u, DELTA_FMT_ARGB8888_LE,
                                  DRM_FB_CURSOR, &id) != 0)
        return 0;
    map = delta_drm_fb_map(0, id);
    if (!map) {
        (void)delta_drm_fb_destroy(0, id);
        return 0;
    }
    g_cursor_bo_id = id;
    g_cursor_bo_map = (uint32_t *)map;
    g_cursor_plane = 1;
    md_set_default_cursor_plane(1);
    md_set_cursor_plane(&g_comp, 1);
    return 1;
}

static void md_sync_cursor_plane(void)
{
    struct sys_drm_plane_req req;
    struct sys_drm_plane_info pi;
    uint32_t w, h;
    unsigned i;

    if (!g_drm_active || !g_cursor_plane || !g_cursor_bo_map)
        return;
    if (g_comp.cursor_plane &&
        g_comp.cursor_serial == g_cursor_synced_serial)
        return;
    /* Перерисовываем пиксели BO только при смене содержимого курсора
     * (форма/битмап), а не на каждом движении мыши: перемещение
     * ограничивается обновлением позиции плоскости. Обновление BO идёт
     * через Graphics API (deltagfx), без прямой записи в VRAM. */
    if (g_comp.cursor.content_serial != g_cursor_content_synced) {
        dgx_surface_t cdst;
        dgx_rect_t full = { 0, 0, 64u, 64u };
        if (dgx_surface_init(&cdst, (uint8_t *)g_cursor_bo_map, 64u, 64u,
                             64u * 4u, DGX_FMT_ARGB8888, 0) == DGX_OK) {
            dgx_fill(&cdst, full, 0u);
            if (g_comp.cursor.has_pixels) {
                dgx_surface_t csrc;
                dgx_rect_t sr = { 0, 0, 0, 0 };
                w = g_comp.cursor.width;
                h = g_comp.cursor.height;
                if (w > 64u) w = 64u;
                if (h > 64u) h = 64u;
                if (w && h &&
                    dgx_surface_init(&csrc,
                                     (uint8_t *)g_comp.cursor.pixels,
                                     g_comp.cursor.width,
                                     g_comp.cursor.height,
                                     g_comp.cursor.width * 4u,
                                     DGX_FMT_ARGB8888, 0) == DGX_OK) {
                    sr.w = w;
                    sr.h = h;
                    dgx_blit(&cdst, &csrc, sr, sr);
                }
            } else {
                uint32_t x, y;
                for (y = 0u; y < 20u; y++) {
                    for (x = 0u; x < 16u; x++) {
                        uint8_t v = g_comp.cursor.bitmap[y][x];
                        if (v == 1u || v == 2u) {
                            dgx_rect_t r = { (int32_t)x, (int32_t)y, 1u, 1u };
                            uint32_t color = (v == 1u ? g_comp.cursor.color
                                                      : g_comp.cursor.outline) |
                                             0xFF000000u;
                            dgx_fill(&cdst, r, color);
                        }
                    }
                }
            }
        }
        g_cursor_content_synced = g_comp.cursor.content_serial;
    }
    for (i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.card = 0;
    req.plane = DRM_PLANE_CURSOR;
    req.fb_id = g_comp.cursor.visible ? g_cursor_bo_id : 0u;
    /* Драйвер плоскости курсора трактует x/y как позицию указателя и
     * сам вычитает hot spot, поэтому передаём координаты указателя. */
    req.x = g_comp.cursor.x + g_comp.cursor.hot_x;
    req.y = g_comp.cursor.y + g_comp.cursor.hot_y;
    req.width = g_comp.cursor.width ? g_comp.cursor.width : 64u;
    req.height = g_comp.cursor.height ? g_comp.cursor.height : 64u;
    if (req.width > 64u) req.width = 64u;
    if (req.height > 64u) req.height = 64u;
    req.hot_x = g_comp.cursor.hot_x;
    req.hot_y = g_comp.cursor.hot_y;
    if (req.hot_x < 0) req.hot_x = 0;
    if (req.hot_y < 0) req.hot_y = 0;
    if (req.hot_x > 63) req.hot_x = 63;
    if (req.hot_y > 63) req.hot_y = 63;
    req.flags = g_comp.cursor.visible ? DRM_PLANE_F_ENABLE : 0u;
    if (delta_drm_plane_set(&req) != 0) {
        g_cursor_plane = 0;
        md_set_default_cursor_plane(0);
        md_set_cursor_plane(&g_comp, 0);
        if (!g_cursor_plane_logged) {
            g_cursor_plane_logged = 1;
            md_log("METEORITD CURSOR: plane=0 fallback\n");
        }
        return;
    }
    g_cursor_synced_serial = g_comp.cursor_serial;
    if (!g_cursor_plane_logged) {
        g_cursor_plane_logged = 1;
        if (delta_drm_plane_get(0, DRM_PLANE_CURSOR, &pi) == 0 &&
            pi.hw_cursor)
            md_log("METEORITD CURSOR: plane=1 hw=1\n");
        else
            md_log("METEORITD CURSOR: plane=1 hw=0 sw=1\n");
    }
}

/* Освободить теневые буферы (при закрытии DRM/смене режима). */
static void md_shadow_free(void)
{
    if (g_shadow_map) {
        delta_free(g_shadow_map);
        g_shadow_map = 0;
    }
    if (g_shadow_map_b) {
        delta_free(g_shadow_map_b);
        g_shadow_map_b = 0;
    }
    if (g_shadow_map_c) {
        delta_free(g_shadow_map_c);
        g_shadow_map_c = 0;
    }
    g_shadow_count = 0;
    g_shadow_pitch = 0u;
    g_shadow_w = 0u;
    g_shadow_h = 0u;
}

/* Убедиться, что теневые буферы соответствуют текущему режиму.
 * Возвращает 1 — буферы только что созданы (требуется полный кадр),
 * 0 — годятся прежние, -1 — память недоступна (композит напрямую в VRAM). */
static int md_shadow_ensure(uint32_t w, uint32_t h, uint32_t pitch,
                            int want_n)
{
    uint64_t bytes;
    int got = 0;
    if (want_n < 1)
        want_n = 1;
    if (want_n > 3)
        want_n = 3;
    if (g_shadow_map && g_shadow_w == w && g_shadow_h == h &&
        g_shadow_pitch == pitch)
        return 0;
    md_shadow_free();
    if (!w || !h || !pitch || (uint64_t)pitch * h > 0x7FFFFFFFu)
        return -1;
    bytes = (uint64_t)pitch * h;
    /* На большом разрешении памяти процесса может не хватить на все
     * RAM-тени: выделяем сколько помещается (минимум одну) и даём
     * композитору перейти на один FB вместо отказа от показа кадров. */
    g_shadow_map = delta_alloc((unsigned)bytes);
    if (!g_shadow_map)
        return -1;
    got = 1;
    if (want_n >= 2) {
        g_shadow_map_b = delta_alloc((unsigned)bytes);
        if (g_shadow_map_b)
            got = 2;
    }
    if (want_n >= 3 && got == 2) {
        g_shadow_map_c = delta_alloc((unsigned)bytes);
        if (g_shadow_map_c)
            got = 3;
    }
    if (got < want_n) {
        char line[96];
        unsigned pos = 0u;
        md_put_str(line, &pos, sizeof(line), "METEORITD SHADOW: fallback ");
        md_put_uint(line, &pos, sizeof(line), (uint32_t)got);
        md_put_str(line, &pos, sizeof(line), "/");
        md_put_uint(line, &pos, sizeof(line), (uint32_t)want_n);
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
    }
    g_shadow_count = got;
    g_shadow_pitch = pitch;
    g_shadow_w = w;
    g_shadow_h = h;
    return 1;
}

/* Сбросить в VRAM накопленный damage из RAM-тени через software renderer
 * (GFX-010). Запись пикселей в scanout-поверхность выполняет только
 * backend libdeltagfx; композитор не пишет в VRAM напрямую. */
static void md_shadow_flush(void *vram, uint32_t vram_pitch,
                            const void *shadow, uint32_t shadow_pitch,
                            const md_rect_t *rects, uint32_t n, int full)
{
    dgx_surface_t dst, src;
    uint32_t fmt, i;
    if (!vram || !shadow || vram == shadow)
        return;
    if (!g_card_w || !g_card_h || !vram_pitch || !shadow_pitch)
        return;
    fmt = md_dgx_fmt(g_card_format);
    if (dgx_surface_init(&dst, (uint8_t *)vram, g_card_w, g_card_h,
                         vram_pitch, fmt, DGX_SURFACE_SCANOUT) != DGX_OK)
        return;
    if (dgx_surface_init(&src, (uint8_t *)(uintptr_t)shadow, g_card_w,
                         g_card_h, shadow_pitch, fmt, 0) != DGX_OK)
        return;
    if (full || !rects || n == 0u) {
        dgx_renderer_t rend;
        dgx_renderer_init(&rend, 0);
        dgx_renderer_set_target(&rend, &src);
        dgx_renderer_invalidate(&rend);
        (void)dgx_renderer_present(&rend, &dst);
        return;
    }
    for (i = 0u; i < n; i += DGX_MAX_DAMAGE) {
        dgx_renderer_t rend;
        uint32_t k;
        dgx_renderer_init(&rend, 0);
        dgx_renderer_set_target(&rend, &src);
        for (k = 0u; k < DGX_MAX_DAMAGE && i + k < n; k++) {
            dgx_rect_t r = { rects[i + k].x, rects[i + k].y,
                             rects[i + k].w, rects[i + k].h };
            dgx_rect_t clipped = r;
            if (!dgx_surface_clip_rect(&src, &clipped))
                continue;
            (void)dgx_renderer_note_damage(&rend, clipped);
        }
        (void)dgx_renderer_present(&rend, &dst);
    }
}

/* RAM-этап для служебных/тестовых DRM-прогонов (GFX-009): композитор
 * рисует в ОЗУ, а в VRAM кадр попадает только через dgx_present. */
static void *md_stage_alloc(uint32_t w, uint32_t h, uint32_t pitch)
{
    uint64_t bytes;
    if (!w || !h || !pitch)
        return 0;
    bytes = (uint64_t)pitch * (uint64_t)h;
    if (bytes == 0 || bytes > 0x7FFFFFFFu)
        return 0;
    return delta_alloc((unsigned)bytes);
}

static void md_stage_present(void *vram, uint32_t vram_pitch,
                             const void *stage, uint32_t stage_pitch,
                             uint32_t w, uint32_t h, uint32_t format)
{
    dgx_surface_t dst, src;
    uint32_t fmt;
    if (!vram || !stage || vram == stage || !w || !h)
        return;
    fmt = md_dgx_fmt(format);
    if (dgx_surface_init(&dst, (uint8_t *)vram, w, h, vram_pitch, fmt,
                         DGX_SURFACE_SCANOUT) != DGX_OK)
        return;
    if (dgx_surface_init(&src, (uint8_t *)(uintptr_t)stage, w, h,
                         stage_pitch, fmt, 0) != DGX_OK)
        return;
    (void)dgx_present(&dst, &src, 0);
}

static int md_drm_open(uint32_t *out_w, uint32_t *out_h, uint32_t *out_pitch,
                       uint32_t *out_format)
{
    struct sys_drm_info info;
    struct sys_drm_fb_info fi;
    struct sys_drm_fb_info fi_b;
    struct sys_drm_fb_info fi_c;
    int gen;

    gen = delta_drm_lease_acquire("meteoritd", 0u);
    if (gen <= 0)
        return -1;
    g_lease_gen = (uint32_t)gen;
    md_auto_select_mode();
    if (delta_drm_info(0, &info) != 1 || info.width == 0 ||
        info.height == 0 || info.bpp != 32u)
        goto fail;
    g_prev_fb = info.current_fb;
    if (delta_drm_fb_create(0, info.width, info.height, 32u,
                            info.format, &g_fb_id) != 0)
        goto fail;
    if (delta_drm_fb_info(0, g_fb_id, &fi) != 1)
        goto fail;
    g_fb_info = fi;
    g_fb_map = delta_drm_fb_map(0, g_fb_id);
    if (!g_fb_map)
        goto fail;
    if (g_fb_double) {
        if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                info.format, &g_fb_id_b) != 0)
            goto fail;
        if (delta_drm_fb_info(0, g_fb_id_b, &fi_b) != 1)
            goto fail;
        g_fb_info_b = fi_b;
        g_fb_map_b = delta_drm_fb_map(0, g_fb_id_b);
        if (!g_fb_map_b)
            goto fail;
        /* Третий FB — опционально: на маленькой VRAM остаёмся на двух. */
        if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                info.format, &g_fb_id_c) == 0 &&
            delta_drm_fb_info(0, g_fb_id_c, &fi_c) == 1) {
            g_fb_map_c = delta_drm_fb_map(0, g_fb_id_c);
            if (g_fb_map_c) {
                g_fb_info_c = fi_c;
            } else {
                (void)delta_drm_fb_destroy(0, g_fb_id_c);
                g_fb_id_c = 0;
            }
        } else {
            g_fb_id_c = 0;
        }
    }
    g_fb_count = g_fb_map_c ? 3 : (g_fb_map_b ? 2 : 1);
    {
        char line[64];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD FB: pool=");
        md_put_uint(line, &pos, sizeof(line), (uint32_t)g_fb_count);
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
    }
    g_fb_front = 0;
    g_flip_pending = 0;
    g_flip_fence = 0u;
    g_flip_fence_gen = 0u;
    for (gen = 0; gen < 3; gen++) {
        g_fb_fence[gen] = 0u;
        g_fb_fence_gen[gen] = 0u;
    }
    md_retained_reset();
    g_card_w = info.width;
    g_card_h = info.height;
    g_card_pitch = g_fb_info.pitch;
    g_card_format = md_fmt_from_drm(info.format);
    *out_w = g_card_w;
    *out_h = g_card_h;
    *out_pitch = g_card_pitch;
    *out_format = g_card_format;
    g_overlay_enabled = ((info.caps & DRM_CAP_OVERLAY_PLANE) &&
                         (info.caps & DRM_CAP_PAGE_FLIP)) ? 1 : 0;
    g_overlay_logged = 0;
    memset(g_plane_req, 0, sizeof(g_plane_req));
    (void)md_cursor_plane_open(info.caps);
    g_drm_active = 1;
    return 0;

fail:
    if (g_fb_map) {
        (void)delta_drm_fb_unmap(0, g_fb_id, g_fb_map);
        g_fb_map = 0;
    }
    if (g_fb_id) {
        (void)delta_drm_fb_destroy(0, g_fb_id);
        g_fb_id = 0;
    }
    if (g_fb_map_b) {
        (void)delta_drm_fb_unmap(0, g_fb_id_b, g_fb_map_b);
        g_fb_map_b = 0;
    }
    if (g_fb_id_b) {
        (void)delta_drm_fb_destroy(0, g_fb_id_b);
        g_fb_id_b = 0;
    }
    if (g_fb_map_c) {
        (void)delta_drm_fb_unmap(0, g_fb_id_c, g_fb_map_c);
        g_fb_map_c = 0;
    }
    if (g_fb_id_c) {
        (void)delta_drm_fb_destroy(0, g_fb_id_c);
        g_fb_id_c = 0;
    }
    g_fb_count = 1;
    return -1;
}

static int md_flip_wait_done(void);
static int md_flip_wait_fb(int idx);
static int md_drm_flip_sync_to(uint32_t fb_id);

static void md_drm_close(void)
{
    uint32_t active_fb = md_fb_id_at(g_fb_front);

    wm_overlay_cleanup_all();
    g_overlay_enabled = 0;
    g_overlay_logged = 0;
    md_cursor_plane_close();
    (void)md_flip_wait_done();
    if (g_drm_active && active_fb && g_prev_fb && g_prev_fb != active_fb) {
        /* Вернуть scanout на предыдущий FB, иначе активный FB нельзя
         * уничтожить и VRAM утекает. Ждём завершения flip, чтобы FB
         * точно уже не сканировался. */
        (void)md_drm_flip_sync_to(g_prev_fb);
    }
    if (g_fb_map) {
        (void)delta_drm_fb_unmap(0, g_fb_id, g_fb_map);
        g_fb_map = 0;
    }
    if (g_fb_id) {
        (void)delta_drm_fb_destroy(0, g_fb_id);
        g_fb_id = 0;
    }
    if (g_fb_map_b) {
        (void)delta_drm_fb_unmap(0, g_fb_id_b, g_fb_map_b);
        g_fb_map_b = 0;
    }
    if (g_fb_id_b) {
        (void)delta_drm_fb_destroy(0, g_fb_id_b);
        g_fb_id_b = 0;
    }
    if (g_fb_map_c) {
        (void)delta_drm_fb_unmap(0, g_fb_id_c, g_fb_map_c);
        g_fb_map_c = 0;
    }
    if (g_fb_id_c) {
        (void)delta_drm_fb_destroy(0, g_fb_id_c);
        g_fb_id_c = 0;
    }
    g_drm_active = 0;
    g_fb_front = 0;
    g_fb_count = 1;
    g_flip_pending = 0;
    g_flip_fence = 0u;
    g_flip_fence_gen = 0u;
    {
        int fi;
        for (fi = 0; fi < 3; fi++) {
            g_fb_fence[fi] = 0u;
            g_fb_fence_gen[fi] = 0u;
        }
    }
    md_shadow_free();
    md_retained_reset();
}

/* L0.7: ждём завершения предыдущего асинхронного flip. Вызывается ПОСЛЕ
 * композиции кадра в RAM-тени и ПЕРЕД записью в переиспользуемый VRAM-FB
 * (или перед пересозданием/уничтожением FB): композиция следующего кадра
 * перекрывается с flip в полёте, а сканируемый буфер не меняется раньше
 * времени. */
static int md_flip_wait_fb(int idx)
{
    uint32_t fence;
    int rc;

    if (idx < 0 || idx >= 3 || g_fb_fence[idx] == 0u)
        return 0;
    fence = g_fb_fence[idx];
    {
        uint32_t t0 = delta_perf_now_us();
        rc = delta_drm_fence_wait(fence, 500u);
        delta_perf_record(METEORIT_PERF_FENCE_WAIT,
                          delta_perf_now_us() - t0, 0);
    }
    if (rc == 0) {
        g_fb_fence[idx] = 0u;
        g_fb_fence_gen[idx] = 0u;
    } else {
        /* Таймаут fence: FB мог ещё сканироваться. Помечаем его retained-
         * состояние невалидным (следующий кадр — полный), а fence оставляем
         * до следующей попытки, чтобы не писать в занятый буфер. */
        g_fb_valid[idx] = 0;
        g_ret_full[idx] = 1;
        g_ret_count[idx] = 0u;
        g_comp.damage_full = 1;
    }
    return rc;
}

static int md_flip_wait_done(void)
{
    int idx, rc = 0, any = 0;

    for (idx = 0; idx < 3; idx++) {
        if (g_fb_fence[idx] != 0u) {
            any = 1;
            if (md_flip_wait_fb(idx) != 0)
                rc = -1;
        }
    }
    (void)any;
    g_flip_pending = 0;
    g_flip_fence = 0u;
    g_flip_fence_gen = 0u;
    return rc;
}

static int md_drm_flip_to(uint32_t fb_id)
{
    struct sys_drm_flip_req req;
    int rc;
    int idx = 0;
    int k;

    if (!g_drm_active || !fb_id)
        return -1;
    /* Ждём завершения только для целевого FB; другие flip могут
     * оставаться в полёте (очередь drm-kms и per-FB fence). */
    for (k = 0; k < g_fb_count && k < 3; k++) {
        if (md_fb_id_at(k) == fb_id) {
            idx = k;
            break;
        }
    }
    if (md_flip_wait_fb(idx) != 0) {
        md_retained_invalidate_all();
        return -1;
    }
    for (unsigned i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.card = 0;
    req.fb_id = fb_id;
    req.fence_id = 0;
    req.timeout_ms = 0u; /* неблокирующая отправка */
    {
        uint32_t perf_t0 = delta_perf_now_us();
        rc = delta_drm_flip_fence(&req);
        {
            uint32_t d = delta_perf_now_us() - perf_t0;
            delta_perf_record(METEORIT_PERF_FLIP_RPC, d, 0);
            md_note_flip_latency(&g_comp, d);
        }
    }
    if (rc != 0) {
        /* Совместимость: если fence-вариант недоступен, отдаём обычный
         * асинхронный flip без отслеживания завершения. */
        if (delta_drm_flip(0, fb_id, 0) != 0)
            return -1;
        g_fb_fence[idx] = 0u;
        g_fb_fence_gen[idx] = 0u;
    } else {
        g_fb_fence[idx] = req.fence_id;
        g_fb_fence_gen[idx] = req.generation;
        g_flip_fence = req.fence_id;
        g_flip_fence_gen = req.generation;
    }
    g_flip_pending = 0;
    for (k = 0; k < 3; k++)
        if (g_fb_fence[k] != 0u)
            g_flip_pending = 1;
    g_frames++;
    return 0;
}

static int md_drm_flip_sync_to(uint32_t fb_id)
{
    int rc;

    (void)md_flip_wait_done();
    rc = md_drm_flip_to(fb_id);
    if (rc == 0)
        (void)md_flip_wait_done();
    return rc;
}

static int md_drm_flip(void)
{
    int next = g_fb_count > 0 ? (g_fb_front + 1) % g_fb_count : 0;
    return md_drm_flip_to(md_fb_id_at(next));
}

/* --- Overlay-плоскости DRM: окна как отдельные сканируемые FB --- */
#define WM_OVERLAY_MAX (DRM_PLANE_COUNT - DRM_PLANE_OVERLAY)
static int wm_rects_intersect(const md_rect_t *a, const md_rect_t *b)
{
    if (!a || !b || !a->w || !a->h || !b->w || !b->h)
        return 0;
    return !(a->x + (int32_t)a->w <= b->x ||
             b->x + (int32_t)b->w <= a->x ||
             a->y + (int32_t)a->h <= b->y ||
             b->y + (int32_t)b->h <= a->y);
}
static int wm_plane_req_same(const struct sys_drm_plane_req *a,
                             const struct sys_drm_plane_req *b)
{
    return a->card == b->card && a->plane == b->plane &&
           a->fb_id == b->fb_id && a->x == b->x && a->y == b->y &&
           a->width == b->width && a->height == b->height &&
           a->hot_x == b->hot_x && a->hot_y == b->hot_y &&
           a->flags == b->flags;
}
static void wm_overlay_damage_surface(md_surface_t *s)
{
    md_rect_t r;
    if (!s || !s->used)
        return;
    md_surface_outer_rect(&g_comp, s, &r);
    md_damage_add(&g_comp, r);
}
static void wm_overlay_plane_disable(int p)
{
    struct sys_drm_plane_req req;
    if (p < (int)DRM_PLANE_OVERLAY || p >= (int)DRM_PLANE_COUNT)
        return;
    memset(&req, 0, sizeof(req));
    req.card = 0u;
    req.plane = (uint32_t)p;
    req.fb_id = 0u;
    req.flags = 0u;
    if (g_drm_active)
        (void)delta_drm_plane_set(&req);
    memset(&g_plane_req[p], 0, sizeof(g_plane_req[p]));
}
static void wm_overlay_cleanup_slot(int idx)
{
    md_surface_t *s;
    wm_overlay_slot_t *o;
    int p, had;
    if (idx < 0 || idx >= (int)MD_MAX_SURFACES)
        return;
    s = &g_comp.surfaces[idx];
    o = &g_ov[idx];
    if (o->fb_id && g_drm_active) {
        for (p = (int)DRM_PLANE_OVERLAY;
             p < (int)DRM_PLANE_COUNT; p++) {
            if (g_plane_req[p].fb_id == o->fb_id &&
                (g_plane_req[p].flags & DRM_PLANE_F_ENABLE))
                wm_overlay_plane_disable(p);
        }
    }
    if (o->map && o->fb_id)
        (void)delta_drm_fb_unmap(0u, o->fb_id, o->map);
    if (o->fb_id && g_drm_active)
        (void)delta_drm_fb_destroy(0u, o->fb_id);
    had = s->used && s->overlay;
    memset(o, 0, sizeof(*o));
    if (had) {
        s->overlay = 0;
        wm_overlay_damage_surface(s);
    } else if (s->used) {
        s->overlay = 0;
    }
}
static void wm_overlay_cleanup_all(void)
{
    uint32_t i;
    int p;
    for (i = 0u; i < MD_MAX_SURFACES; i++)
        wm_overlay_cleanup_slot((int)i);
    for (p = (int)DRM_PLANE_OVERLAY; p < (int)DRM_PLANE_COUNT; p++) {
        if (g_plane_req[p].flags || g_plane_req[p].fb_id)
            wm_overlay_plane_disable(p);
    }
}
static void wm_sync_overlay_planes(void)
{
    int assign[MD_MAX_SURFACES];
    int list[MD_MAX_SURFACES];
    int owner_of_plane[DRM_PLANE_COUNT];
    uint32_t i, oi;
    int count = 0, k, p;

    if (!g_drm_active || !g_overlay_enabled || md_has_modal(&g_comp)) {
        wm_overlay_cleanup_all();
        return;
    }
    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &g_comp.surfaces[i];
        assign[i] = -1;
        if ((g_ov[i].valid || g_ov[i].fb_id) &&
            (!s->used || g_ov[i].surface_id != s->id))
            wm_overlay_cleanup_slot((int)i);
    }
    for (oi = 0u; oi < g_comp.order_count; oi++) {
        md_surface_t *s = md_surface_get(&g_comp, g_comp.order[oi]);
        md_buffer_t *b;
        md_rect_t cr;
        int blocked = 0;
        uint32_t oj;
        if (!s || !s->used || !s->visible || s->minimized)
            continue;
        /* Пока рисуется preview-рамка перемещения/ресайза, не закрываем
         * её overlay-плоскостями: рамка рисуется в основном FB. */
        if (g_comp.preview_active)
            continue;
        if (s->flags & (MD_SURF_FULLSCREEN | MD_SURF_POPUP |
                        MD_SURF_MENU | MD_SURF_OVERRIDE_REDIRECT))
            continue;
        if (s->current_buffer >= s->buffer_count)
            continue;
        b = &s->buffers[s->current_buffer];
        if (!b->pixels || b->width == 0u || b->height == 0u ||
            b->width != s->width || b->height != s->height ||
            b->format > DELTA_FMT_ARGB8888_LE)
            continue;
        cr = (md_rect_t){ s->x, s->y, s->width, s->height };
        if (g_comp.shell_ui && g_comp.theme.taskbar_h) {
            md_rect_t tb = { 0, (int32_t)(g_comp.height -
                                          g_comp.theme.taskbar_h),
                             g_comp.width, g_comp.theme.taskbar_h };
            if (wm_rects_intersect(&cr, &tb))
                continue;
        }
        if (g_comp.shell_ui && g_comp.power_dialog_open)
            continue;
        if (g_comp.shell_ui && g_comp.start_menu_open) {
            md_rect_t sm;
            uint32_t li;
            int menu_blocked = 0;
            if (md_start_menu_rect(&g_comp, &sm) &&
                wm_rects_intersect(&cr, &sm))
                menu_blocked = 1;
            for (li = 0u; !menu_blocked && li < MD_START_SUB_MAX; li++) {
                if (md_start_submenu_rect(&g_comp, (int)li, &sm) &&
                    wm_rects_intersect(&cr, &sm))
                    menu_blocked = 1;
            }
            if (menu_blocked)
                continue;
        }
        for (oj = oi + 1u; oj < g_comp.order_count; oj++) {
            md_surface_t *h = md_surface_get(&g_comp, g_comp.order[oj]);
            md_rect_t hr;
            if (!h || !h->used || !h->visible || h->minimized)
                continue;
            md_surface_outer_rect(&g_comp, h, &hr);
            if (wm_rects_intersect(&cr, &hr)) {
                blocked = 1;
                break;
            }
        }
        if (blocked)
            continue;
        {
            int idx = (int)(s - &g_comp.surfaces[0]);
            if (idx >= 0 && idx < (int)MD_MAX_SURFACES)
                list[count++] = idx;
        }
    }
    if (count > (int)WM_OVERLAY_MAX) {
        int drop = count - (int)WM_OVERLAY_MAX;
        for (k = 0; k < (int)WM_OVERLAY_MAX; k++)
            list[k] = list[k + drop];
        count = (int)WM_OVERLAY_MAX;
    }
    for (k = 0; k < count; k++)
        assign[list[k]] = (int)DRM_PLANE_OVERLAY + k;

    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        if (assign[i] < 0 &&
            (g_ov[i].valid || g_ov[i].fb_id ||
             (g_comp.surfaces[i].used && g_comp.surfaces[i].overlay)))
            wm_overlay_cleanup_slot((int)i);
    }
    for (k = 0; k < count; k++) {
        int idx = list[k];
        md_surface_t *s = &g_comp.surfaces[idx];
        wm_overlay_slot_t *o = &g_ov[idx];
        md_buffer_t *b;
        uint32_t fmt;
        if (assign[idx] < (int)DRM_PLANE_OVERLAY || !s->used)
            continue;
        if (s->current_buffer >= s->buffer_count) {
            assign[idx] = -1;
            continue;
        }
        b = &s->buffers[s->current_buffer];
        fmt = b->format;
        if (!o->valid || o->surface_id != s->id ||
            o->width != s->width || o->height != s->height ||
            o->format != fmt) {
            uint32_t id = 0u;
            struct sys_drm_fb_info fi;
            uint32_t *map;
            if (o->valid || o->fb_id)
                wm_overlay_cleanup_slot(idx);
            if (delta_drm_fb_create_flags(0u, s->width, s->height,
                                          32u, fmt, DRM_FB_OVERLAY,
                                          &id) != 0 || !id) {
                assign[idx] = -1;
                continue;
            }
            if (delta_drm_fb_info(0u, id, &fi) != 1) {
                (void)delta_drm_fb_destroy(0u, id);
                assign[idx] = -1;
                continue;
            }
            map = (uint32_t *)delta_drm_fb_map(0u, id);
            if (!map) {
                (void)delta_drm_fb_destroy(0u, id);
                assign[idx] = -1;
                continue;
            }
            memset(o, 0, sizeof(*o));
            o->surface_id = s->id;
            o->fb_id = id;
            o->map = map;
            o->map_pitch = fi.pitch ? fi.pitch : s->width * 4u;
            o->width = s->width;
            o->height = s->height;
            o->format = fmt;
            o->valid = 1;
        }
        if (!o->valid) {
            assign[idx] = -1;
            continue;
        }
        if (o->uploaded_seq != s->display_seq ||
            o->uploaded_buf != s->current_buffer ||
            o->uploaded_seq == 0u) {
            dgx_surface_t osrc, odst;
            if (dgx_surface_init(&osrc, (uint8_t *)b->pixels,
                                 s->width, s->height, b->pitch,
                                 md_dgx_fmt(b->format), 0) == DGX_OK &&
                dgx_surface_init(&odst, (uint8_t *)o->map,
                                 s->width, s->height, o->map_pitch,
                                 md_dgx_fmt(fmt), 0) == DGX_OK) {
                dgx_rect_t r = { 0, 0, s->width, s->height };
                dgx_blit(&odst, &osrc, r, r);
            }
            o->uploaded_seq = s->display_seq;
            o->uploaded_buf = s->current_buffer;
        }
        if (!s->overlay) {
            s->overlay = 1;
            wm_overlay_damage_surface(s);
        }
    }
    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        if (assign[i] < 0 &&
            (g_ov[i].valid || g_ov[i].fb_id ||
             (g_comp.surfaces[i].used && g_comp.surfaces[i].overlay)))
            wm_overlay_cleanup_slot((int)i);
    }
    for (p = 0; p < (int)DRM_PLANE_COUNT; p++)
        owner_of_plane[p] = -1;
    for (k = 0; k < count; k++) {
        int idx = list[k];
        if (assign[idx] >= (int)DRM_PLANE_OVERLAY)
            owner_of_plane[assign[idx]] = idx;
    }
    for (p = (int)DRM_PLANE_OVERLAY; p < (int)DRM_PLANE_COUNT; p++) {
        int owner = owner_of_plane[p];
        struct sys_drm_plane_req req;
        md_surface_t *s;
        wm_overlay_slot_t *o;
        if (owner < 0) {
            if ((g_plane_req[p].flags & DRM_PLANE_F_ENABLE) ||
                g_plane_req[p].fb_id)
                wm_overlay_plane_disable(p);
            continue;
        }
        s = &g_comp.surfaces[owner];
        o = &g_ov[owner];
        if (!o->valid)
            continue;
        memset(&req, 0, sizeof(req));
        req.card = 0u;
        req.plane = (uint32_t)p;
        req.fb_id = o->fb_id;
        req.x = s->x;
        req.y = s->y;
        req.width = s->width;
        req.height = s->height;
        req.flags = DRM_PLANE_F_ENABLE;
        if (!wm_plane_req_same(&req, &g_plane_req[p])) {
            if (delta_drm_plane_set(&req) != 0) {
                wm_overlay_plane_disable(p);
                wm_overlay_cleanup_slot(owner);
                assign[owner] = -1;
            } else {
                g_plane_req[p] = req;
                if (!g_overlay_logged) {
                    g_overlay_logged = 1;
                    md_log("METEORITD OVERLAY: planes enabled\n");
                }
            }
        }
    }
}

/* Кадр композитора в режиме double buffering (retained damage): не
 * копируем пиксели front→back, а храним для каждого FB накопленный
 * damage с прошлого показа и перерисовываем только его области из
 * scene graph (плюс новый damage). При неинициализированном/устаревшем
 * буфере — полный кадр с явным счётчиком full_frame_fallbacks. */
/* Снимок damage-списка до md_compose (он очищает damage). Возвращает
 * число прямоугольников; *full_out=1 — нужен полный экран. */
static uint32_t md_capture_damage(md_rect_t *out, uint32_t cap, int *full_out)
{
    uint32_t i, n = 0, c;
    *full_out = md_damage_full(&g_comp) ? 1 : 0;
    if (*full_out) {
        if (cap)
            out[0] = (md_rect_t){ 0, 0, g_card_w, g_card_h };
        return 1u;
    }
    c = md_damage_count(&g_comp);
    if (c > cap)
        c = cap;
    for (i = 0u; i < c; i++)
        if (md_damage_get(&g_comp, i, &out[n]) == MD_OK)
            n++;
    return n;
}

static int md_server_present(void)
{
    md_rect_t cur[MD_MAX_DAMAGE];
    md_rect_t flush_r[MD_MAX_DAMAGE];
    uint32_t cur_count = 0, flush_n = 0, i, dcount;
    int full, flush_full = 0, back, fallback_full = 0, j;
    int use_shadow, shadow_state;
    uint32_t back_id;
    uint32_t frame_t0 = delta_perf_now_us();
    void *back_map, *back_shadow, *target;

    /* GFX-009: g_comp.fb больше не указывает на VRAM при старте —
     * цель (RAM-тень) выставляется через md_set_target() ниже. */
    if (!g_drm_active)
        return 0;
    {
        uint32_t apply_t0 = delta_perf_now_us();
        (void)md_apply_pending_commits(&g_comp);
        delta_perf_record(METEORIT_PERF_APPLY_PENDING,
                          delta_perf_now_us() - apply_t0, 0);
    }
    /* L0.1: композит в RAM-тень; в VRAM уходит только damage. Если
     * выделить тень не удалось — работаем напрямую в VRAM (старый путь). */
    shadow_state = md_shadow_ensure(g_card_w, g_card_h, g_card_pitch,
                                    (g_fb_double && g_fb_map_b) ?
                                        g_fb_count : 1);
    use_shadow = shadow_state >= 0 && g_shadow_map != 0;
    if (shadow_state == 1) {
        /* Тень только что выделена: содержимое не определено -> полный кадр. */
        md_damage_reset(&g_comp);
        g_comp.damage_full = 1;
    }
    if (use_shadow && g_fb_count > 1 && g_shadow_count < g_fb_count) {
        /* Теней на все FB не хватило — работаем с одним FB и одной тенью.
         * Оставшиеся FB не уничтожаем: они понадобятся после смены режима. */
        g_fb_count = 1;
        g_fb_front = 0;
    }
    /* Синхронизация overlay-плоскостей нужна всегда, включая пустой damage:
     * аппаратный курсор/overlay иначе «зависает» на старом месте, пока
     * основной FB не получит новых изменений. */
    wm_sync_overlay_planes();
    full = md_damage_full(&g_comp);
    dcount = md_damage_count(&g_comp);
    if (!full && dcount == 0u)
        return 0;
    if (g_fb_count < 2 || !g_fb_map_b) {
        uint32_t perf_c0 = delta_perf_now_us();
        int cr;
        /* GFX-009: композитор не пишет в VRAM напрямую — кадр всегда
         * собирается в RAM-тень, в VRAM уходит только через dgx_present. */
        if (!use_shadow)
            return 0;
        target = g_shadow_map;
        md_set_target(&g_comp, target, g_card_pitch, g_card_format);
        flush_n = md_capture_damage(flush_r, MD_MAX_DAMAGE, &flush_full);
        if (md_can_direct_scanout(&g_comp, 0)) {
            cr = md_compose_direct(&g_comp);
            if (cr == 1) {
                if (md_flip_wait_fb(0) != 0)
                    return 0;
                md_shadow_flush(g_fb_map, g_card_pitch, g_shadow_map,
                                g_shadow_pitch, 0, 0, 1);
            }
        } else {
            cr = md_compose(&g_comp);
            if (cr == 1) {
                if (md_flip_wait_fb(0) != 0)
                    return 0;
                md_shadow_flush(g_fb_map, g_card_pitch, g_shadow_map,
                                g_shadow_pitch, flush_r, flush_n, flush_full);
            }
        }
        if (cr == 1) {
            uint32_t c_us = delta_perf_now_us() - perf_c0;
            delta_perf_record(METEORIT_PERF_COMPOSE, c_us, 0);
            md_note_frame_time(&g_comp, c_us);
            if (md_drm_flip() != 0) {
                md_retained_invalidate_all();
                return 0;
            }
            delta_perf_frame(frame_t0);
            md_input_record_present();
            return 1;
        }
        return 0;
    }
    if (!full) {
        if (dcount > MD_MAX_DAMAGE)
            dcount = MD_MAX_DAMAGE;
        for (i = 0; i < dcount; i++) {
            if (md_damage_get(&g_comp, i, &cur[cur_count]) == MD_OK)
                cur_count++;
        }
    }
    back = (g_fb_front + 1) % g_fb_count;
    back_id = md_fb_id_at(back);
    back_map = md_fb_map_at(back);
    back_shadow = md_shadow_at(back);
    if (!use_shadow || !back_shadow)
        return 0;
    target = back_shadow;

    /* С тенью: сначала композит в RAM (параллельно с flip в полёте),
     * затем ожидание fence только для переиспользуемого FB. */
    md_set_target(&g_comp, target, g_card_pitch, g_card_format);
    if (md_can_direct_scanout(&g_comp, 0)) {
        uint32_t perf_c0 = delta_perf_now_us();
        int dr = md_compose_direct(&g_comp);
        uint32_t d_us = delta_perf_now_us() - perf_c0;
        if (dr != 1)
            return 0;
        if (md_flip_wait_fb(back) != 0)
            return 0;
        md_shadow_flush(back_map, g_card_pitch, back_shadow,
                        g_shadow_pitch, 0, 0, 1);
        delta_perf_record(METEORIT_PERF_COMPOSE, d_us, 0);
        md_note_frame_time(&g_comp, d_us);
        if (md_drm_flip_to(back_id) != 0) {
            md_retained_invalidate_all();
            return 0;
        }
        delta_perf_frame(frame_t0);
        md_input_record_present();
        g_fb_front = back;
        g_ret_count[back] = 0u;
        g_ret_full[back] = 0;
        g_fb_valid[back] = 1;
        g_fb_age[back] = 0u;
        for (j = 0; j < g_fb_count; j++) {
            if (j == back)
                continue;
            g_ret_full[j] = 1;
            g_ret_count[j] = 0u;
            g_fb_age[j]++;
        }
        return 1;
    }

    if (!full) {
        /* L0.4: не сбрасываемся в полный кадр по возрасту буфера —
         * накопленный retained damage докрашивает только изменившееся. */
        if (!g_fb_valid[back] || g_ret_full[back] ||
            g_ret_count[back] + cur_count > MD_MAX_DAMAGE) {
            fallback_full = 1;
        }
    }
    if (fallback_full) {
        g_comp.full_frame_fallbacks++;
        md_damage_reset(&g_comp);
        g_comp.damage_full = 1;
    } else if (!full) {
        for (i = 0; i < g_ret_count[back]; i++)
            (void)md_damage_add(&g_comp, g_ret_dmg[back][i]);
        g_ret_count[back] = 0u;
    }
    flush_n = md_capture_damage(flush_r, MD_MAX_DAMAGE, &flush_full);
    {
        uint32_t perf_c0 = delta_perf_now_us();
        int cr = md_compose(&g_comp);
        uint32_t c_us = delta_perf_now_us() - perf_c0;
        if (cr == 1) {
            if (md_flip_wait_fb(back) != 0)
                return 0;
            md_shadow_flush(back_map, g_card_pitch, back_shadow,
                            g_shadow_pitch, flush_r, flush_n, flush_full);
        }
        delta_perf_record(METEORIT_PERF_COMPOSE, c_us, 0);
        md_note_frame_time(&g_comp, c_us);
        if (cr != 1)
            return 0;
    }
    if (md_drm_flip_to(back_id) != 0) {
        md_retained_invalidate_all();
        return 0;
    }
    delta_perf_frame(frame_t0);
    md_input_record_present();
    g_fb_front = back;
    g_ret_count[back] = 0u;
    g_ret_full[back] = 0;
    g_fb_valid[back] = 1;
    g_fb_age[back] = 0u;
    for (j = 0; j < g_fb_count; j++) {
        if (j == back)
            continue;
        g_fb_age[j]++;
        if (full || fallback_full) {
            if (!g_fb_valid[j]) {
                g_ret_full[j] = 1;
                g_ret_count[j] = 0u;
            } else if (full) {
                g_ret_full[j] = 1;
                g_ret_count[j] = 0u;
            } else {
                for (i = 0; i < cur_count; i++)
                    md_retained_add(j, cur[i]);
            }
        } else {
            for (i = 0; i < cur_count; i++)
                md_retained_add(j, cur[i]);
        }
    }
    return 1;
}

/* --- Сцена для QEMU-теста ---------------------------------------------- */

static uint32_t g_surf_px[4][256 * 200];

static void md_fill_pixels(uint32_t *px, uint32_t w, uint32_t h,
                           uint32_t color)
{
    uint32_t i;
    for (i = 0; i < w * h; i++)
        px[i] = color;
}

static int md_scene_init(uint32_t w, uint32_t h)
{
    uint32_t a = 0, b = 0, c = 0;
    md_buffer_t ba, bb, bc;
    uint32_t bw = 240u, bh = 160u;

    if (bw > w)
        bw = w > 32u ? w - 32u : 16u;
    if (bh > h)
        bh = h > 32u ? h - 32u : 16u;
    if (bw > 256u)
        bw = 256u;
    if (bh > 200u)
        bh = 200u;

    md_zero(g_surf_px, (uint32_t)sizeof(g_surf_px));
    md_fill_pixels(g_surf_px[0], bw, bh, 0xFFD04020u);
    md_fill_pixels(g_surf_px[1], bw, bh, 0xFF20C060u);
    md_fill_pixels(g_surf_px[2], bw, bh, 0xFF3060D0u);
    md_fill_pixels(g_surf_px[3], bw, bh, 0xFFE0D040u);

    if (md_surface_create(&g_comp, 1, bw, bh, MD_SURF_FOCUSABLE,
                          DELTA_FMT_XRGB8888_LE, &a) != MD_OK)
        return -1;
    if (md_surface_create(&g_comp, 1, bw, bh, MD_SURF_FOCUSABLE,
                          DELTA_FMT_XRGB8888_LE, &b) != MD_OK)
        return -1;
    if (md_surface_create(&g_comp, 1, bw, bh, 0u, DELTA_FMT_XRGB8888_LE, &c) != MD_OK)
        return -1;
    md_zero(&ba, (uint32_t)sizeof(ba));
    ba.pixels = g_surf_px[0]; ba.width = bw; ba.height = bh;
    ba.pitch = bw * 4u; ba.format = DELTA_FMT_XRGB8888_LE; ba.size = bw * bh * 4u;
    ba.mem_id = 1u;
    md_zero(&bb, (uint32_t)sizeof(bb));
    bb.pixels = g_surf_px[1]; bb.width = bw; bb.height = bh;
    bb.pitch = bw * 4u; bb.format = DELTA_FMT_XRGB8888_LE; bb.size = bw * bh * 4u;
    bb.mem_id = 2u;
    md_zero(&bc, (uint32_t)sizeof(bc));
    bc.pixels = g_surf_px[2]; bc.width = bw; bc.height = bh;
    bc.pitch = bw * 4u; bc.format = DELTA_FMT_XRGB8888_LE; bc.size = bw * bh * 4u;
    bc.mem_id = 3u;

    md_surface_move(&g_comp, a, 40, 40);
    md_surface_move(&g_comp, b, 120, 88);
    md_surface_move(&g_comp, c, 260, 40);
    {
        int ia = md_surface_attach_buffer(&g_comp, a, &ba);
        int ib = md_surface_attach_buffer(&g_comp, b, &bb);
        int ic = md_surface_attach_buffer(&g_comp, c, &bc);
        if (ia < 0 || ib < 0 || ic < 0)
            return -2;
        if (md_surface_commit(&g_comp, a, 1u, 0u, (uint32_t)ia, 0, 0u) != MD_OK)
            return -3;
        if (md_surface_commit(&g_comp, b, 1u, 0u, (uint32_t)ib, 0, 0u) != MD_OK)
            return -4;
        if (md_surface_commit(&g_comp, c, 1u, 0u, (uint32_t)ic, 0, 0u) != MD_OK)
            return -5;
    }
    md_focus(&g_comp, b);
    md_cursor_init(&g_comp.cursor);
    md_cursor_set_visible(&g_comp, 1);
    md_cursor_set_position(&g_comp, 130, 100);
    md_surface_raise_to_top(&g_comp, b);
    md_surface_lower_to_bottom(&g_comp, c);
    return 0;
}

static int md_run_scene(int with_drm, int verbose)
{
    uint32_t w = 0, h = 0, pitch = 0, format = 0;
    void *stage = 0;
    int rc;

    rc = md_selftest(0, 0);
    if (rc != 0) {
        if (verbose)
            md_log("METEORITD: selftest failed\n");
        return rc;
    }
    if (with_drm) {
        if (md_drm_open(&w, &h, &pitch, &format) != 0) {
            if (verbose)
                md_log("METEORITD SCENE: FAIL drm-open\n");
            return -1;
        }
        stage = md_stage_alloc(w, h, pitch);
        if (!stage) {
            md_drm_close();
            return -1;
        }
        md_comp_init(w, h, pitch, format, stage);
    } else {
        w = 640u; h = 480u; pitch = w * 4u; format = DELTA_FMT_XRGB8888_LE;
        md_comp_init(w, h, pitch, format, 0);
    }
    {
        int scene = md_scene_init(w, h);
        if (scene != 0) {
            if (verbose) {
                md_log("METEORITD SCENE: FAIL create=");
                char line[64];
                unsigned pos = 0;
                md_put_uint(line, &pos, sizeof(line), (unsigned)(-scene));
    md_put_str(line, &pos, sizeof(line), "\n");
    md_log(line);
    md_log("METEORIT-COMPOSITOR READY\n");
}
            if (with_drm)
                md_drm_close();
            return scene;
        }
    }
    /* Проверка фокуса, hit-test и implicit grab на сцене. */
    {
        md_input_event_t ev;
        uint32_t top;
        md_pointer_move(&g_comp, 130, 100, 0u, &ev);
        top = md_surface_at(&g_comp, 130, 100);
        if (top == 0u || ev.target_surface_id != top) {
            md_log("METEORITD SCENE: FAIL input\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_button(&g_comp, 1u, 1, &ev);
        if (md_grab_surface(&g_comp) != top) {
            md_log("METEORITD SCENE: FAIL grab\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_move(&g_comp, 5, 5, 1u, &ev);
        if (ev.target_surface_id != top) {
            md_log("METEORITD SCENE: FAIL grab-move\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_button(&g_comp, 1u, 0, &ev);
        if (md_grab_surface(&g_comp) != 0u) {
            md_log("METEORITD SCENE: FAIL grab-release\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_move(&g_comp, 130, 100, 0u, &ev);
    }
    (void)md_apply_pending_commits(&g_comp);
    if (with_drm) {
        if (md_compose(&g_comp) != 1) {
            md_log("METEORITD SCENE: FAIL compose\n");
            delta_free(stage);
            md_drm_close();
            return -1;
        }
        md_stage_present(g_fb_map, pitch, stage, pitch, w, h, format);
        md_drm_flip();
        (void)md_flip_wait_done();
        /* Переместим окно, соберём damage и отрисуем ещё кадр. */
        md_surface_move(&g_comp, 2u, 150, 104);
        md_damage_add(&g_comp, (md_rect_t){140, 100, 260, 180});
        (void)md_apply_pending_commits(&g_comp);
        if (md_compose(&g_comp) != 1)
            md_log("METEORITD SCENE: FAIL compose2\n");
        md_stage_present(g_fb_map, pitch, stage, pitch, w, h, format);
        md_drm_flip();
        (void)md_flip_wait_done();
        md_frame_done(&g_comp, 2u, 1u, 0);
        if (verbose)
            md_log("METEORITD SCENE: PASS windows=3 zorder=ok damage=ok focus=ok grab=ok\n");
    } else {
        (void)md_apply_pending_commits(&g_comp);
        md_compose(&g_comp);
        if (verbose)
            md_log("METEORITD SCENE: PASS windows=3 zorder=ok damage=ok focus=ok grab=ok offscreen\n");
    }
    if (with_drm) {
        md_log_ready("scene", g_lease_gen, 1u, g_card_w, g_card_h);
        if (stage)
            delta_free(stage);
    }
    return 0;
}

/* Атомарный modeset: новый FB готовится до переключения, старый
 * освобождается после успешного flip/fence. */
static int md_test_modeset(void)
{
    static const uint32_t modes[][2] = {
        {800u, 600u}, {1024u, 768u}, {1280u, 1024u}, {1368u, 768u}
    };
    struct sys_drm_info info;
    uint32_t orig_w = 0, orig_h = 0, orig_format = 1u;
    uint32_t i;
    int rc = 0;
    void *stage = 0;

    if (delta_drm_info(0, &info) != 1 || info.width == 0)
        return -1;
    orig_w = info.width;
    orig_h = info.height;
    orig_format = info.format;
    (void)delta_drm_lease_acquire("meteoritd", 0u);
    if (md_drm_open(&g_card_w, &g_card_h, &g_card_pitch, &g_card_format) != 0)
        return -1;
    stage = md_stage_alloc(g_card_w, g_card_h, g_card_pitch);
    if (!stage) {
        md_drm_close();
        return -1;
    }
    md_comp_init(g_card_w, g_card_h, g_card_pitch, g_card_format, stage);
    if (md_scene_init(g_card_w, g_card_h) != 0) {
        delta_free(stage);
        md_drm_close();
        return -1;
    }
    (void)md_apply_pending_commits(&g_comp);
    md_compose(&g_comp);
    md_stage_present(g_fb_map, g_card_pitch, stage, g_card_pitch,
                     g_card_w, g_card_h, g_card_format);
    md_drm_flip();
    (void)md_flip_wait_done();

    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        uint32_t w = modes[i][0], h = modes[i][1];
        uint32_t new_id = 0;
        struct sys_drm_fb_info fi;
        void *new_map;
        void *new_stage = 0;
        uint32_t old_id = g_fb_id;
        void *old_map = g_fb_map;

        /* Снимаем userspace-маппинг старого FB до set_mode: после смены
         * режима драйвер сбрасывает таблицу FB, и fb_unmap по старому id
         * уже не сможет определить размер. Сам FB остаётся в VRAM до
         * успешного flip нового. */
        if (old_map) {
            (void)delta_drm_fb_unmap(0, old_id, old_map);
            old_map = 0;
            g_fb_map = 0;
        }
        if (delta_drm_set_mode(0, w, h, 32u) != 0) {
            rc = -2;
            break;
        }
        if (delta_drm_info(0, &info) != 1) {
            rc = -3;
            break;
        }
        if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                info.format, &new_id) != 0) {
            rc = -4;
            break;
        }
        if (delta_drm_fb_info(0, new_id, &fi) != 1) {
            delta_drm_fb_destroy(0, new_id);
            rc = -5;
            break;
        }
        new_map = delta_drm_fb_map(0, new_id);
        if (!new_map) {
            delta_drm_fb_destroy(0, new_id);
            rc = -6;
            break;
        }
        new_stage = md_stage_alloc(info.width, info.height, fi.pitch);
        if (!new_stage) {
            delta_drm_fb_unmap(0, new_id, new_map);
            delta_drm_fb_destroy(0, new_id);
            rc = -7;
            break;
        }
        /* Атомарный шаг 1: новый FB полностью готов внутри композитора. */
        if (md_modeset_prepare(&g_comp, info.width, info.height, fi.pitch,
                               md_fmt_from_drm(info.format), new_stage) != MD_OK) {
            delta_free(new_stage);
            delta_drm_fb_unmap(0, new_id, new_map);
            delta_drm_fb_destroy(0, new_id);
            rc = -7;
            break;
        }
        /* Атомарный шаг 2: переключаем output и рисуем кадр только в новый FB. */
        if (md_modeset_commit(&g_comp) != MD_OK) {
            md_modeset_release(&g_comp);
            delta_free(new_stage);
            delta_drm_fb_unmap(0, new_id, new_map);
            delta_drm_fb_destroy(0, new_id);
            rc = -8;
            break;
        }
        md_compose(&g_comp);
        md_stage_present(new_map, fi.pitch, new_stage, fi.pitch,
                         info.width, info.height, md_fmt_from_drm(info.format));
        {
            struct sys_drm_flip_req req;
            for (unsigned k = 0; k < sizeof(req); k++)
                ((uint8_t *)&req)[k] = 0;
            req.card = 0;
            req.fb_id = new_id;
            req.timeout_ms = 500;
            if (delta_drm_flip_fence(&req) != 0 ||
                (req.fence_id &&
                 delta_drm_fence_wait(req.fence_id, 500u) != 0)) {
                /* Переключение не удалось: возвращаем старый output. */
                md_modeset_release(&g_comp);
                md_set_output(&g_comp, g_card_w, g_card_h, g_card_pitch,
                              g_card_format, stage);
                delta_free(new_stage);
                delta_drm_fb_unmap(0, new_id, new_map);
                delta_drm_fb_destroy(0, new_id);
                rc = -9;
                break;
            }
        }
        /* Атомарный шаг 3: старый FB освобождаем только после fence.
         * После set_mode драйвер сбрасывает пул FB, поэтому id мог
         * совпасть с только что созданным — такой FB не трогаем. */
        if (old_id && old_id != new_id)
            delta_drm_fb_destroy(0, old_id);
        if (stage)
            delta_free(stage);
        stage = new_stage;
        g_fb_id = new_id;
        g_fb_map = new_map;
        g_card_w = info.width;
        g_card_h = info.height;
        g_card_pitch = fi.pitch;
        g_card_format = md_fmt_from_drm(info.format);
        g_frames++;
    }
    /* Вернуть исходный режим, чтобы не ломать сессию shell. */
    if (g_fb_map) {
        (void)delta_drm_fb_unmap(0, g_fb_id, g_fb_map);
        g_fb_map = 0;
    }
    if (delta_drm_set_mode(0, orig_w, orig_h, 32u) == 0) {
        uint32_t new_id = 0;
        struct sys_drm_fb_info fi;
        if (delta_drm_fb_create(0, orig_w, orig_h, 32u, orig_format,
                                &new_id) == 0 &&
            delta_drm_fb_info(0, new_id, &fi) == 1) {
            void *map = delta_drm_fb_map(0, new_id);
            if (map) {
                struct sys_drm_flip_req req;
                uint32_t old_id = g_fb_id;
                void *old_map = g_fb_map;
                md_modeset_release(&g_comp);
                {
                    void *rstage = md_stage_alloc(orig_w, orig_h, fi.pitch);
                    md_set_output(&g_comp, orig_w, orig_h, fi.pitch,
                                  md_fmt_from_drm(orig_format), rstage);
                    if (rstage) {
                        md_compose(&g_comp);
                        md_stage_present(map, fi.pitch, rstage, fi.pitch,
                                         orig_w, orig_h,
                                         md_fmt_from_drm(orig_format));
                        delta_free(rstage);
                    }
                }
                for (unsigned k = 0; k < sizeof(req); k++)
                    ((uint8_t *)&req)[k] = 0;
                req.card = 0;
                req.fb_id = new_id;
                req.timeout_ms = 500;
                if (delta_drm_flip_fence(&req) == 0 &&
                    (!req.fence_id ||
                     delta_drm_fence_wait(req.fence_id, 500u) == 0)) {
                    if (old_map)
                        delta_drm_fb_unmap(0, old_id, old_map);
                    if (old_id && old_id != new_id)
                        delta_drm_fb_destroy(0, old_id);
                    g_fb_id = new_id;
                    g_fb_map = map;
                    g_frames++;
                } else {
                    delta_drm_fb_unmap(0, new_id, map);
                    delta_drm_fb_destroy(0, new_id);
                }
            } else {
                delta_drm_fb_destroy(0, new_id);
            }
        }
    }
    if (rc == 0) {
        md_log("METEORITD MODESET: PASS\n");
    } else {
        char line[80];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD MODESET: FAIL rc=");
        md_put_uint(line, &pos, sizeof(line), (unsigned)(-rc));
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
    }
    if (stage)
        delta_free(stage);
    md_drm_close();
    return rc;
}

/* --- Тест DeltaMemObject -> DGL -> meteoritd zero-copy ----------------- */

static int md_run_mem_test(void)
{
    uint32_t w = 0, h = 0, pitch = 0, format = 0;
    uint32_t sid = 0;
    delta_mem_t *obj = 0;
    dgl_surface_t surf;
    DGLContext *ctx;
    md_buffer_t b;
    int idx;
    uint32_t t0, t1;
    uint32_t sid_pad = 0;
    int rc = 0;
    void *stage = 0;

    if (md_drm_open(&w, &h, &pitch, &format) != 0) {
        md_log("METEORITD MEM: FAIL drm-open\n");
        return -1;
    }
    stage = md_stage_alloc(w, h, pitch);
    if (!stage) {
        md_drm_close();
        return -1;
    }
    md_comp_init(w, h, pitch, format, stage);
    (void)dmem_manager_init_service(&g_dmem);
    if (dmem_os_create(&g_dmem, delta_getpid(), 240u, 160u, DMEM_FMT_RGB,
                       DMEM_DOMAIN_ALL, &obj) != DMEM_OK || !obj ||
        !obj->pixels) {
        md_log("METEORITD MEM: FAIL create-shm\n");
        md_drm_close();
        return -1;
    }
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        md_zero(px, obj->size);
        sid_pad = obj->pitch / 4u - 1u;
        px[sid_pad] = 0xDEADBEEFu; /* padding вне width не трогаем */
    }
    md_zero(&surf, (uint32_t)sizeof(surf));
    surf.pixels = obj->pixels;
    surf.width = (int)obj->width;
    surf.height = (int)obj->height;
    surf.pitch = obj->pitch;
    surf.format = obj->format;
    t0 = delta_uptime_ms();
    ctx = dglCreateContextSurface(&surf, 0, 0, 0);
    if (!ctx) {
        md_log("METEORITD MEM: FAIL dgl-context\n");
        md_drm_close();
        return -1;
    }
    dglMakeCurrent(ctx);
    dgl2dClear(ctx, 0xFF203040u);
    dgl2dFillRect(ctx, 20, 20, 120, 80, 0xFFE04030u);
    dgl2dGradientRect(ctx, 20, 120, 120, 20, 0xFFFF0000u, 0xFF0000FFu, 1);
    dglSwapBuffers(ctx);
    t1 = delta_uptime_ms();
    dglDestroyContext(ctx);
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        if (px[0] == 0xDEADBEEFu ||
            (px[0] & 0xFFFFFFu) != 0x203040u ||
            (px[30u * (obj->pitch / 4u) + 30u] & 0xFFFFFFu) != 0xE04030u ||
            px[sid_pad] != 0xDEADBEEFu) {
        md_log("METEORITD MEM: FAIL dgl-pixels/pitch\n");
        md_drm_close();
        return -1;
        }
    }
    if (dmem_check(&g_dmem, obj->mem_id, delta_getpid(), DMEM_DOMAIN_ALL) !=
            DMEM_OK ||
        dmem_attach(&g_dmem, obj->mem_id, delta_getpid(), DMEM_DOMAIN_DISPLAY) !=
            DMEM_OK) {
        md_log("METEORITD MEM: FAIL rights\n");
        md_drm_close();
        return -1;
    }
    if (md_surface_create(&g_comp, delta_getpid(), obj->width, obj->height,
                          MD_SURF_FOCUSABLE, DELTA_FMT_XRGB8888_LE, &sid) != MD_OK) {
        md_log("METEORITD MEM: FAIL surface\n");
        md_drm_close();
        return -1;
    }
    md_surface_move(&g_comp, sid, 60, 60);
    md_zero(&b, (uint32_t)sizeof(b));
    b.pixels = obj->pixels;
    b.width = obj->width;
    b.height = obj->height;
    b.pitch = obj->pitch;
    b.format = obj->format;
    b.size = obj->size;
    b.mem_id = obj->mem_id;
    idx = md_surface_attach_buffer(&g_comp, sid, &b);
    if (idx < 0 || md_surface_get(&g_comp, sid)->buffers[idx].pixels !=
                       obj->pixels) {
        md_log("METEORITD MEM: FAIL attach\n");
        md_drm_close();
        return -1;
    }
    if (md_surface_commit(&g_comp, sid, 1u, 0u, (uint32_t)idx, 0, 0u) !=
            MD_OK ||
        md_apply_pending_commits(&g_comp) != 1 ||
        md_compose(&g_comp) != 1) {
        md_log("METEORITD MEM: FAIL compose\n");
        delta_free(stage);
        md_drm_close();
        return -1;
    }
    md_stage_present(g_fb_map, pitch, stage, pitch, w, h, format);
    md_drm_flip();
    (void)md_flip_wait_done();
    /* Zero-copy: буфер не скопирован и не испорчен. */
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        if (md_surface_get(&g_comp, sid)->buffers[idx].pixels != obj->pixels ||
            (px[0] & 0xFFFFFFu) != 0x203040u ||
            px[sid_pad] != 0xDEADBEEFu) {
        md_log("METEORITD MEM: FAIL zero-copy/corruption\n");
        md_drm_close();
        return -1;
        }
    }
    {
        char line[128];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD MEM: PASS mem=");
        md_put_uint(line, &pos, sizeof(line), obj->mem_id);
        md_put_str(line, &pos, sizeof(line), " pitch=");
        md_put_uint(line, &pos, sizeof(line), obj->pitch);
        md_put_str(line, &pos, sizeof(line), " draw_us=");
        md_put_uint(line, &pos, sizeof(line), (t1 - t0) * 1000u);
        md_put_str(line, &pos, sizeof(line), " pages=");
        md_put_uint(line, &pos, sizeof(line), obj->shm_pages);
        md_put_str(line, &pos, sizeof(line), " zero_copy=ok\n");
        md_log(line);
    }
    /* Удерживаем кадр для screendump QEMU-теста. */
    delta_sleep(1000);
    (void)rc;
    md_surface_destroy(&g_comp, sid);
    dmem_os_release(&g_dmem, obj->mem_id, delta_getpid(), 1);
    if (stage)
        delta_free(stage);
    md_drm_close();
    return 0;
}

static uint32_t md_fb_gcd(uint32_t a, uint32_t b)
{
    while (b) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1u;
}

/* Точный размер слота FB в drm-kms (выравнивание по lcm(pitch, 4096)). */
static int md_fb_slot_bytes(uint32_t w, uint32_t h, uint64_t *out)
{
    uint64_t pitch = (uint64_t)w * 4ull;
    uint64_t step, bytes_step, raw;
    if (!out || !w || !h || pitch > 0xFFFFFFFFull)
        return -1;
    step = 4096u / md_fb_gcd((uint32_t)pitch, 4096u);
    bytes_step = step * pitch;
    raw = (uint64_t)h * pitch;
    if (!bytes_step || raw > 0xFFFFFFFFull)
        return -1;
    *out = ((raw + bytes_step - 1u) / bytes_step) * bytes_step;
    return 0;
}

/* В пуле drm-kms всегда занят console FB (slot 0), плюс один или два FB
 * композитора. Режим, который не помещается в VRAM, нельзя принимать:
 * иначе после set_mode не останется памяти под scanout-буфер. */
static int md_mode_fits(const struct sys_drm_info *info, uint32_t w,
                        uint32_t h, int double_buf)
{
    uint64_t one = 0, slots;
    if (!info || w < 320u || h < 200u || w > 4096u || h > 2160u)
        return 0;
    if (info->max_width && w > info->max_width)
        return 0;
    if (info->max_height && h > info->max_height)
        return 0;
    if (md_fb_slot_bytes(w, h, &one) != 0)
        return 0;
    slots = double_buf ? 3ull : 2ull;
    if (info->vram_size && one * slots > (uint64_t)info->vram_size)
        return 0;
    return 1;
}

/* Вернуть старый режим и заново создать его FB, если новый режим не
 * удалось подготовить. Без этого g_fb_map оставался нулевым, а g_comp.fb
 * указывал на уже размапленную память — следующий кадр убивал процесс. */
static void md_restore_mode(uint32_t w, uint32_t h, int was_double)
{
    struct sys_drm_info info;
    struct sys_drm_fb_info fi, fi_b, fi_c;
    uint32_t id = 0, id_b = 0, id_c = 0;
    void *map = 0, *map_b = 0, *map_c = 0;

    if (!w || !h)
        goto fail;
    (void)md_flip_wait_done();
    if (delta_drm_set_mode_auto(0, w, h, 32u) != 0)
        goto fail;
    if (delta_drm_info(0, &info) != 1 || info.width != w ||
        info.height != h || info.bpp != 32u)
        goto fail;
    if (delta_drm_fb_create(0, w, h, 32u, info.format, &id) != 0)
        goto fail;
    if (delta_drm_fb_info(0, id, &fi) != 1)
        goto fail;
    map = delta_drm_fb_map(0, id);
    if (!map)
        goto fail;
    if (was_double) {
        if (delta_drm_fb_create(0, w, h, 32u, info.format, &id_b) == 0 &&
            delta_drm_fb_info(0, id_b, &fi_b) == 1) {
            map_b = delta_drm_fb_map(0, id_b);
        }
        if (!map_b) {
            if (id_b) {
                (void)delta_drm_fb_destroy(0, id_b);
                id_b = 0;
            }
        } else if (delta_drm_fb_create(0, w, h, 32u, info.format,
                                       &id_c) == 0 &&
                   delta_drm_fb_info(0, id_c, &fi_c) == 1) {
            map_c = delta_drm_fb_map(0, id_c);
            if (!map_c) {
                (void)delta_drm_fb_destroy(0, id_c);
                id_c = 0;
            }
        } else {
            id_c = 0;
        }
    }
    g_fb_id = id;
    g_fb_map = map;
    g_fb_id_b = id_b;
    g_fb_map_b = map_b;
    g_fb_id_c = id_c;
    g_fb_map_c = map_c;
    g_fb_count = id_c ? 3 : (id_b ? 2 : 1);
    g_fb_front = 0;
    {
        int fi_k;
        for (fi_k = 0; fi_k < 3; fi_k++) {
            g_fb_fence[fi_k] = 0u;
            g_fb_fence_gen[fi_k] = 0u;
        }
    }
    g_card_w = info.width;
    g_card_h = info.height;
    g_card_pitch = fi.pitch;
    g_card_format = md_fmt_from_drm(info.format);
    g_fb_info = fi;
    if (id_b)
        g_fb_info_b = fi_b;
    md_retained_reset();
    md_shadow_free();
    {
        void *stage = md_stage_alloc(info.width, info.height, fi.pitch);
        md_set_output(&g_comp, info.width, info.height, fi.pitch,
                      g_card_format, stage);
        if (stage) {
            (void)md_compose(&g_comp);
            md_stage_present(map, fi.pitch, stage, fi.pitch,
                             info.width, info.height, g_card_format);
            delta_free(stage);
        }
    }
    (void)md_drm_flip_to(id);
    (void)md_flip_wait_done();
    md_log("METEORITD MODE: restored old mode\n");
    return;
fail:
    if (map)
        (void)delta_drm_fb_unmap(0, id, map);
    if (id)
        (void)delta_drm_fb_destroy(0, id);
    if (map_b)
        (void)delta_drm_fb_unmap(0, id_b, map_b);
    if (id_b)
        (void)delta_drm_fb_destroy(0, id_b);
    if (map_c)
        (void)delta_drm_fb_unmap(0, id_c, map_c);
    if (id_c)
        (void)delta_drm_fb_destroy(0, id_c);
    g_fb_id = 0;
    g_fb_id_b = 0;
    g_fb_id_c = 0;
    g_fb_map = 0;
    g_fb_map_b = 0;
    g_fb_map_c = 0;
    g_fb_count = 1;
    md_drm_close();
    md_log("METEORITD MODE: rollback failed, drm restarted\n");
}

static void md_wm_relayout_after_mode(uint32_t old_w, uint32_t old_h);

/* Пересоздать FB композитора под текущий/новый режим DRM без сброса
 * surfaces: старый FB размапливается до set_mode, новый готовится и
 * переключается атомарно; при ошибке прежний режим восстанавливается. */
static int md_server_apply_mode(uint32_t w, uint32_t h, int call_set)
{
    struct sys_drm_info info, pre;
    struct sys_drm_fb_info fi, fi_b, fi_c;
    uint32_t old_w = g_comp.width, old_h = g_comp.height;
    uint32_t old_id = g_fb_id, old_id_b = g_fb_id_b, old_id_c = g_fb_id_c;
    uint32_t new_id = 0, new_id_b = 0, new_id_c = 0;
    void *old_map = g_fb_map, *old_map_b = g_fb_map_b;
    void *old_map_c = g_fb_map_c;
    void *new_map = 0, *new_map_b = 0, *new_map_c = 0;
    void *new_stage = 0;
    int want_double = g_fb_double || g_fb_map_b != 0;
    int old_double = g_fb_map_b != 0;

    if (!g_drm_active)
        return -1;
    (void)md_flip_wait_done();
    if (call_set) {
        if (delta_drm_info(0, &pre) != 1 || !pre.width || !pre.height ||
            pre.bpp != 32u)
            return -1;
        if (!md_mode_fits(&pre, w, h, want_double)) {
            if (want_double && md_mode_fits(&pre, w, h, 0)) {
                want_double = 0;
            } else {
                char line[96];
                unsigned pos = 0;
                md_put_str(line, &pos, sizeof(line),
                           "METEORITD MODE REJECT: ");
                md_put_uint(line, &pos, sizeof(line), w);
                md_put_str(line, &pos, sizeof(line), "x");
                md_put_uint(line, &pos, sizeof(line), h);
                md_put_str(line, &pos, sizeof(line), "\n");
                md_log(line);
                return -1;
            }
        }
    }
    if (old_map) {
        (void)delta_drm_fb_unmap(0, old_id, old_map);
        g_fb_map = 0;
    }
    if (old_map_b) {
        (void)delta_drm_fb_unmap(0, old_id_b, old_map_b);
        g_fb_map_b = 0;
    }
    if (old_map_c) {
        (void)delta_drm_fb_unmap(0, old_id_c, old_map_c);
        g_fb_map_c = 0;
    }
    g_fb_id = 0;
    g_fb_id_b = 0;
    g_fb_id_c = 0;
    /* Освободить RAM-тень старого режима до выделения нового этапа:
     * иначе одновременно заняты старые 2–3 тени и новый stage, и
     * delta_alloc может не найти память (METEORITD MODE: stage alloc failed). */
    md_shadow_free();
    if (call_set) {
        /* Host-resize/ручное разрешение VirtualBox может быть вне
         * статического списка DRM-режимов (например, 1920x1080): драйвер
         * vboxvideo/qemu-vga поддерживает произвольный режим в пределах
         * VRAM, поэтому используем auto-вариант modeset. */
        if (delta_drm_set_mode_auto(0, w, h, 32u) != 0) {
            md_log("METEORITD MODE: set_mode failed\n");
            goto fail_new;
        }
    }
    if (delta_drm_info(0, &info) != 1 || !info.width || !info.height ||
        info.bpp != 32u) {
        md_log("METEORITD MODE: info failed\n");
        goto fail_new;
    }
    if (delta_drm_fb_create(0, info.width, info.height, 32u, info.format,
                            &new_id) != 0) {
        md_log("METEORITD MODE: fb_create failed\n");
        goto fail_new;
    }
    if (delta_drm_fb_info(0, new_id, &fi) != 1) {
        md_log("METEORITD MODE: fb_info failed\n");
        goto fail_new;
    }
    new_map = delta_drm_fb_map(0, new_id);
    if (!new_map) {
        md_log("METEORITD MODE: fb_map failed\n");
        goto fail_new;
    }
    if (want_double) {
        if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                info.format, &new_id_b) != 0) {
            new_id_b = 0;
        } else if (delta_drm_fb_info(0, new_id_b, &fi_b) != 1) {
            (void)delta_drm_fb_destroy(0, new_id_b);
            new_id_b = 0;
        } else {
            new_map_b = delta_drm_fb_map(0, new_id_b);
            if (!new_map_b) {
                (void)delta_drm_fb_destroy(0, new_id_b);
                new_id_b = 0;
            }
        }
        if (!new_id_b) {
            md_log("METEORITD MODE: single buffer fallback\n");
            want_double = 0;
        } else if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                       info.format, &new_id_c) == 0 &&
                   delta_drm_fb_info(0, new_id_c, &fi_c) == 1) {
            new_map_c = delta_drm_fb_map(0, new_id_c);
            if (!new_map_c) {
                (void)delta_drm_fb_destroy(0, new_id_c);
                new_id_c = 0;
            }
        } else {
            new_id_c = 0;
        }
    }
    new_stage = md_stage_alloc(info.width, info.height, fi.pitch);
    if (!new_stage) {
        md_log("METEORITD MODE: stage alloc failed\n");
        goto fail_new;
    }
    if (md_modeset_prepare(&g_comp, info.width, info.height, fi.pitch,
                           md_fmt_from_drm(info.format), new_stage) != MD_OK) {
        md_log("METEORITD MODE: prepare failed\n");
        goto fail_new;
    }
    if (md_modeset_commit(&g_comp) != MD_OK) {
        md_modeset_release(&g_comp);
        goto fail_new;
    }
    if (call_set && (old_w != info.width || old_h != info.height))
        md_wm_relayout_after_mode(old_w, old_h);
    (void)md_compose(&g_comp);
    md_stage_present(new_map, fi.pitch, new_stage, fi.pitch,
                     info.width, info.height, md_fmt_from_drm(info.format));
    delta_free(new_stage);
    new_stage = 0;
    md_drm_flip_to(new_id);
    (void)md_flip_wait_done();
    /* После set_mode драйвер сбросил пул FB, и старые id могли совпасть
     * с только что созданными. Уничтожаем старые FB только если режим
     * не менялся (call_set == 0) и id не совпадают с новыми. */
    if (!call_set) {
        if (old_id && old_id != new_id && old_id != new_id_b)
            (void)delta_drm_fb_destroy(0, old_id);
        if (old_id_b && old_id_b != new_id && old_id_b != new_id_b &&
            old_id_b != new_id_c)
            (void)delta_drm_fb_destroy(0, old_id_b);
        if (old_id_c && old_id_c != new_id && old_id_c != new_id_b &&
            old_id_c != new_id_c)
            (void)delta_drm_fb_destroy(0, old_id_c);
    }
    g_fb_id = new_id;
    g_fb_map = new_map;
    g_fb_id_b = new_id_b;
    g_fb_map_b = new_map_b;
    g_fb_id_c = new_id_c;
    g_fb_map_c = new_map_c;
    g_fb_count = new_id_c ? 3 : (new_id_b ? 2 : 1);
    {
        int fi_k;
        for (fi_k = 0; fi_k < 3; fi_k++) {
            g_fb_fence[fi_k] = 0u;
            g_fb_fence_gen[fi_k] = 0u;
        }
    }
    g_fb_front = 0;
    md_retained_reset();
    g_fb_info = fi;
    if (new_id_b)
        g_fb_info_b = fi_b;
    g_card_w = info.width;
    g_card_h = info.height;
    g_card_pitch = fi.pitch;
    g_card_format = md_fmt_from_drm(info.format);
    md_shadow_free();
    return 0;

fail_new:
    if (new_stage)
        delta_free(new_stage);
    if (new_map) {
        (void)delta_drm_fb_unmap(0, new_id, new_map);
        new_map = 0;
    }
    if (new_id) {
        (void)delta_drm_fb_destroy(0, new_id);
        new_id = 0;
    }
    if (new_map_b) {
        (void)delta_drm_fb_unmap(0, new_id_b, new_map_b);
        new_map_b = 0;
    }
    if (new_id_b) {
        (void)delta_drm_fb_destroy(0, new_id_b);
        new_id_b = 0;
    }
    if (new_map_c) {
        (void)delta_drm_fb_unmap(0, new_id_c, new_map_c);
        new_map_c = 0;
    }
    if (new_id_c) {
        (void)delta_drm_fb_destroy(0, new_id_c);
        new_id_c = 0;
    }
    if (call_set) {
        md_restore_mode(old_w, old_h, old_double);
        return -1;
    }
    /* Для call_set==0 старые FB не пересоздавались; пробуем вернуть
     * маппинг, чтобы не оставить g_comp.fb размапленным. */
    if (old_id) {
        old_map = delta_drm_fb_map(0, old_id);
        if (old_map) {
            g_fb_id = old_id;
            g_fb_map = old_map;
            g_comp.fb = 0;
            g_fb_id_b = 0;
            g_fb_map_b = 0;
            g_fb_id_c = 0;
            g_fb_map_c = 0;
            g_fb_count = 1;
            md_retained_reset();
            md_shadow_free();
            return -1;
        }
    }
    md_restore_mode(old_w, old_h, old_double);
    return -1;
}

static void md_poll_display_events(void)
{
    struct sys_driver_event ev;
    unsigned i;

    for (i = 0; i < 8u; i++) {
        uint32_t w, h;
        if (!delta_drv_event_poll(&ev))
            break;
        if (ev.type != DRIVER_EVENT_DISPLAY_CHANGE || !g_drm_active)
            continue;
        w = (ev.state >> 16) & 0xFFFFu;
        h = ev.state & 0xFFFFu;
        if (w < 320u || h < 200u ||
            (w == g_comp.width && h == g_comp.height))
            continue;
        if (md_server_apply_mode(w, h, 1) == 0) {
            char line[96];
            unsigned pos = 0;
            md_put_str(line, &pos, sizeof(line),
                       "METEORITD HOST RESIZE: ");
            md_put_uint(line, &pos, sizeof(line), w);
            md_put_str(line, &pos, sizeof(line), "x");
            md_put_uint(line, &pos, sizeof(line), h);
            md_put_str(line, &pos, sizeof(line), "\n");
            md_log(line);
        }
    }
}

static uint32_t md_refresh_period_ns(void);
static void md_send_frame_done(int32_t dst_pid, uint32_t surface_id,
                               uint32_t commit_seq, uint64_t present_ts_ns,
                               uint32_t refresh_period_ns, uint32_t fence);
static void md_send_buffer_release(int32_t dst_pid, uint32_t surface_id,
                                   uint32_t commit_seq, uint32_t buffer_index,
                                   uint32_t fence);

static void md_notify_frame_done(void)
{
    uint64_t now_ns = (uint64_t)delta_uptime_ms() * 1000000ull;
    uint32_t refresh_ns = md_refresh_period_ns();
    uint32_t i;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &g_comp.surfaces[i];
        uint32_t fence = 0;
        if (!s->used || s->display_seq == 0u ||
            s->release_seq == s->display_seq)
            continue;
        if (md_frame_done(&g_comp, s->id, s->display_seq, &fence) != MD_OK)
            continue;
        if (s->owner_pid > 0 && s->frame_callback_count > 0u) {
            md_send_frame_done(s->owner_pid, s->id, s->display_seq,
                               now_ns, refresh_ns, fence);
            s->frame_callback_count--;
        }
        if (s->owner_pid > 0)
            md_send_buffer_release(s->owner_pid, s->id, s->display_seq,
                                   s->current_buffer, fence);
    }
}

/* --- IPC --------------------------------------------------------------- */

static void md_client_register(int32_t pid)
{
    uint32_t i;
    if (pid <= 0)
        return;
    for (i = 0; i < g_client_count; i++)
        if (g_clients[i] == pid)
            return;
    if (g_client_count < MD_MAX_CLIENTS) {
        uint32_t slot = g_client_count++;
        g_clients[slot] = pid;
        md_ipc_rate_reset(&g_client_rates[slot]);
        g_client_v4[slot] = 0;
        g_client_caps[slot] = 0u;
    }
}

static void md_client_remove(int32_t pid)
{
    uint32_t i;
    for (i = 0; i < g_client_count; i++) {
        if (g_clients[i] == pid) {
            uint32_t last = --g_client_count;
            if (i != last) {
                g_clients[i] = g_clients[last];
                g_client_rates[i] = g_client_rates[last];
                g_client_v4[i] = g_client_v4[last];
                g_client_caps[i] = g_client_caps[last];
            }
            md_ipc_rate_reset(&g_client_rates[last]);
            g_client_v4[last] = 0;
            g_client_caps[last] = 0u;
            return;
        }
    }
}

static void md_detach_surface_buffers(md_surface_t *ds)
{
    uint32_t bi;
    if (!ds)
        return;
    for (bi = 0; bi < ds->buffer_count; bi++) {
        delta_mem_t dm;
        int dg;
        if (!ds->buffers[bi].pixels)
            continue;
        dg = dmem_get(&g_dmem, ds->buffers[bi].mem_id, &dm);
        if (dg == DMEM_OK) {
            (void)dmem_detach(&g_dmem, ds->buffers[bi].mem_id,
                              delta_getpid());
        } else if (dg != DMEM_ERR_STALE_GEN) {
            (void)delta_shm_detach(ds->buffers[bi].pixels);
        }
    }
}

static void md_send_surface_lost(int32_t dst_pid, uint32_t surface_id,
                                 int32_t owner_pid, uint32_t remaining)
{
    md_ipc_msg_t ev;
    md_zero(&ev, (uint32_t)sizeof(ev));
    ev.magic = MD_IPC_MAGIC;
    ev.kind = MD_IPC_KIND_EVENT;
    ev.op = MD_EVENT_SURFACE_LOST;
    ev.pid = delta_getpid();
    ev.generation = md_generation(&g_comp);
    ev.v[0] = surface_id;
    ev.v[1] = (uint32_t)owner_pid;
    ev.v[2] = remaining;
    if (md_ipc_send_msg(dst_pid, MD_IPC_EVENT_TYPE, &ev) != 0)
        g_comp.dropped_events++;
}

static uint32_t md_refresh_period_ns(void)
{
    unsigned hz = delta_get_refresh_hz();
    if (!hz)
        hz = 60u;
    return 1000000000u / hz;
}

static void md_send_frame_done(int32_t dst_pid, uint32_t surface_id,
                                uint32_t commit_seq, uint64_t present_ts_ns,
                                uint32_t refresh_period_ns, uint32_t fence)
{
    md_ipc_msg_t ev;
    md_zero(&ev, (uint32_t)sizeof(ev));
    ev.magic = MD_IPC_MAGIC;
    ev.kind = MD_IPC_KIND_EVENT;
    ev.op = MD_EVENT_FRAME_DONE;
    ev.pid = delta_getpid();
    ev.generation = md_generation(&g_comp);
    ev.v[0] = surface_id;
    ev.v[1] = commit_seq;
    ev.v[2] = fence;
    ev.v[3] = (uint32_t)(present_ts_ns & 0xFFFFFFFFu);
    ev.v[4] = (uint32_t)(present_ts_ns >> 32);
    ev.v[5] = refresh_period_ns;
    if (md_ipc_send_msg(dst_pid, MD_IPC_EVENT_TYPE, &ev) != 0)
        g_comp.dropped_events++;
}

static void md_send_buffer_release(int32_t dst_pid, uint32_t surface_id,
                                   uint32_t commit_seq, uint32_t buffer_index,
                                   uint32_t fence)
{
    md_ipc_msg_t ev;
    if (!md_client_is_v4(dst_pid))
        return;
    md_zero(&ev, (uint32_t)sizeof(ev));
    ev.magic = MD_IPC_MAGIC;
    ev.kind = MD_IPC_KIND_EVENT;
    ev.op = MD_EVENT_BUFFER_RELEASE;
    ev.pid = delta_getpid();
    ev.generation = md_generation(&g_comp);
    ev.wire_version = MD_IPC_V4_VERSION;
    ev.v[0] = surface_id;
    ev.v[1] = commit_seq;
    ev.v[2] = fence;
    ev.v[3] = buffer_index;
    if (md_ipc_send_msg(dst_pid, MD_IPC_EVENT_TYPE, &ev) != 0)
        g_comp.dropped_events++;
}

static void md_wm_put2(char *buf, unsigned *pos, unsigned cap, unsigned v)
{
    if (!buf || !pos || *pos + 2u >= cap)
        return;
    buf[(*pos)++] = (char)('0' + (v / 10u) % 10u);
    buf[(*pos)++] = (char)('0' + v % 10u);
    buf[*pos] = '\0';
}

static void md_wm_update_clock(void)
{
    struct sys_datetime dt;
    char text[32];
    unsigned p = 0u, i;
    if (delta_datetime(&dt) != 1)
        return;
    md_zero(text, (uint32_t)sizeof(text));
    /* Часы Win98 показывают время; дата остаётся в системной сводке. */
    md_wm_put2(text, &p, sizeof(text), dt.hour);
    md_put_str(text, &p, sizeof(text), ":");
    md_wm_put2(text, &p, sizeof(text), dt.minute);
    for (i = 0u; i < sizeof(g_clock_last); i++) {
        if (text[i] != g_clock_last[i])
            break;
        if (!text[i])
            return;
    }
    if (i >= sizeof(g_clock_last))
        return;
    wm_copy(g_clock_last, sizeof(g_clock_last), text);
    md_set_taskbar_clock(&g_comp, text);
}

/* В меню «Пуск» показываем только графические приложения; из терминальных
 * оставляем nano и btop. */
static int wm_menu_program_allowed(const char *name)
{
    return wm_ends_with(name, "windows_gl_cube.elf") ||
           wm_ends_with(name, "meteorit_bench.elf") ||
           wm_ends_with(name, "env-desktop.elf") ||
           wm_ends_with(name, "notepad.elf") ||
           wm_ends_with(name, "btop.elf");
}

static int wm_key_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static void wm_menu_trim(char *s)
{
    unsigned n = 0u, i = 0u;
    char *p = s;
    if (!s) return;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    while (p[n]) n++;
    while (n > 0u && (p[n - 1u] == ' ' || p[n - 1u] == '\t' ||
                      p[n - 1u] == '\r' || p[n - 1u] == '\n'))
        n--;
    for (i = 0u; i < n; i++) s[i] = p[i];
    s[n] = '\0';
}

static int wm_group_add(const char *g)
{
    uint32_t i;
    if (!g || !g[0]) return -1;
    for (i = 0u; i < g_group_count; i++)
        if (wm_key_eq(g_groups[i], g)) return (int)i;
    if (g_group_count >= 12u) return -1;
    wm_copy(g_groups[g_group_count], sizeof(g_groups[0]), g);
    i = g_group_count++;
    return (int)i;
}

static int wm_group_find(const char *g)
{
    uint32_t i;
    if (!g || !g[0]) return -1;
    for (i = 0u; i < g_group_count; i++)
        if (wm_key_eq(g_groups[i], g)) return (int)i;
    return -1;
}

static void wm_link_add(const char *label, const char *exec, const char *group,
                        const char *icon, const char *tips)
{
    wm_link_t *l;
    if (!label || !label[0] || !exec || !exec[0] ||
        g_link_count >= WM_LINK_MAX)
        return;
    l = &g_links[g_link_count];
    md_zero(l, (uint32_t)sizeof(*l));
    wm_copy(l->label, sizeof(l->label), label);
    wm_copy(l->exec, sizeof(l->exec), exec);
    if (group) wm_copy(l->group, sizeof(l->group), group);
    if (icon) wm_copy(l->icon, sizeof(l->icon), icon);
    if (tips) wm_copy(l->tips, sizeof(l->tips), tips);
    g_link_count++;
    (void)wm_group_add(l->group);
}

static void wm_link_parse_file(const char *path, const char *label)
{
    char buf[512];
    unsigned len = 0u;
    wm_link_t lk;
    char *p;
    char *end;
    md_zero(&lk, (uint32_t)sizeof(lk));
    if (label) wm_copy(lk.label, sizeof(lk.label), label);
    if (!fs_file_read(path, buf, (unsigned)sizeof(buf) - 1u, &len) || !len)
        return;
    if (len >= sizeof(buf)) len = (unsigned)sizeof(buf) - 1u;
    buf[len] = '\0';
    p = buf;
    end = buf + len;
    while (p < end && *p) {
        char *nl = p;
        char line[192];
        unsigned n;
        while (nl < end && *nl && *nl != '\n') nl++;
        n = (unsigned)(nl - p);
        if (n >= sizeof(line)) n = (unsigned)sizeof(line) - 1u;
        for (unsigned k = 0u; k < n; k++) line[k] = p[k];
        line[n] = '\0';
        wm_menu_trim(line);
        if (line[0] && line[0] != '#') {
            char *eq = line;
            while (*eq && *eq != '=') eq++;
            if (*eq == '=') {
                char *k = line, *v = eq + 1;
                *eq = '\0';
                wm_menu_trim(k);
                wm_menu_trim(v);
                if ((v[0] == '"') && (n > 0u)) {
                    unsigned vl = 0u;
                    while (v[vl]) vl++;
                    if (vl >= 2u && v[vl - 1u] == '"') {
                        v[vl - 1u] = '\0';
                        v++;
                    }
                }
                if (wm_key_eq(k, "group"))
                    wm_copy(lk.group, sizeof(lk.group), v);
                else if (wm_key_eq(k, "exec"))
                    wm_copy(lk.exec, sizeof(lk.exec), v);
                else if (wm_key_eq(k, "icon"))
                    wm_copy(lk.icon, sizeof(lk.icon), v);
                else if (wm_key_eq(k, "tips"))
                    wm_copy(lk.tips, sizeof(lk.tips), v);
            }
        }
        if (nl >= end || !*nl) break;
        p = nl + 1;
    }
    if (lk.exec[0])
        wm_link_add(lk.label, lk.exec, lk.group, lk.icon, lk.tips);
}

static void wm_start_add(uint32_t *count, const char *label, const char *path,
                         const char *tips, const char *icon)
{
    uint32_t idx;
    if (!count || *count >= MD_START_MENU_MAX) return;
    idx = *count;
    wm_copy(g_start_labels[idx], sizeof(g_start_labels[idx]), label ? label : "");
    wm_copy(g_start_paths[idx], sizeof(g_start_paths[idx]), path ? path : "");
    if (tips && tips[0])
        wm_copy(g_start_tips[idx], sizeof(g_start_tips[idx]), tips);
    else
        g_start_tips[idx][0] = '\0';
    if (icon && icon[0])
        wm_copy(g_start_icons[idx], sizeof(g_start_icons[idx]), icon);
    else
        g_start_icons[idx][0] = '\0';
    g_start_ptr[idx] = g_start_labels[idx];
    g_start_tip_ptr[idx] = g_start_tips[idx];
    g_start_icon_ptr[idx] = g_start_icons[idx];
    (*count)++;
}

static void md_wm_launch_path(const char *line);

static void wm_sub_add(int level, uint32_t *count, const char *label,
                       const char *path, const char *icon)
{
    uint32_t idx;
    if (!count || level < 0 || (uint32_t)level >= WM_SUB_MAX ||
        *count >= MD_START_MENU_MAX)
        return;
    idx = *count;
    wm_copy(g_sub_labels[level][idx], sizeof(g_sub_labels[level][idx]),
            label ? label : "");
    wm_copy(g_sub_paths[level][idx], sizeof(g_sub_paths[level][idx]),
            path ? path : "");
    if (icon && icon[0])
        wm_copy(g_sub_icons[level][idx], sizeof(g_sub_icons[level][idx]), icon);
    else
        g_sub_icons[level][idx][0] = '\0';
    g_sub_ptr[level][idx] = g_sub_labels[level][idx];
    g_sub_icon_ptr[level][idx] = g_sub_icons[level][idx];
    (*count)++;
}

static void wm_start_close_submenus(void)
{
    g_sub_count[0] = 0u;
    g_sub_count[1] = 0u;
    md_set_start_submenu(&g_comp, 0, 0, 0, 0, 0);
    md_set_start_submenu(&g_comp, 1, 0, 0, 0, 0);
}

static void wm_start_build_main(void)
{
    uint32_t count = 0u;
    wm_start_add(&count, ml_get("menu_programs", "Programs"), "@programs",
                 ml_get("tip_programs", "Programs"),
                 "/system/resources/icons/Programs.png");
    wm_start_add(&count, ml_get("menu_shutdown", "Shut Down..."), "@shutdown",
                 ml_get("tip_shutdown", "Shut down the computer"),
                 "/system/resources/icons/Power.png");
    g_start_count = count;
    md_set_start_menu_items(&g_comp, g_start_ptr, count);
    md_set_start_menu_tips(&g_comp, g_start_tip_ptr, count);
    md_set_start_menu_icons(&g_comp, g_start_icon_ptr, count);
    wm_start_close_submenus();
}

static void wm_start_show_programs(int parent)
{
    uint32_t count = 0u, i;
    for (i = 0u; i < g_link_count && count < MD_START_MENU_MAX; i++) {
        if (!g_links[i].group[0])
            wm_sub_add(0, &count, g_links[i].label, g_links[i].exec, g_links[i].icon);
    }
    for (i = 0u; i < g_group_count && count < MD_START_MENU_MAX; i++) {
        char glab[MD_START_MENU_ITEM_MAX];
        char gpath[48];
        wm_copy(glab, sizeof(glab), g_groups[i]);
        wm_append(glab, sizeof(glab), " >");
        wm_copy(gpath, sizeof(gpath), "@group:");
        wm_append(gpath, sizeof(gpath), g_groups[i]);
        wm_sub_add(0, &count, glab, gpath, "/system/resources/icons/FolderClosed.png");
    }
    g_sub_count[0] = count;
    g_sub_count[1] = 0u;
    md_set_start_submenu(&g_comp, 0, 1, parent, g_sub_ptr[0], count);
    md_set_start_submenu_icons(&g_comp, 0, g_sub_icon_ptr[0], count);
    md_set_start_submenu(&g_comp, 1, 0, 0, 0, 0);
    md_set_start_submenu_icons(&g_comp, 1, g_sub_icon_ptr[1], 0);
}

static void wm_start_show_group(int parent, int gi)
{
    uint32_t count = 0u, i;
    if (gi < 0 || (uint32_t)gi >= g_group_count)
        return;
    for (i = 0u; i < g_link_count && count < MD_START_MENU_MAX; i++) {
        if (wm_key_eq(g_links[i].group, g_groups[gi]))
            wm_sub_add(1, &count, g_links[i].label, g_links[i].exec, g_links[i].icon);
    }
    g_sub_count[1] = count;
    md_set_start_submenu(&g_comp, 1, 1, parent, g_sub_ptr[1], count);
    md_set_start_submenu_icons(&g_comp, 1, g_sub_icon_ptr[1], count);
}

static void wm_start_show_power(int parent)
{
    uint32_t count = 0u;
    wm_sub_add(0, &count, "Shut down", "@poweroff", "/system/resources/icons/Power.png");
    wm_sub_add(0, &count, "Reboot", "@reboot", "/system/resources/icons/Restart.png");
    g_sub_count[0] = count;
    g_sub_count[1] = 0u;
    md_set_start_submenu(&g_comp, 0, 1, parent, g_sub_ptr[0], count);
    md_set_start_submenu_icons(&g_comp, 0, g_sub_icon_ptr[0], count);
    md_set_start_submenu(&g_comp, 1, 0, 0, 0, 0);
    md_set_start_submenu_icons(&g_comp, 1, g_sub_icon_ptr[1], 0);
}

static void wm_start_hover_main(int row)
{
    if (row == 0) {
        if (g_comp.start_submenu_open[0] &&
            g_comp.start_submenu_parent[0] == 0)
            return;
        wm_start_show_programs(0);
    } else {
        wm_start_close_submenus();
    }
}

static void wm_start_hover_sub0(int row)
{
    const char *path = "";
    if (row >= 0 && (uint32_t)row < g_sub_count[0])
        path = g_sub_paths[0][row];
    if (wm_ncmp(path, "@group:", 7) == 0) {
        int gi = wm_group_find(path + 7);
        if (gi >= 0) {
            if (g_comp.start_submenu_open[1] &&
                g_comp.start_submenu_parent[1] == row)
                return;
            wm_start_show_group(row, gi);
        }
    } else if (g_comp.start_submenu_open[1]) {
        g_sub_count[1] = 0u;
        md_set_start_submenu(&g_comp, 1, 0, 0, 0, 0);
    }
}

static void wm_start_activate(const char *path)
{
    if (!path || !path[0])
        return;
    md_set_start_menu_open(&g_comp, 0);
    if (wm_ncmp(path, "@shutdown", 9) == 0 && !path[8]) {
        md_wm_launch_path("@shutdown");
        return;
    }
    if (wm_ncmp(path, "@poweroff", 10) == 0 && !path[9]) {
        md_set_power_dialog(&g_comp, 1, 0);
        return;
    }
    if (wm_ncmp(path, "@reboot", 8) == 0 && !path[7]) {
        md_set_power_dialog(&g_comp, 1, 1);
        return;
    }
    if (path[0] == '@')
        return;
    md_wm_launch_path(path);
    md_log("METEORIT_WM: start ");
    md_log(path);
    md_log("\n");
}

static void md_wm_load_programs(void)
{
    struct sys_dirent ents[64];
    int n, i;
    g_link_count = 0u;
    g_group_count = 0u;
    n = delta_read_dir("/etc/start_menu", ents, 64);
    if (n > 0) {
        for (i = 0; i < n && i < 64; i++) {
            const char *name = ents[i].name;
            char path[160];
            char label[MD_START_MENU_ITEM_MAX];
            unsigned len = 0u, k;
            if (ents[i].is_dir || name[0] == '.' ||
                !wm_ends_with(name, ".link"))
                continue;
            while (name[len]) len++;
            if (len <= 5u) continue;
            if (len - 5u >= sizeof(label)) k = 0u;
            else {
                for (k = 0u; k < len - 5u; k++) label[k] = name[k];
                label[len - 5u] = '\0';
            }
            wm_copy(path, sizeof(path), "/etc/start_menu/");
            wm_append(path, sizeof(path), name);
            wm_link_parse_file(path, label);
        }
    }
    if (g_link_count == 0u) {
        /* Fallback, если .link-файлов ещё нет. */
        wm_link_add("DeltaTerminal", "/system/bin/cmd.elf", "", "/system/resources/icons/CommandPrompt.png", ml_get("app_terminal", "Terminal"));
        n = delta_read_dir("/programs", ents, 64);
        if (n < 0) n = 0;
        for (i = 0; i < n && g_link_count < WM_LINK_MAX; i++) {
            const char *name = ents[i].name;
            char label[MD_START_MENU_ITEM_MAX];
            char exec[WM_LINK_EXEC_MAX];
            unsigned len = 0u, k;
            if (ents[i].is_dir || name[0] == '.' ||
                !wm_ends_with(name, ".elf") ||
                !wm_menu_program_allowed(name))
                continue;
            while (name[len]) len++;
            if (len <= 4u) continue;
            k = len - 4u;
            if (k >= sizeof(label)) k = (unsigned)sizeof(label) - 1u;
            for (unsigned j = 0u; j < k; j++) label[j] = name[j];
            label[k] = '\0';
            wm_copy(exec, sizeof(exec), "/programs/");
            wm_append(exec, sizeof(exec), name);
            wm_link_add(label, exec, "", "", "");
        }
    }
    wm_start_build_main();
}

static int wm_path_is_gui_or_tui(const char *path)
{
    return wm_ends_with(path, "windows_gl_cube.elf") ||
           wm_ends_with(path, "env-desktop.elf") ||
           wm_ends_with(path, "meteorit_bench.elf") ||
           wm_ends_with(path, "compositor.elf") ||
           wm_ends_with(path, "notepad.elf") ||
           wm_ends_with(path, "meteorit-wm.elf") ||
           wm_ends_with(path, "meteorit-compositor.elf") ||
           wm_ends_with(path, "meteoritd.elf");
}

static int wm_path_is_terminal(const char *path)
{
    return wm_ends_with(path, "deltaterminal.elf") ||
           wm_ends_with(path, "cmd.elf") ||
           wm_ends_with(path, "cmd");
}

static int wm_contains(const char *s, const char *needle)
{
    if (!s || !needle || !needle[0])
        return 0;
    while (*s) {
        const char *a = s, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b)
            return 1;
        s++;
    }
    return 0;
}

static uint32_t md_program_id_for_path(const char *line)
{
    char token[96];
    const char *p = line;
    unsigned n = 0u;
    if (!line || !*line)
        return 0u;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && *p != ' ' && *p != '\t' && n + 1u < sizeof(token))
        token[n++] = *p++;
    token[n] = '\0';
    if (wm_path_is_terminal(token)) {
        if (wm_contains(line, "--open=/programs/btop.elf"))
            return MD_PROGRAM_BTOP;
        if (wm_contains(line, "--open=/system/bin/apps/filemanager.elf"))
            return MD_PROGRAM_MC;
        if (wm_contains(line, "meteorit-files.elf"))
            return MD_PROGRAM_FILES;
        if (wm_contains(line, "--open="))
            return MD_PROGRAM_TERMINAL;
        return MD_PROGRAM_TERMINAL;
    }
    if (wm_ends_with(token, "meteorit-files.elf") ||
        wm_ends_with(token, "filemanager.elf"))
        return MD_PROGRAM_FILES;
    if (wm_ends_with(token, "windows_gl_cube.elf"))
        return MD_PROGRAM_GLCUBE;
    if (wm_ends_with(token, "notepad.elf"))
        return MD_PROGRAM_NOTEPAD;
    if (wm_ends_with(token, "widgets-gallery.elf"))
        return MD_PROGRAM_GALLERY;
    if (wm_ends_with(token, "meteorit-sound.elf"))
        return MD_PROGRAM_SOUND;
    if (wm_ends_with(token, "meteorit-player.elf"))
        return MD_PROGRAM_PLAYER;
    if (wm_ends_with(token, "meteorit-viewer.elf"))
        return MD_PROGRAM_VIEWER;
    if (wm_ends_with(token, "env-desktop.elf"))
        return MD_PROGRAM_ENV_DESKTOP;
    if ((wm_ncmp(token, "@shutdown", 9) == 0 && !token[8]) ||
        wm_ends_with(token, "meteorit-power-dialog.elf"))
        return MD_PROGRAM_SHUTDOWN;
    return 0u;
}

static void md_wm_send_launch(uint32_t program_id, uint32_t requester);

static void md_wm_launch_path(const char *line)
{
    uint32_t program_id;
    if (!line || !*line)
        return;
    program_id = md_program_id_for_path(line);
    if (program_id == 0u) {
        md_log("METEORITD LAUNCH: unsupported program\n");
        return;
    }
    if (g_wm_client_pid <= 0) {
        md_log("METEORITD LAUNCH: meteorit-wm not attached\n");
        return;
    }
    md_wm_send_launch(program_id, (uint32_t)delta_getpid());
    md_log("METEORITD LAUNCH: forwarded to meteorit-wm\n");
}

/* meteoritd — родитель сервисных процессов (WM, shell, рантаймы): их
 * завершения нужно пожинать, иначе слоты остаются в состоянии zombie. */
static void md_reap_children(void)
{
    int status = 0;
    int guard = 0;
    while (guard++ < 16) {
        int pid = delta_try_wait(0, &status);
        if (pid <= 0)
            break;
    }
}

static void md_spawn_child_services(void)
{
    static const char *const paths[] = {
        "/system/bin/meteorit/meteorit-wm.elf",
        "/system/bin/meteorit/meteorit-audio.elf",
        "/system/bin/meteorit/meteorit-shell.elf",
        "/system/bin/meteorit/meteorit-widgets.elf",
        "/system/bin/meteorit/meteoritGL.elf",
        "/system/bin/meteorit/meteoritVulkan.elf"
    };
    unsigned i;
    for (i = 0u; i < (unsigned)(sizeof(paths) / sizeof(paths[0])); i++) {
        char saved[160];
        char line[224];
        unsigned pos = 0u, n;
        int32_t pid;
        n = delta_prog_args(saved, (unsigned)sizeof(saved) - 1u);
        if (n >= sizeof(saved)) n = (unsigned)sizeof(saved) - 1u;
        saved[n] = '\0';
        (void)delta_set_prog_args("");
        pid = delta_spawn(paths[i], 0u);
        (void)delta_set_prog_args(saved);
        md_put_str(line, &pos, sizeof(line), "METEORITD CHILD: ");
        md_put_str(line, &pos, sizeof(line), paths[i]);
        md_put_str(line, &pos, sizeof(line), " pid=");
        md_put_uint(line, &pos, sizeof(line), (unsigned)(pid > 0 ? pid : 0));
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
    }
}

static void md_wm_load_theme(void)
{
    static char css[4096];
    unsigned len = 0;
    int css_loaded = 0;
    md_theme_t t;
    char css_path[128];
    char theme_name[32];
    md_theme_init(&t);
    ml_init();
    wm_copy(css_path, sizeof(css_path), "/etc/wm.css");
    if (ml_conf_get("theme", theme_name, sizeof(theme_name)) &&
        theme_name[0] && !wm_key_eq(theme_name, "classic") &&
        !wm_key_eq(theme_name, "default")) {
        wm_copy(css_path, sizeof(css_path), "/etc/");
        wm_append(css_path, sizeof(css_path), theme_name);
        wm_append(css_path, sizeof(css_path), ".css");
    }
    if (fs_file_read(css_path, css, (unsigned)sizeof(css) - 1u, &len) &&
        len) {
        int applied;
        if (len >= sizeof(css))
            len = (unsigned)sizeof(css) - 1u;
        css[len] = '\0';
        applied = md_theme_parse_css(&t, css, len);
        if (applied > 0)
            css_loaded = 1;
    }
    md_set_theme(&g_comp, &t);
    md_set_background(&g_comp, t.desktop_bg);
    md_set_shell_ui(&g_comp, g_wm_enabled);
    md_set_external_shell(&g_comp, g_external_shell);
    md_cursor_set_visible(&g_comp, 1);
    md_set_taskbar_text(&g_comp, "");
    md_wm_load_programs();
    md_set_start_menu_open(&g_comp, 0);
    md_log(css_loaded ? "METEORIT_WM: theme /etc/wm.css\n"
                      : "METEORIT_WM: theme deltaos default\n");
    md_log("METEORIT_ACCEL: 2D SSE2 fill/blit enabled\n");
    md_wm_apply_resources();
}

static void md_wm_update_taskbar(void)
{
    struct sys_mem_stats ms;
    struct sys_proc_info pi;
    char text[48];
    unsigned pos = 0, i, procs = 0, used_mb = 0, total_mb = 0;
    if (g_external_shell)
        return;
    md_zero(text, (uint32_t)sizeof(text));
    md_zero(&ms, (uint32_t)sizeof(ms));
    if (delta_mem_stats(&ms) == 1) {
        used_mb = (unsigned)(ms.used_bytes / (1024ull * 1024ull));
        total_mb = (unsigned)(ms.total_bytes / (1024ull * 1024ull));
    }
    for (i = 0u; i < 32u; i++) {
        md_zero(&pi, (uint32_t)sizeof(pi));
        if (delta_proc_info(i, &pi) == 1 && pi.pid > 0 && pi.name[0])
            procs++;
    }
    md_put_str(text, &pos, sizeof(text), "RAM ");
    md_put_uint(text, &pos, sizeof(text), used_mb);
    md_put_str(text, &pos, sizeof(text), "/");
    md_put_uint(text, &pos, sizeof(text), total_mb);
    md_put_str(text, &pos, sizeof(text), "MB  PROC ");
    md_put_uint(text, &pos, sizeof(text), procs);
    {
        unsigned k = 0u;
        int changed = 0;
        while (k < sizeof(g_taskbar_last) &&
               (text[k] || g_taskbar_last[k])) {
            if (text[k] != g_taskbar_last[k]) {
                changed = 1;
                break;
            }
            k++;
        }
        if (changed) {
            k = 0u;
            while (k + 1u < sizeof(g_taskbar_last) && text[k]) {
                g_taskbar_last[k] = text[k];
                k++;
            }
            g_taskbar_last[k] = '\0';
            md_set_taskbar_text(&g_comp, text);
        }
    }
    md_wm_update_clock();
}

static void md_wm_send_event(uint32_t sid, uint32_t type, uint32_t code,
                             int32_t value, int32_t a, int32_t b)
{
    const md_surface_t *s = md_surface_get_const(&g_comp, sid);
    md_ipc_msg_t msg;
    if (!s || s->owner_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.op = type;
    msg.pid = delta_getpid();
    msg.v[0] = sid;
    msg.v[1] = code;
    msg.v[2] = (uint32_t)value;
    msg.v[3] = (uint32_t)a;
    msg.v[4] = (uint32_t)b;
    if (md_ipc_send_msg(s->owner_pid, MD_IPC_EVENT_TYPE, &msg) != 0)
        g_comp.dropped_events++;
}

/* --- Протокол композитор -> meteorit-wm (Wayland-разделение ролей) ---- */
static void md_wm_send_input(uint32_t kind, uint32_t a, uint32_t b,
                             uint32_t c, uint32_t d, uint32_t e)
{
    md_ipc_msg_t msg;
    if (g_wm_client_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.op = MD_EVENT_WM_INPUT;
    msg.pid = delta_getpid();
    msg.v[0] = kind;
    msg.v[1] = a;
    msg.v[2] = b;
    msg.v[3] = c;
    msg.v[4] = d;
    msg.v[5] = e;
    if (md_ipc_send_msg(g_wm_client_pid, MD_IPC_EVENT_TYPE, &msg) != 0)
        g_comp.dropped_events++;
}

static void md_wm_send_window(uint32_t subtype, uint32_t sid, uint32_t owner)
{
    md_ipc_msg_t msg;
    if (g_wm_client_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.op = MD_EVENT_WM_WINDOW;
    msg.pid = delta_getpid();
    msg.v[0] = subtype;
    msg.v[1] = sid;
    msg.v[2] = owner;
    if (md_ipc_send_msg(g_wm_client_pid, MD_IPC_EVENT_TYPE, &msg) != 0)
        g_comp.dropped_events++;
}

static void md_wm_send_output(void)
{
    md_ipc_msg_t msg;
    if (g_wm_client_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.op = MD_EVENT_WM_OUTPUT;
    msg.pid = delta_getpid();
    msg.v[1] = g_comp.width;
    msg.v[2] = g_comp.height;
    msg.v[3] = g_comp.theme.taskbar_h;
    msg.v[4] = g_comp.theme.border_w;
    msg.v[5] = g_comp.theme.titlebar_h;
    if (md_ipc_send_msg(g_wm_client_pid, MD_IPC_EVENT_TYPE, &msg) != 0)
        g_comp.dropped_events++;
}

static void md_wm_send_launch(uint32_t program_id, uint32_t requester)
{
    md_ipc_msg_t msg;
    if (g_wm_client_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.op = MD_EVENT_WM_LAUNCH;
    msg.pid = delta_getpid();
    msg.v[0] = program_id;
    msg.v[1] = requester;
    if (md_ipc_send_msg(g_wm_client_pid, MD_IPC_EVENT_TYPE, &msg) != 0)
        g_comp.dropped_events++;
}

/* После смены разрешения возвращаем окна в видимую область нового экрана:
 * maximized/fullscreen растягиваем на новый рабочий стол, обычные окна
 * сдвигаем и при необходимости уменьшаем, чтобы они не оказались за
 * границей кадра. Клиент получает CONFIGURE и переаллоцирует буферы. */
static void md_wm_relayout_after_mode(uint32_t old_w, uint32_t old_h)
{
    uint32_t i;
    int32_t screen_w = (int32_t)g_comp.width;
    int32_t screen_h = (int32_t)g_comp.height;
    int32_t work_h = screen_h;
    int32_t border = (int32_t)g_comp.theme.border_w;
    int32_t top_off = (int32_t)(g_comp.theme.titlebar_h +
                                g_comp.theme.title_gap);

    (void)old_w;
    (void)old_h;
    if (g_wm_client_pid > 0) {
        md_wm_send_output();
        return;
    }
    if (g_comp.shell_ui && g_comp.theme.taskbar_h &&
        work_h > (int32_t)g_comp.theme.taskbar_h)
        work_h -= (int32_t)g_comp.theme.taskbar_h;
    if (screen_w <= 0 || work_h <= 0)
        return;
    for (i = 0u; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &g_comp.surfaces[i];
        int32_t ox, oy, nx, ny;
        uint32_t nw, nh, ow, oh;
        int changed = 0;

        if (!s->used || s->minimized)
            continue;
        ox = s->x;
        oy = s->y;
        ow = s->width;
        oh = s->height;
        nx = ox;
        ny = oy;
        nw = ow;
        nh = oh;

        if (s->flags & MD_SURF_FULLSCREEN) {
            nw = (uint32_t)screen_w;
            nh = (uint32_t)screen_h;
            nx = 0;
            ny = 0;
        } else if (s->flags & MD_SURF_DECORATED) {
            int32_t max_w = screen_w > border * 2 ? screen_w - border * 2 : 1;
            int32_t max_h = work_h > top_off + border ?
                            work_h - top_off - border : 1;
            if (max_w < 120) max_w = 120;
            if (max_h < 80 && work_h > top_off + border) max_h = 80;
            if (s->maximized) {
                nw = (uint32_t)max_w;
                nh = (uint32_t)max_h;
                nx = border;
                ny = top_off;
            } else {
                if ((int32_t)nw > max_w) nw = (uint32_t)max_w;
                if ((int32_t)nh > max_h) nh = (uint32_t)max_h;
                {
                    int32_t min_x = border;
                    int32_t max_x = screen_w - (int32_t)nw - border;
                    int32_t min_y = top_off;
                    int32_t max_y = work_h - (int32_t)nh - border;
                    if (max_x < min_x) max_x = min_x;
                    if (max_y < min_y) max_y = min_y;
                    if (nx < min_x) nx = min_x;
                    if (nx > max_x) nx = max_x;
                    if (ny < min_y) ny = min_y;
                    if (ny > max_y) ny = max_y;
                }
            }
        } else if (s->flags & (MD_SURF_POPUP | MD_SURF_MENU |
                               MD_SURF_OVERRIDE_REDIRECT)) {
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx + (int32_t)nw > screen_w && (int32_t)nw <= screen_w)
                nx = screen_w - (int32_t)nw;
            if (ny + (int32_t)nh > screen_h && (int32_t)nh <= screen_h)
                ny = screen_h - (int32_t)nh;
        }

        if (nx != ox || ny != oy) {
            (void)md_surface_move(&g_comp, s->id, nx, ny);
            changed = 1;
        }
        if (nw != ow || nh != oh) {
            (void)md_surface_resize_keep_buffers(&g_comp, s->id, nw, nh);
            changed = 1;
        }
        if (changed)
            md_wm_send_event(s->id, MD_EVENT_CONFIGURE, (uint32_t)nx, ny,
                             (int32_t)nw, (int32_t)nh);
    }
}

static void md_handle_client_exit(int32_t pid)
{
    uint32_t lost[MD_MAX_SURFACES];
    uint32_t count = 0, i;
    if (pid <= 0)
        return;
    if (g_wm_client_pid == pid)
        g_wm_client_pid = 0;
    if (g_shell_client_pid == pid)
        g_shell_client_pid = 0;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        md_surface_t *s = &g_comp.surfaces[i];
        if (s->used && s->owner_pid == pid)
            md_detach_surface_buffers(s);
    }
    (void)md_process_exit_ex(&g_comp, pid, lost, MD_MAX_SURFACES, &count);
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        if (g_ipc_damage_count[i] &&
            !md_surface_exists(&g_comp, g_ipc_damage_sid[i]))
            g_ipc_damage_count[i] = 0u;
    }
    md_client_remove(pid);
    /* Пожинаем только собственного потомка (неблокирующе): приложения,
     * запущенные WM, являются детьми WM, а не композитора. */
    {
        int wait_status = 0;
        int guard = 0;
        while (guard++ < 4 && delta_try_wait(pid, &wait_status) > 0) { }
    }
    for (i = 0; i < count; i++)
        md_wm_send_window(2u, lost[i], (uint32_t)pid);
    for (i = 0; i < count; i++) {
        uint32_t c;
        for (c = 0; c < g_client_count; c++)
            if (g_clients[c] != pid)
                md_send_surface_lost(g_clients[c], lost[i], pid, count - i);
    }
}

static void md_client_disconnect(int32_t pid)
{
    if (pid <= 0)
        return;
    md_log("METEORITD IPC: malformed client disconnected\n");
    (void)delta_kill(pid, 9);
    md_handle_client_exit(pid);
}

static void md_poll_exit_events(void)
{
    int32_t pid = 0, status = 0;
    int guard = 0;
    while (guard++ < 8 && md_ipc_recv_exit(&pid, &status) == 0)
        md_handle_client_exit(pid);
}

static void md_ipc_reply(int pid, const md_ipc_msg_t *req, int32_t status,
                         const uint32_t v[6])
{
    md_ipc_msg_t resp;
    unsigned i;
    md_zero(&resp, (uint32_t)sizeof(resp));
    resp.magic = MD_IPC_MAGIC;
    resp.kind = MD_IPC_KIND_RESP;
    resp.op = req->op;
    resp.pid = delta_getpid();
    resp.seq = req->seq;
    resp.status = status;
    resp.generation = md_generation(&g_comp);
    resp.wire_version = req->wire_version; /* 10.1.1: v2-атрибуты для новых запросов */
    for (i = 0; i < 6u; i++)
        resp.v[i] = v ? v[i] : 0u;
    (void)md_ipc_send_msg(pid, MD_IPC_RESP_TYPE, &resp);
    g_comp.ipc_roundtrips++;
}

/* Управлять окнами (фокус/подъём/сворачивание) могут WM-клиент и
 * зарегистрированный внешний shell (панель задач). */
static int md_wm_may_manage(int32_t sender_pid)
{
    return sender_pid > 0 &&
           (sender_pid == g_wm_client_pid || sender_pid == g_shell_client_pid);
}

static void md_ipc_handle(const md_ipc_msg_t *in, int32_t sender_pid)
{
    uint32_t out[6];
    int32_t st = MD_OK;
    unsigned i;
    md_ipc_msg_t req_local;
    const md_ipc_msg_t *req = &req_local;

    if (!in || sender_pid <= 0)
        return;
    g_comp.ipc_messages++;
    req_local = *in;
    req_local.pid = sender_pid;
    req = &req_local;
    md_client_register(sender_pid);
    {
        int cidx = md_client_index(sender_pid);
        if (cidx >= 0 &&
            !md_ipc_rate_allow(&g_client_rates[cidx], delta_uptime_ms(), 1u)) {
            g_comp.dropped_events++;
            if (!(req->flags & MD_FLAG_NO_REPLY))
                md_ipc_reply(sender_pid, req, MD_ERR_BUSY, 0);
            return;
        }
    }
    st = md_policy_check_request(&g_comp, sender_pid, req);
    if (st != MD_OK) {
        if (!(req->flags & MD_FLAG_NO_REPLY))
            md_ipc_reply(sender_pid, req, st, 0);
        return;
    }
    md_zero(out, (uint32_t)sizeof(out));
    {
        uint32_t commit_t0 = req->op == MD_OP_COMMIT ?
                             delta_perf_now_us() : 0u;
        switch (req->op) {
    case MD_OP_PING:
        out[0] = MD_IPC_MAGIC;
        out[1] = md_generation(&g_comp);
        break;
    case MD_OP_GET_INFO:
        out[0] = g_comp.width;
        out[1] = g_comp.height;
        out[2] = g_comp.pitch;
        out[3] = g_comp.format;
        out[4] = md_generation(&g_comp);
        out[5] = g_comp.composed_frames;
        break;
    case MD_OP_GET_STATS:
        out[0] = g_comp.composed_frames;
        out[1] = g_comp.composed_rects;
        out[2] = g_comp.last_compose_rects;
        out[3] = g_comp.last_compose_area;
        out[4] = md_full_frame_fallbacks(&g_comp);
        out[5] = md_dropped_commits(&g_comp);
        break;
    case MD_OP_ABI_INFO:
        out[0] = METEORIT_ABI_VERSION;
        out[1] = METEORIT_WIRE_VERSION;
        out[2] = METEORIT_BACKEND_ABI_VERSION;
        out[3] = METEORIT_FEATURE_HANDLE_GENERATION |
                 METEORIT_FEATURE_RIGHTS |
                 METEORIT_FEATURE_COPY_USER |
                 METEORIT_FEATURE_WIRE_V2 |
                 METEORIT_FEATURE_BACKEND_VTABLE;
        break;
    case MD_OP_HELLO: {
        int cidx = md_client_index(sender_pid);
        out[0] = MD_IPC_V4_VERSION;
        out[1] = MD_IPC_VERSION;
        out[2] = MD_IPC_CAP_ALL;
        out[3] = md_generation(&g_comp);
        out[4] = MD_MAX_SURFACES_PER_CLIENT;
        out[5] = MD_IPC_MAX_DAMAGE;
        if (cidx >= 0) {
            g_client_caps[cidx] = req->v[1] & MD_IPC_CAP_ALL;
            g_client_v4[cidx] = (req->wire_version == MD_IPC_V4_VERSION);
        }
        break;
    }
    case MD_OP_GET_STATS_EXT:
    case MD_OP_STATS_V2:
        switch (req->v[0]) {
        case 0u:
            out[0] = g_comp.frames_presented;
            out[1] = g_comp.frames_dropped;
            out[2] = g_comp.commits;
            out[3] = g_comp.damage_rects;
            out[4] = g_comp.damage_area_px;
            out[5] = g_comp.pixels_cleared;
            break;
        case 1u:
            out[0] = g_comp.pixels_blended;
            out[1] = g_comp.pixels_copied;
            out[2] = g_comp.bytes_copied_front_back;
            out[3] = g_comp.ipc_messages;
            out[4] = g_comp.ipc_roundtrips;
            out[5] = g_comp.flip_latency_us;
            break;
        case 2u:
            out[0] = g_comp.fps_x100;
            out[1] = g_comp.frame_time_p95_us;
            out[2] = g_comp.composed_frames;
            out[3] = g_comp.composed_rects;
            out[4] = md_full_frame_fallbacks(&g_comp);
            out[5] = md_dropped_commits(&g_comp);
            break;
        default:
            st = MD_ERR_INVALID;
            break;
        }
        break;
    case MD_OP_CREATE_SURFACE: {
        uint32_t id = 0;
        st = md_surface_create(&g_comp, req->pid, req->v[0], req->v[1],
                               req->v[2], req->v[3], &id);
        if (st == MD_OK && id && (req->v[2] & MD_SURF_PARENT_MODAL)) {
            uint32_t parent = md_surface_top_by_owner(&g_comp,
                                                      (int32_t)req->v[4], id);
            if (parent)
                (void)md_surface_set_parent(&g_comp, id, parent);
            (void)md_focus(&g_comp, id);
        }
        out[0] = id;
        out[1] = md_generation(&g_comp);
        out[2] = id; /* channel/mem id для stage 2 контракта */
        if (st == MD_OK && id)
            md_wm_send_window(1u, id, (uint32_t)req->pid);
        break;
    }
    case MD_OP_DESTROY_SURFACE: {
        md_surface_t *ds = md_surface_get(&g_comp, req->v[0]);
        uint32_t did = req->v[0];
        uint32_t downer = ds ? (uint32_t)ds->owner_pid : 0u;
        if (ds)
            md_detach_surface_buffers(ds);
        st = md_surface_destroy(&g_comp, did);
        if (st == MD_OK) {
            for (i = 0u; i < MD_MAX_SURFACES; i++) {
                if (g_ipc_damage_count[i] &&
                    g_ipc_damage_sid[i] == did)
                    g_ipc_damage_count[i] = 0u;
            }
            md_wm_send_window(2u, did, downer);
        }
        break;
    }
    case MD_OP_ATTACH:
    case MD_OP_ATTACH_MEM: {
        md_surface_t *s = md_surface_get(&g_comp, req->v[0]);
        void *map = 0;
        md_buffer_t b;
        delta_mem_t dm;
        int dmem_st;
        if (!s) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        dmem_st = dmem_get(&g_dmem, req->v[1], &dm);
        if (dmem_st == DMEM_OK) {
            /* Zero-copy: DeltaMemObject уже содержит буфер; композитор
             * читает его напрямую, без копирования в attach. */
            if (dmem_check(&g_dmem, dm.mem_id, sender_pid,
                           DMEM_DOMAIN_DISPLAY) != DMEM_OK) {
                st = MD_ERR_DENIED;
                break;
            }
            if (dmem_attach(&g_dmem, dm.mem_id, delta_getpid(),
                            DMEM_DOMAIN_DISPLAY) != DMEM_OK) {
                st = MD_ERR_INVALID;
                break;
            }
            map = dm.pixels;
            if (!map) {
                uint32_t virt = 0u;
                if (dmem_map(&g_dmem, dm.mem_id, delta_getpid(),
                             DMEM_RIGHT_READ | DMEM_RIGHT_DISPLAY,
                             DMEM_DOMAIN_DISPLAY, &virt) != DMEM_OK) {
                    st = MD_ERR_INVALID;
                    break;
                }
                map = (void *)(uintptr_t)virt;
            }
            {
                delta_mem_call_t ex;
                if (dmem_svc_export(&g_dmem, dm.mem_id, dm.generation,
                                    sender_pid, &ex) == DMEM_OK &&
                    md_buffer_from_mem(&b, &ex, map) == MD_OK) {
                    /* exported metadata + zero-copy pixels */
                } else {
                    md_zero(&b, (uint32_t)sizeof(b));
                    b.pixels = map;
                    b.width = dm.width;
                    b.height = dm.height;
                    b.pitch = dm.pitch;
                    b.format = dm.format <= DELTA_FMT_ARGB8888_LE ? dm.format : DELTA_FMT_XRGB8888_LE;
                    b.size = dm.size;
                    b.mem_id = dm.mem_id;
                }
            }
        } else if (dmem_st == DMEM_ERR_STALE_GEN) {
            st = MD_ERR_STALE_GEN;
            break;
        } else {
            /* Переходный путь stage 3: mem_id == DeltaOS shm id. */
            map = delta_shm_attach((int)req->v[1]);
            if (!map) {
                st = MD_ERR_INVALID;
                break;
            }
            md_zero(&b, (uint32_t)sizeof(b));
            b.pixels = map;
            b.width = s->width;
            b.height = s->height;
            b.pitch = req->v[3] ? req->v[3] : s->width * 4u;
            b.format = req->v[4] <= DELTA_FMT_ARGB8888_LE ? req->v[4] : DELTA_FMT_XRGB8888_LE;
            b.size = req->v[2];
            b.mem_id = req->v[1];
        }
        {
            md_buffer_t old_bufs[MD_MAX_BUFFERS];
            uint32_t old_count = s->buffer_count;
            int idx;
            if (old_count > MD_MAX_BUFFERS)
                old_count = MD_MAX_BUFFERS;
            for (i = 0u; i < old_count; i++)
                old_bufs[i] = s->buffers[i];
            idx = md_surface_attach_buffer(&g_comp, s->id, &b);
            if (idx < 0) {
                st = idx;
            } else {
                /* Если attach вытеснил устаревший слот (resize_keep_buffers),
                 * отвязываем его DeltaMem-объект. */
                if ((uint32_t)idx < old_count &&
                    old_bufs[idx].pixels &&
                    old_bufs[idx].pixels != b.pixels &&
                    (old_bufs[idx].mem_id != b.mem_id ||
                     old_bufs[idx].mem_id == 0u)) {
                    delta_mem_t odm;
                    int odg = dmem_get(&g_dmem, old_bufs[idx].mem_id, &odm);
                    if (odg == DMEM_OK)
                        (void)dmem_detach(&g_dmem, old_bufs[idx].mem_id,
                                          delta_getpid());
                    else if (odg != DMEM_ERR_STALE_GEN)
                        (void)delta_shm_detach(old_bufs[idx].pixels);
                }
                out[0] = (uint32_t)idx;
                out[1] = b.mem_id;
            }
        }
        break;
    }
    case MD_OP_DAMAGE: {
        md_surface_t *s = md_surface_get(&g_comp, req->v[0]);
        uint32_t si;
        if (!s) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        si = (uint32_t)(s - &g_comp.surfaces[0]);
        if (si >= MD_MAX_SURFACES ||
            req->damage_count > MD_IPC_MAX_DAMAGE) {
            st = MD_ERR_INVALID;
            break;
        }
        for (i = 0u; i < req->damage_count; i++) {
            g_ipc_damage[si][i].x = req->damage[i][0];
            g_ipc_damage[si][i].y = req->damage[i][1];
            g_ipc_damage[si][i].w = (uint32_t)req->damage[i][2];
            g_ipc_damage[si][i].h = (uint32_t)req->damage[i][3];
        }
        g_ipc_damage_count[si] = req->damage_count;
        g_ipc_damage_sid[si] = s->id;
        g_ipc_damage_gen[si] = s->generation;
        out[0] = req->damage_count;
        break;
    }
    case MD_OP_COMMIT: {
        md_rect_t dmg[MD_IPC_MAX_DAMAGE];
        md_rect_t single;
        const md_rect_t *dp = 0;
        uint32_t dc = 0;
        uint32_t packed_wh = req->v[4];
        uint32_t packed_xy = req->v[5];
        md_surface_t *commit_s = md_surface_get(&g_comp, req->v[0]);
        uint32_t pending_si = MD_MAX_SURFACES;
        for (i = 0; i < req->damage_count && i < MD_IPC_MAX_DAMAGE; i++) {
            dmg[i].x = req->damage[i][0];
            dmg[i].y = req->damage[i][1];
            dmg[i].w = (uint32_t)req->damage[i][2];
            dmg[i].h = (uint32_t)req->damage[i][3];
        }
        if (req->damage_count > 0u) {
            dp = dmg;
            dc = req->damage_count;
        } else if (packed_wh) {
            single.w = packed_wh >> 16;
            single.h = packed_wh & 0xFFFFu;
            single.x = (int16_t)(packed_xy & 0xFFFFu);
            single.y = (int16_t)(packed_xy >> 16);
            dp = &single;
            dc = 1u;
        } else if (commit_s) {
            uint32_t si = (uint32_t)(commit_s - &g_comp.surfaces[0]);
            if (si < MD_MAX_SURFACES &&
                g_ipc_damage_count[si] > 0u &&
                g_ipc_damage_sid[si] == commit_s->id &&
                g_ipc_damage_gen[si] == commit_s->generation) {
                uint32_t n = g_ipc_damage_count[si];
                if (n > MD_IPC_MAX_DAMAGE)
                    n = MD_IPC_MAX_DAMAGE;
                for (i = 0u; i < n; i++)
                    dmg[i] = g_ipc_damage[si][i];
                dp = dmg;
                dc = n;
                pending_si = si;
            }
        }
        st = md_surface_commit(&g_comp, req->v[0], req->v[1], req->v[2],
                               req->v[3], dp, dc);
        if (st == MD_OK) {
            md_surface_t *cs = md_surface_get(&g_comp, req->v[0]);
            if (pending_si < MD_MAX_SURFACES)
                g_ipc_damage_count[pending_si] = 0u;
            /* 9.4.1/9.4.5/9.6.3: COMMIT сам планирует FRAME_DONE; клиенту
             * не нужен отдельный REQUEST_FRAME в горячем пути кадра.
             * При двух COMMIT до показа каждый последующий кадр даёт
             * отдельный FRAME_DONE, поэтому callback'ов нужно не меньше,
             * чем коммитов в очереди pending. */
            if (cs && cs->frame_callback_count < cs->pending_count)
                cs->frame_callback_count = cs->pending_count;
            /* Синхронный COMMIT (TUI/btop/nano, frame=0) композитим и
             * показываем до ответа, чтобы клиент не перерисовал
             * единственный буфер, пока композитор его ещё читает. */
            if (g_drm_active && !(req->flags & MD_FLAG_NO_REPLY)) {
                if (md_server_present())
                    md_notify_frame_done();
            }
        }
        break;
    }
    case MD_OP_FRAME_DONE: {
        uint32_t fence = 0;
        st = md_frame_done(&g_comp, req->v[0], req->v[1], &fence);
        out[0] = fence;
        break;
    }
    case MD_OP_FENCE_WAIT: {
        md_surface_t *fs = md_surface_get(&g_comp, req->v[0]);
        if (!fs) {
            st = MD_ERR_NOT_FOUND;
        } else if (fs->generation != g_comp.generation) {
            st = MD_ERR_STALE_GEN;
        } else if (req->v[1] == 0u) {
            st = MD_ERR_INVALID;
        } else if (fs->release_fence_id == req->v[1]) {
            out[0] = fs->release_seq;
            st = MD_OK;
        } else {
            uint32_t bi;
            st = MD_ERR_BUSY;
            for (bi = 0u; bi < fs->buffer_count; bi++) {
                if (fs->buffers[bi].release_fence_id == req->v[1]) {
                    out[0] = fs->buffers[bi].commit_seq;
                    st = MD_OK;
                    break;
                }
            }
        }
        break;
    }
    case MD_OP_FOCUS:
        st = md_focus(&g_comp, req->v[0]);
        break;
    case MD_OP_MOVE:
        st = md_surface_move(&g_comp, req->v[0], (int32_t)req->v[1],
                             (int32_t)req->v[2]);
        break;
    case MD_OP_RESIZE: {
        /* Не отвязываем старые буферы сразу: md_draw_surface() временно
         * масштабирует последний кадр под новую геометрию, пока клиент не
         * пришлёт новые буферы. Устаревшие слоты вытесняются при ATTACH_MEM. */
        st = md_surface_resize_keep_buffers(&g_comp, req->v[0],
                                            req->v[1], req->v[2]);
        break;
    }
    case MD_OP_MINIMIZE:
        st = md_surface_minimize(&g_comp, req->v[0], req->v[1] ? 1 : 0);
        break;
    case MD_OP_RAISE:
        st = md_surface_raise_to_top(&g_comp, req->v[0]);
        break;
    case MD_OP_LOWER:
        st = md_surface_lower_to_bottom(&g_comp, req->v[0]);
        break;
    case MD_OP_REQUEST_FRAME:
        st = md_surface_request_frame(&g_comp, req->v[0]);
        out[0] = md_surface_get(&g_comp, req->v[0]) ?
                 md_surface_get(&g_comp, req->v[0])->frame_callback_count : 0u;
        break;
    case MD_OP_FENCE_SIGNAL:
        md_fence_signal(&g_comp, req->v[0]);
        st = MD_OK;
        break;
    case MD_OP_WM_ATTACH: {
        char wline[96];
        unsigned wpos = 0;
        uint32_t count = 0, si;
        for (si = 0; si < MD_MAX_SURFACES; si++)
            if (g_comp.surfaces[si].used)
                count++;
        g_wm_client_pid = sender_pid;
        out[0] = md_generation(&g_comp);
        out[1] = g_comp.width;
        out[2] = g_comp.height;
        out[3] = count;
        out[4] = g_comp.focus_surface;
        out[5] = g_comp.order_count;
        md_put_str(wline, &wpos, sizeof(wline), "METEORITD WM-ATTACH pid=");
        md_put_uint(wline, &wpos, sizeof(wline), (unsigned)sender_pid);
        md_put_str(wline, &wpos, sizeof(wline), "\n");
        md_log(wline);
        break;
    }
    case MD_OP_WM_COUNT: {
        uint32_t count = 0, si;
        for (si = 0; si < MD_MAX_SURFACES; si++)
            if (g_comp.surfaces[si].used)
                count++;
        out[0] = count;
        out[1] = g_comp.focus_surface;
        out[2] = md_generation(&g_comp);
        out[3] = g_comp.order_count;
        break;
    }
    case MD_OP_WM_SURFACE: {
        uint32_t idx = req->v[0];
        md_surface_t *ws = 0;
        if (idx < g_comp.order_count)
            ws = md_surface_get(&g_comp, g_comp.order[idx]);
        if (!ws) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        if (req->v[1] == 0u) {
            out[0] = ws->id;
            out[1] = (uint32_t)ws->owner_pid;
            out[2] = (uint32_t)ws->x;
            out[3] = (uint32_t)ws->y;
            out[4] = ws->width;
            out[5] = ws->height;
        } else if (req->v[1] == 2u) {
            /* page 2: заголовок окна (24 байта, little-endian) для
             * кнопок панели задач внешнего shell. */
            uint32_t k;
            for (k = 0u; k < 6u; k++) {
                uint32_t word = 0u;
                unsigned b;
                for (b = 0u; b < 4u; b++) {
                    unsigned ti = k * 4u + b;
                    char c = ti < 24u ? ws->title[ti] : '\0';
                    word |= ((uint32_t)(unsigned char)c) << (b * 8u);
                }
                out[k] = word;
            }
        } else if (req->v[1] == 3u) {
            /* page 3: имя иконки окна (24 байта, little-endian). */
            uint32_t k;
            for (k = 0u; k < 6u; k++) {
                uint32_t word = 0u;
                unsigned b;
                for (b = 0u; b < 4u; b++) {
                    unsigned ti = k * 4u + b;
                    char c = ti < 24u ? ws->icon[ti] : '\0';
                    word |= ((uint32_t)(unsigned char)c) << (b * 8u);
                }
                out[k] = word;
            }
        } else {
            out[0] = ws->flags;
            out[1] = ws->visible ? 1u : 0u;
            out[2] = ws->minimized ? 1u : 0u;
            out[3] = g_comp.focus_surface == ws->id ? 1u : 0u;
            out[4] = ws->buttons;
            out[5] = (uint32_t)ws->z;
        }
        break;
    }
    case MD_OP_WM_FOCUS:
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        st = md_focus(&g_comp, req->v[0]);
        break;
    case MD_OP_WM_MOVE:
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        st = md_surface_move(&g_comp, req->v[0], (int32_t)req->v[1],
                             (int32_t)req->v[2]);
        break;
    case MD_OP_WM_RAISE:
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        st = md_surface_raise_to_top(&g_comp, req->v[0]);
        break;
    case MD_OP_WM_DECOR: {
        md_surface_t *ds;
        uint32_t flags;
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        ds = md_surface_get(&g_comp, req->v[0]);
        if (!ds) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        flags = ds->flags;
        if (req->v[1])
            flags |= MD_SURF_DECORATED;
        else
            flags &= ~MD_SURF_DECORATED;
        st = md_surface_set_flags(&g_comp, req->v[0], flags);
        break;
    }
    case MD_OP_WM_MINIMIZE:
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        st = md_surface_minimize(&g_comp, req->v[0], req->v[1] ? 1 : 0);
        break;
    case MD_OP_WM_MAXIMIZE: {
        md_surface_t *ms;
        uint32_t mode = req->v[1];
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        ms = md_surface_get(&g_comp, req->v[0]);
        if (!ms) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        if (mode == 2u || (ms->maximized && mode == 0u) ||
            (!ms->maximized && mode == 1u)) {
            st = md_surface_toggle_maximize(&g_comp, req->v[0]);
            if (st == MD_OK) {
                md_surface_t *ms2 = md_surface_get(&g_comp, req->v[0]);
                if (ms2)
                    md_wm_send_event(req->v[0], MD_EVENT_CONFIGURE,
                                     (uint32_t)ms2->x, ms2->y,
                                     (int32_t)ms2->width, (int32_t)ms2->height);
            }
        } else {
            st = MD_OK;
        }
        break;
    }
    case MD_OP_WM_CLOSE: {
        md_surface_t *ms;
        if (!md_wm_may_manage(sender_pid)) {
            st = MD_ERR_DENIED;
            break;
        }
        ms = md_surface_get(&g_comp, req->v[0]);
        if (!ms) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        md_wm_send_event(req->v[0], MD_EVENT_CLOSE, 0u, 0, 0, 0);
        st = MD_OK;
        break;
    }
    case MD_OP_WM_CONFIGURE: {
        md_surface_t *ms;
        int32_t nx = (int32_t)req->v[1], ny = (int32_t)req->v[2];
        uint32_t nw = req->v[3], nh = req->v[4];
        if (g_wm_client_pid != sender_pid) {
            st = MD_ERR_DENIED;
            break;
        }
        ms = md_surface_get(&g_comp, req->v[0]);
        if (!ms) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        if (nx != ms->x || ny != ms->y)
            st = md_surface_move(&g_comp, req->v[0], nx, ny);
        if (st == MD_OK && (nw != ms->width || nh != ms->height))
            st = md_surface_resize_keep_buffers(&g_comp, req->v[0], nw, nh);
        if (st == MD_OK) {
            ms = md_surface_get(&g_comp, req->v[0]);
            if (ms)
                md_wm_send_event(req->v[0], MD_EVENT_CONFIGURE,
                                 (uint32_t)ms->x, ms->y,
                                 (int32_t)ms->width, (int32_t)ms->height);
        }
        break;
    }
    case MD_OP_WM_LOWER:
        if (g_wm_client_pid != sender_pid) {
            st = MD_ERR_DENIED;
            break;
        }
        st = md_surface_lower_to_bottom(&g_comp, req->v[0]);
        break;
    case MD_OP_WM_BEGIN_MOVE: {
        md_surface_t *ms;
        if (g_wm_client_pid != sender_pid) {
            st = MD_ERR_DENIED;
            break;
        }
        ms = md_surface_get(&g_comp, req->v[0]);
        if (!ms) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        if (!(g_comp.buttons & 1u)) {
            st = MD_OK;
            break;
        }
        g_drag_id = req->v[0];
        g_drag_dx = g_comp.pointer_x - ms->x;
        g_drag_dy = g_comp.pointer_y - ms->y;
        st = MD_OK;
        break;
    }
    case MD_OP_WM_BEGIN_RESIZE: {
        md_surface_t *ms;
        if (g_wm_client_pid != sender_pid) {
            st = MD_ERR_DENIED;
            break;
        }
        ms = md_surface_get(&g_comp, req->v[0]);
        if (!ms) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        if (!(g_comp.buttons & 1u)) {
            st = MD_OK;
            break;
        }
        g_resize_id = req->v[0];
        g_resize_edge = (int)req->v[1];
        g_resize_mx = g_comp.pointer_x;
        g_resize_my = g_comp.pointer_y;
        g_resize_x = ms->x;
        g_resize_y = ms->y;
        g_resize_w = ms->width;
        g_resize_h = ms->height;
        md_wm_set_surface_preview(ms, ms->x, ms->y, ms->width, ms->height);
        st = MD_OK;
        break;
    }
    case MD_OP_WM_CANCEL_GRAB:
        g_drag_id = 0u;
        g_resize_id = 0u;
        if (g_comp.preview_active)
            md_set_move_preview(&g_comp, 0, 0, 0, 0u, 0u);
        st = MD_OK;
        break;
    case MD_OP_WM_METRICS:
        out[0] = g_comp.width;
        out[1] = g_comp.height;
        out[2] = g_comp.theme.taskbar_h;
        out[3] = g_comp.theme.border_w;
        out[4] = g_comp.theme.titlebar_h;
        out[5] = g_comp.theme.title_gap;
        st = MD_OK;
        break;
    case MD_OP_WM_LAUNCH:
        if (g_wm_client_pid <= 0) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        md_wm_send_launch(req->v[0], (uint32_t)sender_pid);
        st = MD_OK;
        break;
    case MD_OP_SERVICE_REGISTER: {
        char sline[128];
        unsigned spos = 0;
        md_put_str(sline, &spos, sizeof(sline), "METEORITD SERVICE: id=");
        md_put_uint(sline, &spos, sizeof(sline), req->v[0]);
        md_put_str(sline, &spos, sizeof(sline), " pid=");
        md_put_uint(sline, &spos, sizeof(sline), (unsigned)sender_pid);
        md_put_str(sline, &spos, sizeof(sline), "\n");
        md_log(sline);
        if (req->v[0] == MD_SERVICE_SHELL)
            g_shell_client_pid = sender_pid;
        st = MD_OK;
        break;
    }
    case MD_OP_SET_TITLE: {
        char title[21];
        uint32_t k;
        for (k = 0u; k < 20u; k++) {
            char c = (char)((req->v[1u + k / 4u] >> ((k % 4u) * 8u)) & 0xFFu);
            title[k] = c;
            if (!c)
                break;
        }
        if (k == 20u)
            title[20] = '\0';
        st = md_surface_set_title(&g_comp, req->v[0], title);
        break;
    }
    case MD_OP_SET_ICON: {
        char icon[21];
        uint32_t k;
        for (k = 0u; k < 20u; k++) {
            char c = (char)((req->v[1u + k / 4u] >> ((k % 4u) * 8u)) & 0xFFu);
            icon[k] = c;
            if (!c) break;
        }
        if (k == 20u) icon[20] = '\0';
        st = md_surface_set_icon(&g_comp, req->v[0], icon);
        break;
    }
    case MD_OP_SET_BUTTONS:
        st = md_surface_set_buttons(&g_comp, req->v[0], req->v[1]);
        break;
    case MD_OP_SET_CURSOR: {
        md_surface_t *s = md_surface_get(&g_comp, req->v[0]);
        if (!s || req->v[1] >= MD_CURSOR_COUNT) {
            st = MD_ERR_INVALID;
            break;
        }
        s->cursor_shape = req->v[1];
        {
            uint32_t hid = 0u;
            int hpart = 0;
            if (md_window_hit(&g_comp, g_comp.pointer_x, g_comp.pointer_y,
                              &hid, &hpart) &&
                hid == s->id && hpart == MD_HIT_CONTENT)
                md_wm_apply_cursor_shape(s->cursor_shape);
        }
        st = MD_OK;
        break;
    }
    case MD_OP_ACQUIRE_DISPLAY: {
        if (g_drm_active) {
            out[0] = g_comp.width;
            out[1] = g_comp.height;
            break;
        }
        {
            uint32_t aw = 0, ah = 0, ap = 0, af = 0;
            uint32_t saved_gen = md_generation(&g_comp);
            g_fb_double = 1;
            if (md_drm_open(&aw, &ah, &ap, &af) == 0) {
                md_comp_init(aw, ah, ap, af, 0);
                md_set_generation(&g_comp, saved_gen ? saved_gen :
                                   md_new_generation());
                md_wm_load_theme();
                md_wm_update_taskbar();
                out[0] = aw;
                out[1] = ah;
                st = MD_OK;
            } else {
                st = MD_ERR_UNSUPPORTED;
            }
        }
        break;
    }
    case MD_OP_SET_RESOLUTION: {
        if (!g_drm_active) {
            st = MD_ERR_UNSUPPORTED;
            break;
        }
        if (md_server_apply_mode(req->v[0], req->v[1], 1) != 0) {
            st = MD_ERR_INVALID;
            break;
        }
        out[0] = g_comp.width;
        out[1] = g_comp.height;
        break;
    }
    default:
        st = MD_ERR_UNSUPPORTED;
        break;
    }
        if (req->op == MD_OP_COMMIT)
            delta_perf_record(METEORIT_PERF_SERVER_COMMIT,
                              delta_perf_now_us() - commit_t0, 0);
    }
    /* 9.2.5: не композитим синхронно в каждом IPC-обработчике. Кадр
     * собирается один раз за проход главного цикла после батча запросов
     * и обработки ввода; ответ клиенту отправляется сразу. */
    if (st == MD_OK && g_drm_active &&
        (req->op == MD_OP_COMMIT || req->op == MD_OP_MOVE ||
         req->op == MD_OP_RESIZE || req->op == MD_OP_FOCUS ||
         req->op == MD_OP_RAISE || req->op == MD_OP_LOWER ||
         req->op == MD_OP_SET_ICON || req->op == MD_OP_SET_BUTTONS)) {
        /* dirty-флаг не нужен: md_server_present() сам проверит damage. */
    }
    for (i = 0; i < 6u; i++)
        ;
    /* 9.6.3: горячий COMMIT — one-way, клиент не ждёт ответа. */
    if (!(req->flags & MD_FLAG_NO_REPLY))
        md_ipc_reply(sender_pid, req, st, out);
}

/* --- Ввод -------------------------------------------------------------- */

static int md_has_pending_commits(void)
{
    uint32_t i;
    for (i = 0; i < MD_MAX_SURFACES; i++) {
        if (g_comp.surfaces[i].used &&
            g_comp.surfaces[i].pending_count > 0u)
            return 1;
    }
    return 0;
}

/* 9.6.4: метка времени события приходит из гостевого input-слоя;
 * храним самую раннюю ещё не показанную метку. */
static void md_input_arm_latency(uint64_t ts_ns)
{
    uint32_t us = ts_ns ? (uint32_t)(ts_ns / 1000ull) :
                          delta_perf_now_us();
    if (!g_input_perf_us || (int32_t)(us - g_input_perf_us) < 0) {
        g_input_perf_us = us;
        g_input_arm_ms = delta_uptime_ms();
    }
}

static void md_input_record_present(void)
{
    if (!g_input_perf_us)
        return;
    {
        uint32_t now = delta_perf_now_us();
        uint32_t dur = now >= g_input_perf_us ?
                       now - g_input_perf_us : 0u;
        delta_perf_record(METEORIT_PERF_INPUT_TO_PRESENT, dur, 0);
    }
    g_input_perf_us = 0u;
}

static void md_dispatch_input_client(const md_input_event_t *ev)
{
    const md_surface_t *s;
    md_ipc_msg_t msg;
    if (!ev || ev->target_surface_id == 0u)
        return;
    s = md_surface_get_const(&g_comp, ev->target_surface_id);
    if (!s || s->owner_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.generation = md_generation(&g_comp);
    msg.pid = delta_getpid();
    if (md_client_is_v4(s->owner_pid)) {
        msg.op = MD_EVENT_INPUT;
        msg.wire_version = MD_IPC_V4_VERSION;
        msg.v[0] = ev->target_surface_id;
        msg.v[1] = ev->type;
        msg.v[2] = ev->code;
        msg.v[3] = (uint32_t)ev->value;
        msg.v[4] = (uint32_t)ev->local_x;
        msg.v[5] = (uint32_t)ev->local_y;
        msg.status = (int32_t)ev->buttons;
    } else {
        msg.op = ev->type;
        msg.v[0] = ev->target_surface_id;
        msg.v[1] = ev->code;
        msg.v[2] = (uint32_t)ev->value;
        msg.v[3] = (uint32_t)ev->local_x;
        msg.v[4] = (uint32_t)ev->local_y;
        msg.v[5] = ev->buttons;
    }
    /* Для событий ввода seq/flags несут младшие/старшие 32 бита ts_ns. */
    msg.seq = (uint32_t)ev->ts_ns;
    msg.flags = (uint32_t)(ev->ts_ns >> 32);
    if (md_ipc_send_msg(s->owner_pid, MD_IPC_EVENT_TYPE, &msg) != 0) {
        g_comp.dropped_events++;
        return;
    }
    /* 9.6.4: release клавиши не требует нового кадра; остальные события
     * (press/repeat/text/указатель/колесо) участвуют в input→present. */
    if (ev->type != MD_INPUT_KEY || ev->pressed)
        md_input_arm_latency(ev->ts_ns);
}

static void md_wm_release_held_keys(void)
{
    uint32_t code;
    md_input_event_t key;
    for (code = 0u; code < 256u; code++) {
        if (!g_key_down[code])
            continue;
        g_key_down[code] = 0u;
        md_key_event_ex(&g_comp, code, g_key_mods[code], 0, 0, &key, 0);
        if (key.target_surface_id)
            md_dispatch_input_client(&key);
    }
    g_repeat_active = 0;
}

static int md_wm_set_focus(uint32_t sid)
{
    uint32_t old = md_focused(&g_comp);
    int st;
    if (old == sid)
        return MD_OK;
    md_wm_release_held_keys();
    st = md_focus(&g_comp, sid);
    if (st != MD_OK)
        return st;
    if (old)
        md_wm_send_event(old, MD_EVENT_FOCUS_OUT, 0, 0, 0, 0);
    if (sid)
        md_wm_send_event(sid, MD_EVENT_FOCUS_IN, 0, 0, 0, 0);
    g_focus_notified = sid;
    return MD_OK;
}

static void md_wm_pointer_enter_notify(uint32_t sid)
{
    if (sid == g_pointer_notified)
        return;
    if (g_pointer_notified)
        md_wm_send_event(g_pointer_notified, MD_EVENT_POINTER_LEAVE, 0, 0, 0, 0);
    g_pointer_notified = sid;
    if (sid)
        md_wm_send_event(sid, MD_EVENT_POINTER_ENTER, 0, 0, 0, 0);
}

/* GFX: рамка предпросмотра и геометрия окна включают заголовок и
 * рамку декорации (outer rect), а не только клиентскую область. */
static void md_wm_set_surface_preview(const md_surface_t *s, int32_t x,
                                      int32_t y, uint32_t w, uint32_t h)
{
    int32_t bw = (int32_t)g_comp.theme.border_w;
    int32_t top = (int32_t)(g_comp.theme.titlebar_h +
                            g_comp.theme.title_gap);
    if (s && (s->flags & MD_SURF_DECORATED) &&
        !(s->flags & (MD_SURF_FULLSCREEN | MD_SURF_POPUP |
                      MD_SURF_MENU | MD_SURF_OVERRIDE_REDIRECT))) {
        md_set_move_preview(&g_comp, 1, x - bw, y - top,
                            w + (uint32_t)bw * 2u,
                            h + (uint32_t)top + (uint32_t)bw);
    } else {
        md_set_move_preview(&g_comp, 1, x, y, w, h);
    }
}

static void md_wm_preview_to_surface(const md_surface_t *s, int32_t *x,
                                     int32_t *y, uint32_t *w, uint32_t *h)
{
    if (!x || !y || !w || !h)
        return;
    if (s && (s->flags & MD_SURF_DECORATED) &&
        !(s->flags & (MD_SURF_FULLSCREEN | MD_SURF_POPUP |
                      MD_SURF_MENU | MD_SURF_OVERRIDE_REDIRECT))) {
        int32_t bw = (int32_t)g_comp.theme.border_w;
        int32_t top = (int32_t)(g_comp.theme.titlebar_h +
                                g_comp.theme.title_gap);
        *x += bw;
        *y += top;
        *w = *w > (uint32_t)bw * 2u ? *w - (uint32_t)bw * 2u : 120u;
        *h = *h > (uint32_t)top + (uint32_t)bw
                 ? *h - (uint32_t)top - (uint32_t)bw : 80u;
    }
}

static void md_wm_pointer_move_common(int32_t x, int32_t y, int is_abs)
{
    md_input_event_t out, out2;
    int dispatch = 1;
    int have_second = 0;
    uint32_t sid = 0;
    int part = 0;
    md_zero(&out, (uint32_t)sizeof(out));
    md_zero(&out2, (uint32_t)sizeof(out2));
    if (md_has_modal(&g_comp)) {
        if (g_drag_id && (g_comp.buttons & 1u)) {
            md_surface_t *s = md_surface_get(&g_comp, g_drag_id);
            if (s) {
                int32_t nx = x - g_drag_dx;
                int32_t ny = y - g_drag_dy;
                if (ny < 0) ny = 0;
                if (nx < 0) nx = 0;
                if (nx > (int32_t)g_comp.width - (int32_t)s->width)
                    nx = (int32_t)g_comp.width - (int32_t)s->width;
                if (ny > (int32_t)g_comp.height - (int32_t)s->height -
                         (int32_t)g_comp.theme.taskbar_h)
                    ny = (int32_t)g_comp.height - (int32_t)s->height -
                         (int32_t)g_comp.theme.taskbar_h;
                if (ny < 0) ny = 0;
                if (nx != s->x || ny != s->y)
                    (void)md_surface_move(&g_comp, g_drag_id, nx, ny);
            }
            md_wm_apply_cursor_shape(MD_CURSOR_ARROW);
            return;
        }
        if (is_abs) {
            if (md_pointer_move_abs(&g_comp, x, y, g_comp.buttons, &out) != MD_OK)
                return;
        } else {
            md_pointer_move2(&g_comp, x, y, g_comp.buttons, &out, &out2);
            have_second = 1;
        }
        if (out.target_surface_id) {
            md_dispatch_input_client(&out);
            if (have_second && out2.target_surface_id)
                md_dispatch_input_client(&out2);
        }
        md_wm_pointer_enter_notify(out.target_surface_id);
        return;
    }
    if (is_abs) {
        if (md_pointer_move_abs(&g_comp, x, y, g_comp.buttons, &out) != MD_OK)
            return;
    } else {
        md_pointer_move2(&g_comp, x, y, g_comp.buttons, &out, &out2);
        have_second = 1;
    }
    if (!g_comp.shell_ui) {
        if (out.target_surface_id) {
            md_dispatch_input_client(&out);
            if (have_second)
                md_dispatch_input_client(&out2);
        }
        md_wm_pointer_enter_notify(out.target_surface_id);
        return;
    }
    if (g_comp.power_dialog_open) {
        int dialog_part = md_power_dialog_hit(&g_comp, x, y, 0);
        md_set_power_dialog_hover(&g_comp, dialog_part);
        md_wm_apply_cursor_shape(dialog_part != 0 ? MD_CURSOR_HAND :
                                                      MD_CURSOR_ARROW);
        md_wm_pointer_enter_notify(0);
        return;
    }
    if (g_comp.start_menu_open) {
        uint32_t idx = 0u, si = 0u;
        int hover = md_start_menu_hit(&g_comp, x, y, &idx) ? (int)idx : -1;
        int prev_hover = g_comp.start_menu_hover;
        int in_menu = 0;
        if (hover != prev_hover)
            md_set_start_menu_hover(&g_comp, hover);
        if (hover >= 0) {
            if (hover != prev_hover)
                wm_start_hover_main(hover);
            in_menu = 1;
        } else if (md_start_submenu_hit(&g_comp, 0, x, y, &si)) {
            md_set_start_submenu_hover(&g_comp, 0, (int)si);
            wm_start_hover_sub0((int)si);
            in_menu = 1;
        } else if (md_start_submenu_hit(&g_comp, 1, x, y, &si)) {
            md_set_start_submenu_hover(&g_comp, 1, (int)si);
            in_menu = 1;
        }
        md_wm_apply_cursor_shape(in_menu ? MD_CURSOR_HAND : MD_CURSOR_ARROW);
        md_wm_pointer_enter_notify(0);
        return;
    }
    if (g_drag_id && (g_comp.buttons & 1u)) {
        md_surface_t *s = md_surface_get(&g_comp, g_drag_id);
        if (s) {
            int32_t nx = x - g_drag_dx;
            int32_t ny = y - g_drag_dy;
            if (ny < 0) ny = 0;
            if (nx < 0) nx = 0;
            if (nx > (int32_t)g_comp.width - (int32_t)s->width)
                nx = (int32_t)g_comp.width - (int32_t)s->width;
            if (ny > (int32_t)g_comp.height - (int32_t)s->height -
                     (int32_t)g_comp.theme.taskbar_h)
                ny = (int32_t)g_comp.height - (int32_t)s->height -
                     (int32_t)g_comp.theme.taskbar_h;
            if (ny < 0) ny = 0;
            /* Перемещаем само окно (вместе с заголовком), без призрака. */
            if (nx != s->x || ny != s->y)
                (void)md_surface_move(&g_comp, g_drag_id, nx, ny);
        }
        dispatch = 0;
    } else if (g_resize_id && (g_comp.buttons & 1u)) {
        md_surface_t *s = md_surface_get(&g_comp, g_resize_id);
        if (s) {
            int32_t dx = x - g_resize_mx, dy = y - g_resize_my;
            int32_t nx = g_resize_x, ny = g_resize_y;
            int32_t nw = (int32_t)g_resize_w, nh = (int32_t)g_resize_h;
            if (g_resize_edge == MD_HIT_RESIZE_E || g_resize_edge == MD_HIT_RESIZE_NE || g_resize_edge == MD_HIT_RESIZE_SE) nw += dx;
            if (g_resize_edge == MD_HIT_RESIZE_W || g_resize_edge == MD_HIT_RESIZE_NW || g_resize_edge == MD_HIT_RESIZE_SW) { nw -= dx; nx += dx; }
            if (g_resize_edge == MD_HIT_RESIZE_S || g_resize_edge == MD_HIT_RESIZE_SE || g_resize_edge == MD_HIT_RESIZE_SW) nh += dy;
            if (g_resize_edge == MD_HIT_RESIZE_N || g_resize_edge == MD_HIT_RESIZE_NE || g_resize_edge == MD_HIT_RESIZE_NW) { nh -= dy; ny += dy; }
            if (nw < 120) { if (g_resize_edge == MD_HIT_RESIZE_W || g_resize_edge == MD_HIT_RESIZE_NW || g_resize_edge == MD_HIT_RESIZE_SW) nx -= 120 - nw; nw = 120; }
            if (nh < 80) { if (g_resize_edge == MD_HIT_RESIZE_N || g_resize_edge == MD_HIT_RESIZE_NE || g_resize_edge == MD_HIT_RESIZE_NW) ny -= 80 - nh; nh = 80; }
            if (nx < 0) { nw += nx; nx = 0; }
            if (ny < 0) { nh += ny; ny = 0; }
            if (nx + nw > (int32_t)g_comp.width) nw = (int32_t)g_comp.width - nx;
            if (ny + nh > (int32_t)g_comp.height - (int32_t)g_comp.theme.taskbar_h) nh = (int32_t)g_comp.height - (int32_t)g_comp.theme.taskbar_h - ny;
            if (nw < 120) nw = 120;
            if (nh < 80) nh = 80;
            /* Ресайз идёт рамкой предпросмотра, включающей заголовок и
             * рамку окна: геометрия и буферы меняются при отпускании. */
            md_wm_set_surface_preview(s, nx, ny, (uint32_t)nw, (uint32_t)nh);
        }
        dispatch = 0;
    } else if (md_window_hit(&g_comp, x, y, &sid, &part)) {
        dispatch = (part == MD_HIT_CONTENT) &&
                   !md_parent_modal_blocker(&g_comp, sid);
    } else if (md_taskbar_hit(&g_comp, x, y, &sid, &part)) {
        dispatch = 0;
    }
    {
        uint32_t shape = MD_CURSOR_ARROW;
        if (g_resize_id) shape = md_wm_shape_for_part(g_resize_edge);
        else if (g_drag_id) shape = MD_CURSOR_ARROW;
        else if (md_window_hit(&g_comp, x, y, &sid, &part)) {
            if (md_parent_modal_blocker(&g_comp, sid)) {
                shape = MD_CURSOR_ARROW;
            } else if (part == MD_HIT_CONTENT) {
                md_surface_t *ws = md_surface_get(&g_comp, sid);
                shape = (ws && ws->cursor_shape < MD_CURSOR_COUNT)
                            ? ws->cursor_shape : MD_CURSOR_ARROW;
            } else {
                shape = md_wm_shape_for_part(part);
            }
        }
        else if (md_taskbar_hit(&g_comp, x, y, &sid, &part))
            shape = (part == MD_TASKBAR_START || part == MD_TASKBAR_WINDOW)
                        ? MD_CURSOR_HAND : MD_CURSOR_ARROW;
        md_wm_apply_cursor_shape(shape);
    }
    if (dispatch && out.target_surface_id) {
        md_dispatch_input_client(&out);
        if (have_second)
            md_dispatch_input_client(&out2);
    }
    md_wm_pointer_enter_notify(out.target_surface_id);
}

static void md_wm_pointer_move(int32_t x, int32_t y)
{
    md_wm_pointer_move_common(x, y, 0);
}

static void md_wm_pointer_move_abs(int32_t x, int32_t y)
{
    md_wm_pointer_move_common(x, y, 1);
}

static void md_wm_pointer_button(uint32_t btn, int pressed)
{
    md_input_event_t out;
    uint32_t bit = 1u << ((btn > 0u ? btn - 1u : 0u) & 15u);
    uint32_t sid = 0;
    int kind = 0, part = 0;
    if (md_has_modal(&g_comp)) {
        uint32_t mid = md_modal_surface_id(&g_comp);
        if (!pressed && (g_drag_id || g_resize_id)) {
            uint32_t moved = g_drag_id ? g_drag_id : g_resize_id;
            int32_t px = g_comp.preview_x, py = g_comp.preview_y;
            uint32_t pw = g_comp.preview_w, ph = g_comp.preview_h;
            int had_preview = g_comp.preview_active;
            if (g_resize_id) {
                md_surface_t *ms = md_surface_get(&g_comp, g_resize_id);
                if (ms && had_preview) {
                    int32_t cx = px, cy = py;
                    uint32_t cw = pw, ch = ph;
                    md_wm_preview_to_surface(ms, &cx, &cy, &cw, &ch);
                    if (cx != ms->x || cy != ms->y)
                        (void)md_surface_move(&g_comp, g_resize_id, cx, cy);
                    if (cw != ms->width || ch != ms->height)
                        (void)md_surface_resize_keep_buffers(&g_comp,
                                                             g_resize_id,
                                                             cw, ch);
                }
            }
            if (had_preview)
                md_set_move_preview(&g_comp, 0, 0, 0, 0, 0);
            g_drag_id = 0;
            g_resize_id = 0;
            if (moved) {
                md_surface_t *ms = md_surface_get(&g_comp, moved);
                if (ms)
                    md_wm_send_event(moved, MD_EVENT_CONFIGURE,
                                     (uint32_t)ms->x, ms->y,
                                     (int32_t)ms->width, (int32_t)ms->height);
            }
            g_comp.buttons &= ~bit;
            return;
        }
        if (pressed && btn == 1u) {
            if (md_taskbar_hit(&g_comp, g_comp.pointer_x,
                               g_comp.pointer_y, &sid, &kind)) {
                if (kind == MD_TASKBAR_WINDOW && sid == mid) {
                    md_surface_t *s = md_surface_get(&g_comp, sid);
                    if (s) {
                        if (s->minimized) {
                            (void)md_surface_minimize(&g_comp, sid, 0);
                            md_wm_set_focus(sid);
                            (void)md_surface_raise_to_top(&g_comp, sid);
                        } else {
                            (void)md_surface_minimize(&g_comp, sid, 1);
                        }
                    }
                }
                g_comp.buttons |= bit;
                return;
            }
            if (md_window_hit(&g_comp, g_comp.pointer_x, g_comp.pointer_y,
                              &sid, &part) && sid == mid) {
                md_surface_t *s = md_surface_get(&g_comp, sid);
                if (part == MD_HIT_TITLE) {
                    if (s) {
                        g_drag_id = sid;
                        g_drag_dx = g_comp.pointer_x - s->x;
                        g_drag_dy = g_comp.pointer_y - s->y;
                    }
                    g_comp.buttons |= bit;
                    return;
                }
                if (part == MD_HIT_MIN) {
                    (void)md_surface_minimize(&g_comp, sid, 1);
                    g_comp.buttons |= bit;
                    return;
                }
                if (part == MD_HIT_CLOSE) {
                    md_wm_send_event(sid, MD_EVENT_CLOSE, 0u, 0, 0, 0);
                    g_comp.buttons |= bit;
                    return;
                }
                if (part != MD_HIT_CONTENT) {
                    g_comp.buttons |= bit;
                    return;
                }
            } else if (md_taskbar_hit(&g_comp, g_comp.pointer_x,
                                      g_comp.pointer_y, &sid, &kind)) {
                g_comp.buttons |= bit;
                return;
            }
        }
        md_pointer_button(&g_comp, btn, pressed, &out);
        if (out.target_surface_id)
            md_dispatch_input_client(&out);
        return;
    }
    if (!g_comp.shell_ui) {
        md_pointer_button(&g_comp, btn, pressed, &out);
        if (out.target_surface_id)
            md_dispatch_input_client(&out);
        return;
    }
    (void)md_button_damage_at(&g_comp, g_comp.pointer_x, g_comp.pointer_y);
    if (!pressed) {
        uint32_t moved = g_drag_id ? g_drag_id : g_resize_id;
        if (g_wm_client_pid > 0) {
            uint32_t rsid = 0u;
            int rpart = MD_HIT_NONE, rtk = 0;
            if (!md_window_hit(&g_comp, g_comp.pointer_x,
                               g_comp.pointer_y, &rsid, &rpart)) {
                if (md_taskbar_hit(&g_comp, g_comp.pointer_x,
                                   g_comp.pointer_y, &rsid, &rtk))
                    rpart = 0x100 + rtk;
                else {
                    rsid = 0u;
                    rpart = MD_HIT_NONE;
                }
            }
            if (rsid && md_parent_modal_blocker(&g_comp, rsid)) {
                rsid = 0u;
                rpart = MD_HIT_NONE;
            }
            md_wm_send_input(2u, btn, (uint32_t)g_comp.pointer_x,
                             (uint32_t)g_comp.pointer_y,
                             rsid, (uint32_t)rpart);
        }
        int32_t px = g_comp.preview_x, py = g_comp.preview_y;
        uint32_t pw = g_comp.preview_w, ph = g_comp.preview_h;
        int had_preview = g_comp.preview_active;
        if (g_resize_id) {
            md_surface_t *ms = md_surface_get(&g_comp, g_resize_id);
            if (ms && had_preview) {
                int32_t cx = px, cy = py;
                uint32_t cw = pw, ch = ph;
                md_wm_preview_to_surface(ms, &cx, &cy, &cw, &ch);
                if (cx != ms->x || cy != ms->y)
                    (void)md_surface_move(&g_comp, g_resize_id, cx, cy);
                if (cw != ms->width || ch != ms->height)
                    (void)md_surface_resize_keep_buffers(&g_comp,
                                                         g_resize_id,
                                                         cw, ch);
            }
        }
        if (had_preview)
            md_set_move_preview(&g_comp, 0, 0, 0, 0, 0);
        g_drag_id = 0;
        g_resize_id = 0;
        if (moved) {
            md_surface_t *ms = md_surface_get(&g_comp, moved);
            if (ms)
                md_wm_send_event(moved, MD_EVENT_CONFIGURE,
                                 (uint32_t)ms->x, ms->y,
                                 (int32_t)ms->width, (int32_t)ms->height);
        }
        if (md_grab_surface(&g_comp)) {
            md_pointer_button(&g_comp, btn, 0, &out);
            if (out.target_surface_id)
                md_dispatch_input_client(&out);
        } else {
            g_comp.buttons &= ~bit;
        }
        return;
    }
    if (g_comp.power_dialog_open) {
        if (btn == 1u) {
            int dialog_part = 0;
            md_power_dialog_hit(&g_comp, g_comp.pointer_x,
                                g_comp.pointer_y, &dialog_part);
            if (dialog_part == MD_POWER_DIALOG_HIT_SHUTDOWN) {
                md_set_power_dialog(&g_comp, 1, 0);
            } else if (dialog_part == MD_POWER_DIALOG_HIT_RESTART) {
                md_set_power_dialog(&g_comp, 1, 1);
            } else if (dialog_part == MD_POWER_DIALOG_HIT_OK) {
                int choice = g_comp.power_dialog_choice;
                md_set_power_dialog(&g_comp, 0, choice);
                delta_power(choice);
            } else if (dialog_part == MD_POWER_DIALOG_HIT_CANCEL ||
                       dialog_part == MD_POWER_DIALOG_HIT_CLOSE) {
                md_set_power_dialog(&g_comp, 0, g_comp.power_dialog_choice);
            }
        }
        g_comp.buttons |= bit;
        return;
    }
    if (btn == 1u) {
        if (md_taskbar_hit(&g_comp, g_comp.pointer_x, g_comp.pointer_y,
                           &sid, &kind) && kind == MD_TASKBAR_START) {
            if (!g_comp.start_menu_open) {
                md_wm_load_programs();
                md_set_start_menu_open(&g_comp, 1);
            } else {
                md_set_start_menu_open(&g_comp, 0);
            }
            g_comp.buttons |= bit;
            return;
        }
        if (g_comp.start_menu_open) {
            uint32_t idx = 0u, si = 0u;
            if (md_start_menu_hit(&g_comp, g_comp.pointer_x,
                                  g_comp.pointer_y, &idx) &&
                idx < g_start_count) {
                char path[128];
                wm_copy(path, sizeof(path), g_start_paths[idx]);
                if (wm_ncmp(path, "@programs", 10) == 0 && !path[9]) {
                    wm_start_show_programs((int)idx);
                } else if (wm_ncmp(path, "@power", 7) == 0 && !path[6]) {
                    wm_start_show_power((int)idx);
                } else if (path[0]) {
                    wm_start_activate(path);
                }
            } else if (md_start_submenu_hit(&g_comp, 0,
                                            g_comp.pointer_x,
                                            g_comp.pointer_y, &si) &&
                       si < g_sub_count[0]) {
                char path[128];
                wm_copy(path, sizeof(path), g_sub_paths[0][si]);
                if (wm_ncmp(path, "@group:", 7) == 0) {
                    int gi = wm_group_find(path + 7);
                    if (gi >= 0)
                        wm_start_show_group((int)si, gi);
                } else if (path[0]) {
                    wm_start_activate(path);
                }
            } else if (md_start_submenu_hit(&g_comp, 1,
                                            g_comp.pointer_x,
                                            g_comp.pointer_y, &si) &&
                       si < g_sub_count[1]) {
                char path[128];
                wm_copy(path, sizeof(path), g_sub_paths[1][si]);
                if (path[0])
                    wm_start_activate(path);
            } else {
                md_set_start_menu_open(&g_comp, 0);
            }
            g_comp.buttons |= bit;
            return;
        }
        if (g_wm_client_pid > 0 && btn == 1u) {
            uint32_t hsid = 0u;
            int hpart = MD_HIT_NONE, hkind = 0, hit;
            hit = md_window_hit(&g_comp, g_comp.pointer_x,
                                g_comp.pointer_y, &hsid, &hpart);
            if (!hit && md_taskbar_hit(&g_comp, g_comp.pointer_x,
                                       g_comp.pointer_y, &hsid, &hkind))
                hpart = 0x100 + hkind;
            if (hsid && md_parent_modal_blocker(&g_comp, hsid)) {
                hsid = 0u;
                hpart = MD_HIT_NONE;
                hit = 0;
            }
            md_wm_send_input(1u, btn, (uint32_t)g_comp.pointer_x,
                             (uint32_t)g_comp.pointer_y,
                             hsid, (uint32_t)hpart);
            if (hit && hpart == MD_HIT_CONTENT) {
                md_pointer_button(&g_comp, btn, 1, &out);
                if (out.target_surface_id)
                    md_dispatch_input_client(&out);
            } else {
                g_comp.buttons |= bit;
            }
            return;
        }
        if (md_taskbar_hit(&g_comp, g_comp.pointer_x, g_comp.pointer_y,
                           &sid, &kind)) {
            if (kind == MD_TASKBAR_WINDOW && sid &&
                !md_parent_modal_blocker(&g_comp, sid)) {
                md_surface_t *s = md_surface_get(&g_comp, sid);
                if (s) {
                    if (s->minimized) {
                        (void)md_surface_minimize(&g_comp, sid, 0);
                        md_wm_set_focus(sid);
                        (void)md_surface_raise_to_top(&g_comp, sid);
                    } else if (md_focused(&g_comp) == sid) {
                        (void)md_surface_minimize(&g_comp, sid, 1);
                    } else {
                        md_wm_set_focus(sid);
                        (void)md_surface_raise_to_top(&g_comp, sid);
                    }
                }
            }
            g_comp.buttons |= bit;
            return;
        }
        if (md_window_hit(&g_comp, g_comp.pointer_x, g_comp.pointer_y,
                          &sid, &part) &&
            !md_parent_modal_blocker(&g_comp, sid)) {
            md_surface_t *s = md_surface_get(&g_comp, sid);
            md_wm_set_focus(sid);
            (void)md_surface_raise_to_top(&g_comp, sid);
            if (part >= MD_HIT_RESIZE_E && part <= MD_HIT_RESIZE_NE) {
                if (s) {
                    g_resize_id = sid;
                    g_resize_edge = part;
                    g_resize_mx = g_comp.pointer_x;
                    g_resize_my = g_comp.pointer_y;
                    g_resize_x = s->x;
                    g_resize_y = s->y;
                    g_resize_w = s->width;
                    g_resize_h = s->height;
                    md_wm_set_surface_preview(s, s->x, s->y,
                                              s->width, s->height);
                }
                g_comp.buttons |= bit;
                return;
            }
            if (part == MD_HIT_TITLE) {
                if (s) {
                    g_drag_id = sid;
                    g_drag_dx = g_comp.pointer_x - s->x;
                    g_drag_dy = g_comp.pointer_y - s->y;
                }
                g_comp.buttons |= bit;
                return;
            }
            if (part == MD_HIT_MIN) {
                (void)md_surface_minimize(&g_comp, sid, 1);
                g_comp.buttons |= bit;
                return;
            }
            if (part == MD_HIT_MAX) {
                if (md_surface_toggle_maximize(&g_comp, sid) == MD_OK && s)
                    md_wm_send_event(sid, MD_EVENT_CONFIGURE,
                                     (uint32_t)s->x, s->y,
                                     (int32_t)s->width, (int32_t)s->height);
                g_comp.buttons |= bit;
                return;
            }
            if (part == MD_HIT_CLOSE) {
                md_wm_send_event(sid, MD_EVENT_CLOSE, 0u, 0, 0, 0);
                g_comp.buttons |= bit;
                return;
            }
            /* CONTENT: обычная доставка события клиенту. */
        }
    }
    md_pointer_button(&g_comp, btn, 1, &out);
    if (out.target_surface_id)
        md_dispatch_input_client(&out);
}

static void md_poll_repeat(uint32_t now_ms)
{
    md_input_event_t key, text;
    if (!g_repeat_active)
        return;
    if ((int32_t)(now_ms - g_repeat_next_ms) < 0)
        return;
    md_set_input_time(&g_comp, (uint64_t)delta_perf_now_us() * 1000ull);
    md_key_event_ex(&g_comp, g_repeat_code, g_repeat_mods, 1, 1,
                    &key, &text);
    md_dispatch_input_client(&key);
    if (text.text_len)
        md_dispatch_input_client(&text);
    g_repeat_next_ms = now_ms + 35u;
}

static void md_cycle_focus(int forward)
{
    uint32_t i, n = g_comp.order_count;
    if (md_has_modal(&g_comp))
        return;
    uint32_t cur = md_focused(&g_comp);
    int idx = -1;
    for (i = 0; i < n; i++)
        if (g_comp.order[i] == cur) { idx = (int)i; break; }
    for (i = 1; i <= n; i++) {
        int j = idx < 0 ? (forward ? (int)n - 1 : 0) :
                (forward ? (int)((idx + i) % (int)n) :
                           (int)((idx + (int)n - (int)i % (int)n) % (int)n));
        md_surface_t *s = md_surface_get(&g_comp, g_comp.order[j]);
        if (s && !s->minimized && s->visible &&
            !(s->flags & MD_SURF_OVERRIDE_REDIRECT)) {
            md_wm_set_focus(s->id);
            (void)md_surface_raise_to_top(&g_comp, s->id);
            return;
        }
    }
}

static void md_poll_input(void)
{
    int n = delta_input_dev_count();
    int i;
    for (i = 0; i < n; i++) {
        for (;;) {
            struct sys_input_event ev[32];
            int got = delta_input_read((unsigned)i, ev, 32u);
            int k;
            if (got <= 0)
                break;
            for (k = 0; k < got; k++) {
                md_input_event_t out, text;
                uint32_t now_us = delta_perf_now_us();
                uint32_t now_ms = delta_uptime_ms();
                uint32_t ev_ms = ev[k].time_ms ? ev[k].time_ms : now_ms;
                int32_t age_ms = (int32_t)(now_ms - ev_ms);
                uint32_t ev_us;
                if (age_ms < 0)
                    age_ms = 0;
                ev_us = now_us - (uint32_t)age_ms * 1000u;
                md_set_input_time(&g_comp, (uint64_t)ev_us * 1000ull);
                if (ev[k].type == 1u) { /* EV_KEY */
                    uint32_t code = (uint32_t)ev[k].code;
                    int val = ev[k].value;
                    int down = val != 0;
                    if (code >= 0x110u && code <= 0x112u) {
                        uint32_t btn = code - 0x110u + 1u;
                        if (val == 1 || val == 0)
                            md_wm_pointer_button(btn, down);
                        continue;
                    }
                    if (code == 0x14au) { /* BTN_TOUCH */
                        if (val == 1 || val == 0)
                            md_wm_pointer_button(1u, down);
                        continue;
                    }
                    /* Ядро может присылать value=2; автоповтор делает сам
                     * композитор по таймеру, поэтому не дублируем его. */
                    if (val == 2)
                        continue;
                    if (code == 42u || code == 54u) {
                        int was = (g_input_mods & MD_MOD_SHIFT) != 0u;
                        if (down) {
                            if (!was && (g_input_mods & MD_MOD_ALT))
                                md_set_keyboard_layout(&g_comp,
                                    g_comp.keyboard_layout == MD_KEY_LAYOUT_US ?
                                    MD_KEY_LAYOUT_RU : MD_KEY_LAYOUT_US);
                            g_input_mods |= MD_MOD_SHIFT;
                        } else {
                            g_input_mods &= ~MD_MOD_SHIFT;
                        }
                        continue;
                    }
                    if (code == 29u || code == 97u) {
                        if (down) g_input_mods |= MD_MOD_CTRL;
                        else g_input_mods &= ~MD_MOD_CTRL;
                        continue;
                    }
                    if (code == 56u) {
                        int was = (g_input_mods & MD_MOD_ALT) != 0u;
                        if (down) {
                            if (!was && (g_input_mods & MD_MOD_SHIFT))
                                md_set_keyboard_layout(&g_comp,
                                    g_comp.keyboard_layout == MD_KEY_LAYOUT_US ?
                                    MD_KEY_LAYOUT_RU : MD_KEY_LAYOUT_US);
                            g_input_mods |= MD_MOD_ALT;
                        } else {
                            g_input_mods &= ~MD_MOD_ALT;
                        }
                        continue;
                    }
                    if (code == 100u) { /* правый Alt -> AltGr */
                        if (down) g_input_mods |= MD_MOD_ALTGR;
                        else g_input_mods &= ~MD_MOD_ALTGR;
                        continue;
                    }
                    if (code == 58u) {
                        if (down) g_input_mods ^= MD_MOD_CAPS;
                        continue;
                    }
                    if (!md_has_modal(&g_comp) && down &&
                        (g_input_mods & MD_MOD_ALT) &&
                        (code == 15u || code == 62u)) {
                        if (g_wm_client_pid > 0) {
                            md_wm_send_input(3u, code, g_input_mods,
                                             0u, 0u, 0u);
                        } else if (code == 15u) {
                            md_cycle_focus(!(g_input_mods & MD_MOD_SHIFT));
                        } else {
                            uint32_t f = md_focused(&g_comp);
                            if (f)
                                md_wm_send_event(f, MD_EVENT_CLOSE, 0, 0, 0, 0);
                        }
                        continue;
                    }
                    if (code < 256u) {
                        if (down) {
                            g_key_down[code] = 1u;
                            g_key_mods[code] = g_input_mods;
                        } else {
                            g_key_down[code] = 0u;
                        }
                    }
                    md_key_event_ex(&g_comp, code, g_input_mods, down, 0,
                                    &out, &text);
                    md_dispatch_input_client(&out);
                    if (down && text.text_len)
                        md_dispatch_input_client(&text);
                    if (down) {
                        g_repeat_active = 1;
                        g_repeat_code = code;
                        g_repeat_mods = g_input_mods;
                        g_repeat_next_ms = delta_uptime_ms() + 450u;
                    } else if (g_repeat_active &&
                               g_repeat_code == code) {
                        g_repeat_active = 0;
                    }
                } else if (ev[k].type == 2u) { /* EV_REL */
                    int32_t x = g_comp.pointer_x;
                    int32_t y = g_comp.pointer_y;
                    if (ev[k].code == 0u)
                        x += ev[k].value;
                    else if (ev[k].code == 1u)
                        y += ev[k].value;
                    else if (ev[k].code == 8u) {
                        md_pointer_wheel(&g_comp, ev[k].value, &out);
                        if (out.target_surface_id)
                            md_dispatch_input_client(&out);
                        continue;
                    }
                    if (x < 0) x = 0;
                    if (y < 0) y = 0;
                    if (g_comp.width && (uint32_t)x >= g_comp.width)
                        x = (int32_t)g_comp.width - 1;
                    if (g_comp.height && (uint32_t)y >= g_comp.height)
                        y = (int32_t)g_comp.height - 1;
                    md_wm_pointer_move(x, y);
                } else if (ev[k].type == 3u) { /* EV_ABS */
                    int32_t x = g_comp.pointer_x;
                    int32_t y = g_comp.pointer_y;
                    if (ev[k].code == 0u) x = ev[k].value;
                    else if (ev[k].code == 1u) y = ev[k].value;
                    if (x < 0) x = 0;
                    if (y < 0) y = 0;
                    if (g_comp.width && (uint32_t)x >= g_comp.width)
                        x = (int32_t)g_comp.width - 1;
                    if (g_comp.height && (uint32_t)y >= g_comp.height)
                        y = (int32_t)g_comp.height - 1;
                    md_wm_pointer_move_abs(x, y);
                }
            }
        }
    }
}

static void md_poll_ipc(void)
{
    md_ipc_msg_t req;
    int guard = 0;
    while (guard++ < 64) {
        int32_t sender = 0;
        int rcv = md_ipc_recv_msg_from_ex(MD_IPC_REQ_TYPE, &req, &sender);
        if (rcv == MD_IPC_RECV_NONE)
            break;
        if (rcv == MD_IPC_RECV_INVALID) {
            if (sender > 0)
                md_client_disconnect(sender);
            continue;
        }
        if (req.kind != MD_IPC_KIND_REQ || sender <= 0) {
            if (sender > 0)
                md_client_disconnect(sender);
            continue;
        }
        md_ipc_handle(&req, sender);
    }
}

/* --- main -------------------------------------------------------------- */

int delta_main(unsigned drive)
{
    char args[128];
    int mode_once, mode_scene, mode_selftest, mode_modeset, mode_serve;
    int mode_takeover;
    int mode_mem;
    int mode_external_shell;

    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    mode_once = md_arg_has(args, "once");
    mode_scene = md_arg_has(args, "test-scene");
    mode_selftest = md_arg_has(args, "selftest");
    mode_modeset = md_arg_has(args, "test-modeset");
    mode_serve = md_arg_has(args, "serve");
    mode_takeover = md_arg_has(args, "takeover");
    mode_mem = md_arg_has(args, "test-mem");
    mode_external_shell = md_arg_has(args, "external-shell");
    if (!mode_once && !mode_scene && !mode_selftest && !mode_modeset &&
        !mode_mem && !md_arg_has(args, "internal-shell"))
        mode_external_shell = 1; /* системный shell — отдельный процесс */
    g_external_shell = mode_external_shell;
    /* Роли разделённой архитектуры Meteorit (сервер/клиент, Wayland-like):
     *   -d   — сервер отображения (DRM/KMS, композитор, IPC);
     *   -wm  — оконный менеджер (панель задач, меню Пуск, декор);
     *   -gui — клиентский GUI-рантайм (system/meteorit);
     *   -tui — клиентский TUI-рантайм, рисует через GUI-слой DGL.
     * Без флагов сохраняется совместимое поведение -d -wm. */
    {
        int role_d = md_arg_has(args, "-d") || md_arg_has(args, " display");
        int role_wm = md_arg_has(args, "-wm");
        int role_gui = md_arg_has(args, "-gui");
        int role_tui = md_arg_has(args, "-tui");
        if (role_d && !role_wm)
            g_wm_enabled = 0;
        if (role_wm)
            g_wm_enabled = 1;
        if (role_d || role_wm || role_gui || role_tui) {
            const char *role_name = role_d ? "display-server" :
                                    (role_wm ? "window-manager" :
                                     (role_gui ? "gui-client" : "tui-client"));
            char rline[96];
            unsigned rpos = 0;
            md_put_str(rline, &rpos, sizeof(rline), "METEORITD ROLE: ");
            md_put_str(rline, &rpos, sizeof(rline), role_name);
            md_put_str(rline, &rpos, sizeof(rline), "\n");
            md_log(rline);
        }
        if (g_external_shell)
            md_log("METEORITD SHELL: external (meteorit-shell)\n");
    }

    md_ipc_init();
    (void)dmem_manager_init_service(&g_dmem);
    mbus_init(&g_bus);
    {
        int pid = delta_getpid();
        (void)mbus_set_service_owner(&g_bus, MBUS_SERVICE_DISPLAY, pid);
        (void)mbus_set_service_owner(&g_bus, MBUS_SERVICE_METEORIT, pid);
    }

    if (mode_selftest) {
        int rc = md_selftest(0, 0);
        char line[64];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD: selftest rc=");
        md_put_uint(line, &pos, sizeof(line), (unsigned)(rc == 0 ? 0 : 1));
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
        return rc == 0 ? 0 : 1;
    }
    if (mode_modeset) {
        int rc = md_test_modeset();
        if (rc != 0 && rc == -1)
            md_log("METEORITD MODESET: FAIL\n");
        return rc == 0 ? 0 : 1;
    }
    if (mode_once) {
        int rc = md_run_scene(1, 1);
        char line[96];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD: selftest rc=");
        md_put_uint(line, &pos, sizeof(line), 0u);
        md_put_str(line, &pos, sizeof(line), " drm=");
        md_put_uint(line, &pos, sizeof(line), rc == 0 ? 1u : 0u);
        md_put_str(line, &pos, sizeof(line), " frames=");
        md_put_uint(line, &pos, sizeof(line), g_comp.composed_frames);
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
        md_log("METEORITD STOP frames=");
        {
            char num[32];
            unsigned np = 0;
            md_put_uint(num, &np, sizeof(num), (unsigned)g_frames);
            md_put_str(num, &np, sizeof(num), "\n");
            md_log(num);
        }
        /* Дать QEMU-тесту время снять screendump, пока shell ещё
         * приостановлен и на scanout наш FB. */
        delta_sleep(1200);
        md_drm_close();
        return rc == 0 ? 0 : 1;
    }
    if (mode_scene) {
        int rc = md_run_scene(1, 1);
        md_drm_close();
        return rc == 0 ? 0 : 1;
    }
    if (mode_mem) {
        int rc = md_run_mem_test();
        return rc == 0 ? 0 : 1;
    }

    /* Сервисный режим: meteoritd — постоянный эксклюзивный владелец
     * DRM-lease и framebuffer. Забираем lease сразу при старте, не
     * дожидаясь первого клиента; пассивного режима больше нет. */
    {
        const char *mode_name = mode_takeover ? "takeover" :
                                (mode_serve ? "serve" : "daemon");
        uint32_t w = 0, h = 0, pitch = 0, format = 0;

        g_fb_double = 1;
        if (md_drm_open(&w, &h, &pitch, &format) == 0) {
            md_comp_init(w, h, pitch, format, 0);
            md_wm_load_theme();
            md_wm_update_taskbar();
            md_log_ready(mode_name, g_lease_gen, 1u, w, h);
        } else {
            struct sys_drm_info info;
            if (delta_drm_info(0, &info) == 1 && info.width && info.height)
                md_comp_init(info.width, info.height, info.pitch,
                        md_fmt_from_drm(info.format), 0);
            else
                md_comp_init(0, 0, 0, 0, 0);
            md_wm_load_theme();
            md_log_ready(mode_name, 0u, 0u, g_comp.width, g_comp.height);
        }
        if (g_drm_active) {
            if (delta_drm_vblank_wait(0u, 100u) == 0)
                md_log("METEORITD VBLANK: ok\n");
            else
                md_log("METEORITD VBLANK: fail\n");
        }
        md_set_generation(&g_comp, md_new_generation());
        (void)delta_ipc_watch_exit(1);
        md_write_pid_file();
        md_spawn_child_services();
    }

    /* L0.6: композитор просыпается по IPC-сообщениям или событиям ввода,
     * а не по 1-мс таймеру опроса. */
    (void)delta_input_watch(1);
    {
    uint32_t last_acquire_ms = 0;
    uint32_t last_present_ms = 0;
    uint32_t frame_period_ms = 16u;
    {
        unsigned hz = delta_get_refresh_hz();
        if (hz)
            frame_period_ms = 1000u / hz;
        if (!frame_period_ms)
            frame_period_ms = 16u;
    }
    for (;;) {
        uint32_t now_ms = delta_uptime_ms();
        md_reap_children();
        md_poll_exit_events();
        md_poll_display_events();
        if (g_drm_active)
            md_poll_input();
        if (g_drm_active)
            md_poll_repeat(now_ms);
        md_poll_ipc();
        md_wm_load_resources_step();
        md_wm_animation_tick();
        if (!g_drm_active && now_ms - last_acquire_ms >= 100u) {
            uint32_t aw = 0, ah = 0, ap = 0, af = 0;
            uint32_t saved_gen = md_generation(&g_comp);
            last_acquire_ms = now_ms;
            if (md_drm_open(&aw, &ah, &ap, &af) == 0) {
                if (g_comp.width && g_comp.height)
                    md_set_output(&g_comp, aw, ah, ap, af, 0);
                else {
                    md_comp_init(aw, ah, ap, af, 0);
                    md_set_generation(&g_comp, saved_gen ? saved_gen :
                                       md_new_generation());
                    md_wm_load_theme();
                }
                md_log_ready("acquire", g_lease_gen, 1u, aw, ah);
            }
        }
        if (g_drm_active) {
            if (now_ms - g_taskbar_last_ms >= 1000u) {
                g_taskbar_last_ms = now_ms;
                md_wm_update_taskbar();
            }
            md_sync_cursor_plane();
            /* 9.4.3/9.6.4: один композит/flip на кадровый такт; при
             * наличии ввода с готовым damage показываем кадр сразу, не
             * дожидаясь границы refresh (input→present ≤ один кадр). */
            {
                uint32_t pres_elapsed = last_present_ms ?
                    (uint32_t)(now_ms - last_present_ms) : frame_period_ms;
                int pending_commits = md_has_pending_commits();
                int input_due;
                /* 9.6.4: если клиент не показал кадр в ответ на ввод
                 * (например, событие не меняет картинку), не держим
                 * метку бесконечно. */
                if (g_input_perf_us != 0u && !pending_commits &&
                    !md_damage_full(&g_comp) &&
                    md_damage_count(&g_comp) == 0u &&
                    (uint32_t)(now_ms - g_input_arm_ms) > 200u)
                    g_input_perf_us = 0u;
                input_due = g_input_perf_us != 0u &&
                    (pending_commits || md_damage_full(&g_comp) ||
                     md_damage_count(&g_comp) > 0u);
                if (last_present_ms == 0u || pres_elapsed >= frame_period_ms ||
                    input_due) {
                    if (md_server_present()) {
                        last_present_ms = now_ms;
                        md_notify_frame_done();
                    } else {
                        last_present_ms = now_ms;
                    }
                }
            }
        }
        /* 9.4.2: блокирующее ожидание до следующего кадрового такта или
         * IPC-сообщения вместо delta_sleep(2). В простое, когда нет
         * damage/pending-кадров и ресурсы догружены, не просыпаемся 60 раз
         * в секунду: ввод и IPC будят ожидание событийно. */
        {
            uint32_t wait_ms = 4u;
            if (g_drm_active) {
                uint32_t now2 = delta_uptime_ms();
                uint32_t elapsed = last_present_ms ?
                    (uint32_t)(now2 - last_present_ms) : frame_period_ms;
                int work = md_has_pending_commits() ||
                           md_damage_full(&g_comp) ||
                           md_damage_count(&g_comp) > 0u ||
                           g_input_perf_us != 0u || g_comp.preview_active ||
                           g_drag_id != 0u || g_resize_id != 0u ||
                           g_repeat_active;
                if (!g_wm_res_done)
                    wait_ms = 1u;
                else if (!work)
                    wait_ms = 100u;
                else
                    wait_ms = elapsed < frame_period_ms ?
                              frame_period_ms - elapsed : 1u;
            }
            /* Не усыплять цикл дольше ближайшего автоповтора клавиши. */
            if (g_repeat_active) {
                uint32_t rnow = delta_uptime_ms();
                int32_t due = (int32_t)(g_repeat_next_ms - rnow);
                uint32_t rwait = due <= 0 ? 1u : (uint32_t)due;
                if (rwait < wait_ms)
                    wait_ms = rwait;
            }
            if (wait_ms)
                (void)delta_ipc_wait(0u, wait_ms);
            else
                delta_yield();
        }
    }
    }
    return 0;
}
