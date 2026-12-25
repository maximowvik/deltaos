/* programs/common/meteorit_tui.c — клиентский оконный TUI-рантайм Meteorit. */

#include "meteorit_tui.h"
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/gl.h"
#include "GL/dgl.h"
#include "meteorit/blitter.h"
#include "kernel/meteorit_perf.h"

#define TUI_MAX_COLS 160
#define TUI_MAX_ROWS 60
#define TUI_KEYQ 256

static MeteoritDisplay *tui_dpy;
static MeteoritWindow *tui_win;
static MeteoritSurface *tui_surf;
static unsigned tui_format;
static DGLContext *tui_ctx;
static DGLFont *tui_font;
static int tui_active;
static int tui_dirty;
static int tui_cols;
static int tui_rows;
static int tui_cw;
static int tui_ch;
static int tui_w;
static int tui_h;
static int tui_x;
static int tui_y;
static unsigned tui_display_w;
static unsigned tui_display_h;
static dgl_cell_t *tui_cells;
static unsigned char tui_row_dirty[TUI_MAX_ROWS];
static int tui_close_flag;
static int tui_keys[TUI_KEYQ];
static unsigned tui_key_mods[TUI_KEYQ];
static unsigned tui_qhead;
static unsigned tui_qtail;
static unsigned tui_qcount;
static unsigned tui_last_mods;
static int tui_mouse_x;
static int tui_mouse_y;
static unsigned tui_mouse_buttons;
static unsigned tui_mouse_report_buttons;
static int tui_mouse_click_pending;
static int tui_mouse_seen;
static int tui_cursor_x;
static int tui_cursor_y;
static int tui_cursor_visible;
static int tui_drawn_cursor_x = -1;
static int tui_drawn_cursor_y = -1;
static int tui_drawn_cursor_visible;
static int tui_need_bg_fill;
/* 9.6.1: прокрутка содержимого — damage только по строкам, которые
 * изменились (сдвинутые строки уже перенесены в surface, новые строки
 * перерисовываются как row_dirty). */
static int tui_scroll_dmg_valid;
static int tui_scroll_dmg_rows;
static dgl_cell_t tui_row_tmp[TUI_MAX_COLS];
/* 9.3.5: кэш background-спанов по строкам. Инвалидируется только при
 * смене фона ячейки/сетки; смена глифа или курсора кэш не трогает. */
typedef struct tui_bg_span {
    unsigned short x0, x1;
    uint32_t raw;
} tui_bg_span_t;
static tui_bg_span_t tui_bg_spans[TUI_MAX_ROWS][TUI_MAX_COLS];
static unsigned short tui_bg_span_count[TUI_MAX_ROWS];
static unsigned char tui_bg_cache_ok[TUI_MAX_ROWS];

static void tui_zero(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0;
}

static void tui_copy_str(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;
    if (!dst || !cap)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void tui_setup_gl(void)
{
    glViewport(0, 0, tui_w, tui_h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, tui_w, tui_h, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(1, 1, 1, 1);
    glDepthMask(0);
}

static uint32_t tui_bg_color(unsigned short bg)
{
    return dglFontPaletteGet((uint32_t)bg & 255u);
}

static uint32_t tui_pack_rgb(uint32_t rgb)
{
    unsigned r = (rgb >> 16) & 255u;
    unsigned g = (rgb >> 8) & 255u;
    unsigned b = rgb & 255u;
    if (tui_format == DELTA_FMT_XBGR8888_LE)
        return r | (g << 8) | (b << 16);
    return (r << 16) | (g << 8) | b;
}

static void tui_fill_rect(int x0, int y0, int x1, int y1, uint32_t raw)
{
    uint32_t *pixels;
    unsigned stride;
    int y;
    if (!tui_surf || !tui_surf->pixels || x1 <= x0 || y1 <= y0)
        return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > tui_surf->width) x1 = tui_surf->width;
    if (y1 > tui_surf->height) y1 = tui_surf->height;
    if (x1 <= x0 || y1 <= y0)
        return;
    /* В графическом режиме TUI рендерит всё через GUI-слой Meteorit (DGL):
     * заливки идут тем же 2D-пайплайном, что и текст, без прямых записей
     * в пиксели поверхности клиентского окна. */
    if (tui_ctx) {
        uint32_t argb;
        if (tui_format == DELTA_FMT_XBGR8888_LE)
            argb = 0xFF000000u | ((raw & 0xFFu) << 16) |
                   (raw & 0xFF00u) | ((raw >> 16) & 0xFFu);
        else
            argb = 0xFF000000u | (raw & 0xFFFFFFu);
        dglMakeCurrent(tui_ctx);
        dgl2dFillRect(tui_ctx, x0, y0, x1 - x0, y1 - y0, argb);
        return;
    }
    pixels = (uint32_t *)tui_surf->pixels;
    stride = tui_surf->pitch / 4u;
    /* 9.3.5: общий SSE2-примитив 9.3.6 вместо ручной 64-битной заливки. */
    for (y = y0; y < y1; y++) {
        uint32_t *row = pixels + (unsigned long long)y * stride;
        meteorit_accel_fill_row(row, (unsigned)x0, (unsigned)x1, raw);
    }
}

static void tui_invalidate_bg(int r)
{
    if (r >= 0 && r < TUI_MAX_ROWS)
        tui_bg_cache_ok[r] = 0;
}

static void tui_invalidate_bg_all(void)
{
    for (int i = 0; i < TUI_MAX_ROWS; i++)
        tui_bg_cache_ok[i] = 0;
}

static void tui_build_bg_spans(int r)
{
    const dgl_cell_t *src;
    tui_bg_span_t *spans;
    unsigned n = 0;
    int x = 0;

    if (r < 0 || r >= tui_rows || r >= TUI_MAX_ROWS || !tui_cells)
        return;
    src = &tui_cells[r * tui_cols];
    spans = tui_bg_spans[r];
    while (x < tui_cols) {
        int x0 = x;
        uint32_t raw = tui_pack_rgb(
            tui_bg_color((unsigned short)src[x].bg));
        x++;
        while (x < tui_cols &&
               tui_pack_rgb(tui_bg_color((unsigned short)src[x].bg)) == raw)
            x++;
        if (n < TUI_MAX_COLS) {
            spans[n].x0 = (unsigned short)x0;
            spans[n].x1 = (unsigned short)x;
            spans[n].raw = raw;
            n++;
        }
    }
    tui_bg_span_count[r] = (unsigned short)n;
    tui_bg_cache_ok[r] = 1;
}

static void tui_draw_cursor_cell(int r, int c)
{
    dgl_cell_t cell;
    uint32_t fg, bg;
    uint8_t fgi, bgi;
    if (!tui_cells || r < 0 || c < 0 || r >= tui_rows || c >= tui_cols)
        return;
    cell = tui_cells[r * tui_cols + c];
    fg = cell.fg; bg = cell.bg; fgi = cell.fg_idx; bgi = cell.bg_idx;
    cell.fg = bg; cell.bg = fg;
    cell.fg_idx = bgi; cell.bg_idx = fgi;
    tui_fill_rect(c * tui_cw, r * tui_ch, (c + 1) * tui_cw,
                  (r + 1) * tui_ch, tui_pack_rgb(tui_bg_color((unsigned short)fg)));
    dglDrawCellsGL(tui_font, c * tui_cw, r * tui_ch, 1, 1, &cell);
}

/* Восстановить пиксели ячейки под нарисованным курсором перед сдвигом
 * содержимого, чтобы курсор не «уезжал» вместе со строками. */
static void tui_restore_drawn_cursor(void)
{
    dgl_cell_t cell;
    if (!tui_drawn_cursor_visible || !tui_cells || !tui_font ||
        tui_drawn_cursor_x < 0 || tui_drawn_cursor_y < 0 ||
        tui_drawn_cursor_x >= tui_cols || tui_drawn_cursor_y >= tui_rows) {
        tui_drawn_cursor_visible = 0;
        tui_drawn_cursor_x = -1;
        tui_drawn_cursor_y = -1;
        return;
    }
    cell = tui_cells[tui_drawn_cursor_y * tui_cols + tui_drawn_cursor_x];
    dglMakeCurrent(tui_ctx);
    tui_fill_rect(tui_drawn_cursor_x * tui_cw,
                  tui_drawn_cursor_y * tui_ch,
                  (tui_drawn_cursor_x + 1) * tui_cw,
                  (tui_drawn_cursor_y + 1) * tui_ch,
                  tui_pack_rgb(tui_bg_color((unsigned short)cell.bg)));
    dglDrawCellsGL(tui_font, tui_drawn_cursor_x * tui_cw,
                   tui_drawn_cursor_y * tui_ch, 1, 1, &cell);
    tui_drawn_cursor_visible = 0;
    tui_drawn_cursor_x = -1;
    tui_drawn_cursor_y = -1;
}

/* Сдвинуть содержимое первых row_count строк TUI на delta_rows:
 * delta_rows > 0 — вверх (новая строка появляется снизу, живой вывод
 * shell), delta_rows < 0 — вниз (PageUp/история). Пиксели переносятся
 * SSE2 copy_row, сетка ячеек сдвигается, помечаются dirty только
 * освободившиеся строки; damage отправляется на весь сдвинутый диапазон
 * строк (а не на полный экран/окно). */
void meteorit_tui_scroll_content(int delta_rows, int row_count)
{
    int r, c, px, grid_w, grid_h, shift_px;
    uint32_t *pixels;
    uint32_t stride;
    uint32_t t0;

    if (!tui_active || !tui_cells || !tui_surf || !tui_surf->pixels ||
        delta_rows == 0 || row_count <= 0)
        return;
    if (row_count > tui_rows)
        row_count = tui_rows;
    if (delta_rows >= row_count || delta_rows <= -row_count)
        return;
    t0 = delta_perf_now_us();
    tui_restore_drawn_cursor();
    grid_w = tui_cols * tui_cw;
    if (grid_w > tui_w)
        grid_w = tui_w;
    grid_h = row_count * tui_ch;
    if (grid_h > tui_h)
        grid_h = tui_h;
    pixels = (uint32_t *)tui_surf->pixels;
    stride = tui_surf->pitch / 4u;
    if (delta_rows > 0) {
        shift_px = delta_rows * tui_ch;
        for (px = 0; px + shift_px < grid_h; px++) {
            uint32_t *dst = pixels + (uint64_t)px * stride;
            const uint32_t *src =
                pixels + (uint64_t)(px + shift_px) * stride;
            meteorit_accel_copy_row(dst, 0u, src, 0u, (unsigned)grid_w);
        }
        for (r = 0; r < row_count - delta_rows; r++)
            for (c = 0; c < tui_cols; c++)
                tui_cells[r * tui_cols + c] =
                    tui_cells[(r + delta_rows) * tui_cols + c];
        for (r = row_count - delta_rows; r < row_count; r++)
            tui_row_dirty[r] = 1;
    } else {
        int k = -delta_rows;
        shift_px = k * tui_ch;
        for (px = grid_h - 1; px >= shift_px; px--) {
            uint32_t *dst = pixels + (uint64_t)px * stride;
            const uint32_t *src =
                pixels + (uint64_t)(px - shift_px) * stride;
            meteorit_accel_copy_row(dst, 0u, src, 0u, (unsigned)grid_w);
        }
        for (r = row_count - 1; r >= k; r--)
            for (c = 0; c < tui_cols; c++)
                tui_cells[r * tui_cols + c] =
                    tui_cells[(r - k) * tui_cols + c];
        for (r = 0; r < k; r++)
            tui_row_dirty[r] = 1;
    }
    for (r = 0; r < row_count; r++)
        tui_invalidate_bg(r);
    tui_scroll_dmg_valid = 1;
    tui_scroll_dmg_rows = row_count;
    tui_dirty = 1;
    delta_perf_record(METEORIT_PERF_SCROLL, delta_perf_now_us() - t0,
                      (uint32_t)(row_count * tui_ch * grid_w * 4));
}

static void tui_render(void)
{
    int r;
    MeteoritDamageList dmg;
    if (!tui_active || !tui_surf || !tui_surf->pixels || !tui_font ||
        !tui_cells)
        return;
    if (!tui_dirty)
        return;
    meteorit_damage_reset(&dmg);
    dglMakeCurrent(tui_ctx);
    for (r = 0; r < tui_rows; r++) {
        const dgl_cell_t *src;
        int y0, y1;
        if (!tui_row_dirty[r])
            continue;
        src = &tui_cells[r * tui_cols];
        y0 = r * tui_ch;
        y1 = y0 + tui_ch;
        if (!tui_bg_cache_ok[r])
            tui_build_bg_spans(r);
        for (unsigned k = 0; k < tui_bg_span_count[r]; k++) {
            int sx0 = tui_bg_spans[r][k].x0 * tui_cw;
            int sx1 = tui_bg_spans[r][k].x1 * tui_cw;
            tui_fill_rect(sx0, y0, sx1, y1, tui_bg_spans[r][k].raw);
        }
        /* Fast alpha path of DGL draws glyphs directly into the same surface. */
        dglDrawCellsGL(tui_font, 0, y0, tui_cols, 1, src);
        meteorit_damage_add(&dmg, 0, y0, (unsigned)(tui_cols * tui_cw),
                            (unsigned)tui_ch);
        tui_row_dirty[r] = 0;
    }
    if (tui_scroll_dmg_valid) {
        int gw = tui_cols * tui_cw;
        int gh = tui_scroll_dmg_rows * tui_ch;
        if (gw > tui_w)
            gw = tui_w;
        if (gh > tui_h)
            gh = tui_h;
        if (gw > 0 && gh > 0)
            meteorit_damage_add(&dmg, 0, 0, (unsigned)gw, (unsigned)gh);
        tui_scroll_dmg_valid = 0;
    }
    if (tui_need_bg_fill) {
        int used_w = tui_cols * tui_cw;
        int used_h = tui_rows * tui_ch;
        if (used_w < tui_w || used_h < tui_h) {
            uint32_t bg = tui_bg_color(
                (unsigned short)tui_cells[tui_cols * tui_rows - 1].bg);
            uint32_t packed = tui_pack_rgb(bg);
            if (used_w < tui_w) {
                tui_fill_rect(used_w, 0, tui_w, tui_h, packed);
                meteorit_damage_add(&dmg, used_w, 0, (unsigned)(tui_w - used_w),
                                    (unsigned)tui_h);
            }
            if (used_h < tui_h) {
                tui_fill_rect(0, used_h, used_w, tui_h, packed);
                meteorit_damage_add(&dmg, 0, used_h, (unsigned)used_w,
                                    (unsigned)(tui_h - used_h));
            }
        }
        tui_need_bg_fill = 0;
    }
    /* Курсор — отдельный оверлей: перерисовываем только старую и новую
     * ячейки, не помечая всю строку грязной. */
    if (tui_drawn_cursor_visible && tui_drawn_cursor_x >= 0 &&
        tui_drawn_cursor_y >= 0 &&
        (tui_drawn_cursor_x != tui_cursor_x ||
         tui_drawn_cursor_y != tui_cursor_y ||
         !tui_cursor_visible)) {
        dgl_cell_t cell = tui_cells[tui_drawn_cursor_y * tui_cols +
                                     tui_drawn_cursor_x];
        uint32_t bg = cell.bg;
        tui_fill_rect(tui_drawn_cursor_x * tui_cw,
                      tui_drawn_cursor_y * tui_ch,
                      (tui_drawn_cursor_x + 1) * tui_cw,
                      (tui_drawn_cursor_y + 1) * tui_ch,
                      tui_pack_rgb(tui_bg_color((unsigned short)bg)));
        dglDrawCellsGL(tui_font, tui_drawn_cursor_x * tui_cw,
                       tui_drawn_cursor_y * tui_ch, 1, 1, &cell);
        meteorit_damage_add(&dmg,
                            tui_drawn_cursor_x * tui_cw,
                            tui_drawn_cursor_y * tui_ch,
                            (unsigned)tui_cw, (unsigned)tui_ch);
    }
    if (tui_cursor_visible && tui_cursor_x >= 0 && tui_cursor_y >= 0 &&
        tui_cursor_x < tui_cols && tui_cursor_y < tui_rows) {
        tui_draw_cursor_cell(tui_cursor_y, tui_cursor_x);
        meteorit_damage_add(&dmg, tui_cursor_x * tui_cw,
                            tui_cursor_y * tui_ch,
                            (unsigned)tui_cw, (unsigned)tui_ch);
    }
    tui_drawn_cursor_x = tui_cursor_x;
    tui_drawn_cursor_y = tui_cursor_y;
    tui_drawn_cursor_visible = tui_cursor_visible;
    if (tui_win && dmg.count > 0u)
        (void)meteorit_window_present_damage(tui_win, 0, dmg.rects, dmg.count);
    else if (tui_win)
        (void)meteorit_window_present(tui_win, 0);
    tui_dirty = 0;
}

static int tui_push_key(int key, unsigned mods)
{
    if (!key || tui_qcount >= TUI_KEYQ)
        return 0;
    tui_keys[tui_qtail] = key;
    tui_key_mods[tui_qtail] = mods;
    tui_qtail = (tui_qtail + 1u) % TUI_KEYQ;
    tui_qcount++;
    return 1;
}

static int tui_special_key(uint32_t code)
{
    if (code >= 59u && code <= 68u)
        return KEY_F1 + (int)(code - 59u);
    if (code == 87u) return KEY_F11;
    if (code == 88u) return KEY_F12;
    if (code == 102u) return KEY_HOME;
    if (code == 103u) return KEY_UP;
    if (code == 104u) return KEY_PGUP;
    if (code == 105u) return KEY_LEFT;
    if (code == 106u) return KEY_RIGHT;
    if (code == 107u) return KEY_END;
    if (code == 108u) return KEY_DOWN;
    if (code == 109u) return KEY_PGDN;
    if (code == 110u) return KEY_INS;
    if (code == 111u) return KEY_DEL;
    return 0;
}

/* evdev-код обычной клавиши -> ASCII (US-раскладка) для Ctrl-комбинаций.
 * Композитор не шлёт TEXT-событие при Ctrl, поэтому TUI обязан сам
 * превратить KEY-событие (например, Ctrl+X для nano) в символ. */
static int tui_ctrl_ascii(uint32_t code, unsigned mods)
{
    static const char row_digits[] = "1234567890";
    static const char row_digits_shift[] = "!@#$%^&*()";
    static const char row_qwerty[] = "qwertyuiop";
    static const char row_asdf[] = "asdfghjkl";
    static const char row_zxcv[] = "zxcvbnm";
    unsigned shift = (mods & METEORIT_MOD_SHIFT) ? 1u : 0u;
    int ch = 0;

    if (code >= 2u && code <= 11u)
        ch = (shift ? row_digits_shift : row_digits)[code - 2u];
    else if (code >= 16u && code <= 25u)
        ch = row_qwerty[code - 16u];
    else if (code >= 30u && code <= 38u)
        ch = row_asdf[code - 30u];
    else if (code >= 44u && code <= 50u)
        ch = row_zxcv[code - 44u];
    else {
        switch (code) {
        case 12u: ch = shift ? '_' : '-'; break;
        case 13u: ch = shift ? '+' : '='; break;
        case 26u: ch = shift ? '{' : '['; break;
        case 27u: ch = shift ? '}' : ']'; break;
        case 39u: ch = shift ? ':' : ';'; break;
        case 40u: ch = shift ? '"' : '\''; break;
        case 41u: ch = shift ? '~' : '`'; break;
        case 43u: ch = shift ? '|' : '\\'; break;
        case 51u: ch = shift ? '<' : ','; break;
        case 52u: ch = shift ? '>' : '.'; break;
        case 53u: ch = shift ? '?' : '/'; break;
        case 57u: ch = ' '; break;
        default: return 0;
        }
        return ch;
    }
    if (shift && ch >= 'a' && ch <= 'z')
        ch -= 32;
    return ch;
}

static void tui_handle_configure(int x, int y, unsigned width,
                                 unsigned height)
{
    if (!tui_active || !tui_win || width == 0u || height == 0u)
        return;
    if ((int)width == tui_w && (int)height == tui_h) {
        /* WM сам переместил окно: обновляем локальные координаты, но не
         * отправляем MOVE обратно и не инвалидируем строки. */
        tui_x = x;
        tui_y = y;
        return;
    }
    (void)meteorit_tui_set_window_rect(x, y, width, height);
}

static void tui_pump_events(void)
{
    MeteoritEvent ev;
    unsigned guard = 0;
    while (guard++ < 256u && tui_qcount < TUI_KEYQ &&
           tui_win && meteorit_window_poll_event(tui_win, &ev)) {
        if (ev.type == METEORIT_EVENT_CLOSE) {
            tui_close_flag = 1;
        } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
            tui_handle_configure(ev.x, ev.y, ev.width, ev.height);
        } else if (ev.type == METEORIT_EVENT_TEXT) {
            if (ev.codepoint)
                tui_push_key((int)ev.codepoint, ev.mods);
        } else if (ev.type == METEORIT_EVENT_KEY) {
            int k;
            if (!ev.pressed) {
                tui_last_mods = ev.mods;
                continue;
            }
            k = tui_special_key((uint32_t)ev.key);
            if (!k && (ev.mods & METEORIT_MOD_CTRL))
                k = tui_ctrl_ascii((uint32_t)ev.key, ev.mods);
            if (k)
                tui_push_key(k, ev.mods);
        } else if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                   ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
            tui_mouse_seen = 1;
            tui_mouse_x = ev.x;
            tui_mouse_y = ev.y;
            tui_mouse_buttons = ev.buttons;
            if (ev.type == METEORIT_EVENT_MOUSE_BUTTON && ev.buttons != 0u) {
                tui_mouse_report_buttons = ev.buttons;
                tui_mouse_click_pending = 1;
            }
        } else if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
            if (ev.wheel > 0)
                tui_push_key(KEY_PGUP, 0u);
            else if (ev.wheel < 0)
                tui_push_key(KEY_PGDN, 0u);
        }
    }
}

static int tui_init_common(const char *title, int x, int y,
                            unsigned width, unsigned height, int fullscreen)
{
    MeteoritWindowDesc desc;
    MeteoritSurface *ms;
    MeteoritDisplayInfo di;
    dgl_surface_t ds;
    unsigned i;
    int total;
    if (tui_active)
        return 1;
    /* Без запущенного композитора не ждём meteorit_init() десятки секунд:
     * сразу возвращаем 0, и клиент остаётся на legacy VGA/PS2-пути. */
    if (delta_find_process("meteorit-wm.elf") <= 0 &&
        delta_find_process("meteoritd.elf") <= 0) {
        delta_serial_print("TUI: server process not found\n");
        return 0;
    }
    if (meteorit_init(&tui_dpy) != 0 || !tui_dpy) {
        delta_serial_print("TUI: meteorit_init failed\n");
        return 0;
    }
    if (meteorit_get_display_info(tui_dpy, &di) != 0 || di.bpp != 32u ||
        di.width == 0 || di.height == 0) {
        delta_serial_print("TUI: get_display_info failed\n");
        meteorit_shutdown(tui_dpy);
        tui_dpy = 0;
        return 0;
    }
    tui_display_w = di.width;
    tui_display_h = di.height;
    tui_zero(&desc, (unsigned)sizeof(desc));
    if (fullscreen) {
        desc.flags = METEORIT_WINDOW_FULLSCREEN;
        tui_x = 0;
        tui_y = 0;
        tui_w = (int)di.width;
        tui_h = (int)di.height;
    } else {
        unsigned ww = width ? width : di.width;
        unsigned hh = height ? height : di.height;
        int sx = x;
        int sy = y;
        if (ww > di.width) ww = di.width;
        if (hh > di.height) hh = di.height;
        if (ww == 0) ww = 1;
        if (hh == 0) hh = 1;
        if (sx < 0)
            sx = di.width > ww ? (int)((di.width - ww) / 2u) : 0;
        if (sy < 0)
            sy = di.height > hh ? (int)((di.height - hh) / 2u) : 0;
        if (sx < 0) sx = 0;
        if (sy < 0) sy = 0;
        if ((unsigned)sx + ww > di.width)
            sx = di.width > ww ? (int)(di.width - ww) : 0;
        if ((unsigned)sy + hh > di.height)
            sy = di.height > hh ? (int)(di.height - hh) : 0;
        desc.flags = METEORIT_WINDOW_DECORATED;
        desc.x = sx;
        desc.y = sy;
        desc.width = ww;
        desc.height = hh;
        tui_x = sx;
        tui_y = sy;
        tui_w = (int)ww;
        tui_h = (int)hh;
    }
    tui_copy_str(desc.title, (unsigned)sizeof(desc.title),
                 title ? title : "tui");
    {
        int wrc = meteorit_window_create(tui_dpy, &desc, &tui_win);
        if (wrc != 0 || !tui_win) {
            char msg[64] = "TUI: window_create fail code=-9\n";
            unsigned pos = 0;
            const char *pre = "TUI: window_create fail code=";
            while (pre[pos]) { msg[pos] = pre[pos]; pos++; }
            if (wrc < 0 && wrc > -10) {
                msg[pos++] = '-';
                msg[pos++] = (char)('0' + (-wrc));
            } else {
                msg[pos++] = '?';
            }
            msg[pos++] = '\n';
            msg[pos] = '\0';
            delta_serial_print(msg);
                meteorit_shutdown(tui_dpy);
            tui_dpy = 0;
            return 0;
        }
    }
    ms = meteorit_window_surface(tui_win);
    if (!ms || !ms->pixels || ms->width <= 0 || ms->height <= 0) {
        meteorit_window_destroy(tui_win);
        tui_win = 0;
        meteorit_shutdown(tui_dpy);
        tui_dpy = 0;
        return 0;
    }
    tui_surf = ms;
    tui_format = ms->format;
    tui_w = ms->width;
    tui_h = ms->height;
    tui_zero(&ds, (unsigned)sizeof(ds));
    ds.pixels = ms->pixels;
    ds.width = ms->width;
    ds.height = ms->height;
    ds.pitch = ms->pitch;
    ds.format = ms->format;
    tui_ctx = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!tui_ctx)
        goto fail;
    dglMakeCurrent(tui_ctx);
    tui_setup_gl();
    tui_font = dglFontLoadBuiltin(0);
    if (!tui_font)
        goto fail;
    (void)dglFontLoadFile(tui_font, "/system/resources/fonts/cyrillic.dfnt");
    (void)dglFontLoadFile(tui_font, "/system/fonts/cyrillic.dfnt");
    (void)dglFontLoadFile(tui_font, "/system/resources/fonts/symbols.dfnt");
    (void)dglFontLoadFile(tui_font, "/system/fonts/symbols.dfnt");
    (void)dglFontLoadFile(tui_font, "/system/resources/fonts/emoji.dfnt");
    (void)dglFontLoadFile(tui_font, "/system/fonts/emoji.dfnt");
    dglBindFont(tui_font);
    tui_cw = dglFontCellW(tui_font);
    tui_ch = dglFontCellH(tui_font);
    if (tui_cw <= 0 || tui_ch <= 0)
        goto fail;
    tui_cols = tui_w / tui_cw;
    tui_rows = tui_h / tui_ch;
    if (tui_cols > TUI_MAX_COLS) tui_cols = TUI_MAX_COLS;
    if (tui_rows > TUI_MAX_ROWS) tui_rows = TUI_MAX_ROWS;
    if (tui_cols <= 0 || tui_rows <= 0)
        goto fail;
    total = tui_cols * tui_rows;
    tui_cells = (dgl_cell_t *)delta_alloc((unsigned)(sizeof(dgl_cell_t) * (unsigned)total));
    if (!tui_cells)
        goto fail;
    for (i = 0; i < (unsigned)total; i++) {
        tui_cells[i].ch = ' ';
        tui_cells[i].fg = 7u;
        tui_cells[i].bg = 0u;
        tui_cells[i].fg_idx = 1u;
        tui_cells[i].bg_idx = 1u;
    }
    tui_close_flag = 0;
    tui_qhead = tui_qtail = tui_qcount = 0;
    tui_last_mods = 0;
    tui_mouse_x = 0;
    tui_mouse_y = 0;
    tui_mouse_buttons = 0;
    tui_mouse_report_buttons = 0;
    tui_mouse_click_pending = 0;
    tui_mouse_seen = 0;
    tui_cursor_x = 0;
    tui_cursor_y = 0;
    tui_cursor_visible = 0;
    tui_drawn_cursor_x = -1;
    tui_drawn_cursor_y = -1;
    tui_drawn_cursor_visible = 0;
    tui_need_bg_fill = 1;
    tui_scroll_dmg_valid = 0;
    tui_scroll_dmg_rows = 0;
    tui_invalidate_bg_all();
    for (i = 0; i < TUI_MAX_ROWS; i++)
        tui_row_dirty[i] = 0;
    for (i = 0; i < (unsigned)tui_rows; i++)
        tui_row_dirty[i] = 1;
    {
        uint32_t bg = tui_pack_rgb(dglFontPaletteGet(0));
        tui_fill_rect(tui_cols * tui_cw, 0, tui_w, tui_h, bg);
        tui_fill_rect(0, tui_rows * tui_ch, tui_cols * tui_cw, tui_h, bg);
    }
    tui_active = 1;
    tui_dirty = 1;
    return 1;
fail:
    if (tui_ctx) {
        dglMakeCurrent(0);
        dglDestroyContext(tui_ctx);
        tui_ctx = 0;
    }
    if (tui_font) {
        dglFontFree(tui_font);
        tui_font = 0;
    }
    if (tui_cells) { delta_free(tui_cells); tui_cells = 0; }
    if (tui_win) { meteorit_window_destroy(tui_win); tui_win = 0; }
    if (tui_dpy) { meteorit_shutdown(tui_dpy); tui_dpy = 0; }
    return 0;
}

int meteorit_tui_init(const char *title)
{
    return tui_init_common(title, 0, 0, 0, 0, 1);
}

int meteorit_tui_init_window(const char *title, int x, int y,
                             unsigned width, unsigned height)
{
    return tui_init_common(title, x, y, width, height, 0);
}

static int tui_str_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static int tui_name_is_terminal(const char *name)
{
    unsigned i;
    if (!name || !name[0]) return 0;
    if (tui_str_eq(name, "cmd.elf") || tui_str_eq(name, "dtty.elf") ||
        tui_str_eq(name, "DeltaTerminal"))
        return 1;
    for (i = 0u; i < 14u; i++) {
        static const char pre[] = "DeltaTerminal-";
        if (!pre[i]) break;
        if (name[i] != pre[i]) return 0;
    }
    return name[0] == 'D' && name[13] == '-';
}

/* Ребёнок, запущенный внутри DeltaTerminal (viewport), не создаёт своё
 * окно: TUI рисует в консольные ячейки, которые терминал показывает в
 * своём GUI-viewport. */
static int tui_parent_is_terminal(void)
{
    int ppid = delta_getppid();
    unsigned i;
    if (ppid <= 0)
        return 0;
    for (i = 0u; i < 32u; i++) {
        struct sys_proc_info pi;
        if (delta_proc_info(i, &pi) != 1 || pi.pid != ppid)
            continue;
        return tui_name_is_terminal(pi.name);
    }
    return 0;
}

int meteorit_tui_init_terminal(const char *title, unsigned width,
                               unsigned height)
{
    unsigned ww = width ? width : 960u;
    unsigned hh = height ? height : 624u;
    int rc;
    if (tui_parent_is_terminal()) {
        delta_serial_print("TUI: viewport mode (inside DeltaTerminal)\n");
        return 0;
    }
    rc = tui_init_common(title ? title : "DeltaTerminal", -1, -1,
                         ww, hh, 0);
    if (rc && title && title[0])
        (void)delta_set_process_name(title);
    return rc;
}

int meteorit_tui_set_title(const char *title)
{
    if (!tui_active || !tui_win || !title || !title[0])
        return -1;
    return meteorit_window_set_title(tui_win, title);
}

int meteorit_tui_active(void) { return tui_active; }
int meteorit_tui_close_requested(void) { return tui_close_flag; }
int meteorit_tui_cols(void) { return tui_cols; }
int meteorit_tui_rows(void) { return tui_rows; }
int meteorit_tui_cell_width(void) { return tui_cw; }
int meteorit_tui_cell_height(void) { return tui_ch; }

void meteorit_tui_display_size(unsigned *width, unsigned *height)
{
    if (width) *width = tui_display_w;
    if (height) *height = tui_display_h;
}

void meteorit_tui_get_window_rect(int *x, int *y, unsigned *width,
                                  unsigned *height)
{
    if (x) *x = tui_x;
    if (y) *y = tui_y;
    if (width) *width = tui_w > 0 ? (unsigned)tui_w : 0u;
    if (height) *height = tui_h > 0 ? (unsigned)tui_h : 0u;
}

static int tui_rebuild_grid(unsigned surface_w, unsigned surface_h)
{
    unsigned cols, rows, total;
    dgl_cell_t *ncells;
    dgl_surface_t ds;

    if (!tui_active || !tui_win || !tui_ctx || !tui_font || !tui_surf)
        return -1;
    cols = surface_w / (unsigned)tui_cw;
    rows = surface_h / (unsigned)tui_ch;
    if (cols > TUI_MAX_COLS) cols = TUI_MAX_COLS;
    if (rows > TUI_MAX_ROWS) rows = TUI_MAX_ROWS;
    if (cols == 0u || rows == 0u)
        return -1;
    total = cols * rows;
    ncells = (dgl_cell_t *)delta_alloc(
        (unsigned)(sizeof(dgl_cell_t) * total));
    if (!ncells)
        return -1;
    for (unsigned i = 0; i < total; i++) {
        ncells[i].ch = ' ';
        ncells[i].fg = 7u;
        ncells[i].bg = 0u;
        ncells[i].fg_idx = 1u;
        ncells[i].bg_idx = 1u;
    }
    if (tui_cells)
        delta_free(tui_cells);
    tui_cells = ncells;
    tui_cols = (int)cols;
    tui_rows = (int)rows;
    tui_w = (int)surface_w;
    tui_h = (int)surface_h;
    tui_invalidate_bg_all();
    for (unsigned i = 0; i < TUI_MAX_ROWS; i++)
        tui_row_dirty[i] = 0;
    for (unsigned r = 0; r < rows; r++)
        tui_row_dirty[r] = 1;
    tui_zero(&ds, (unsigned)sizeof(ds));
    ds.pixels = tui_surf->pixels;
    ds.width = tui_surf->width;
    ds.height = tui_surf->height;
    ds.pitch = tui_surf->pitch;
    ds.format = tui_surf->format;
    if (dglAttachSurface(tui_ctx, &ds, 0) != 0)
        return -1;
    dglMakeCurrent(tui_ctx);
    tui_setup_gl();
    dglBindFont(tui_font);
    {
        uint32_t bg = tui_pack_rgb(dglFontPaletteGet(0));
        tui_fill_rect(0, 0, tui_w, tui_h, bg);
    }
    tui_mouse_seen = 0;
    tui_cursor_x = 0;
    tui_cursor_y = 0;
    tui_cursor_visible = 0;
    tui_drawn_cursor_x = -1;
    tui_drawn_cursor_y = -1;
    tui_drawn_cursor_visible = 0;
    tui_need_bg_fill = 1;
    tui_scroll_dmg_valid = 0;
    tui_scroll_dmg_rows = 0;
    tui_dirty = 1;
    return 0;
}

int meteorit_tui_set_window_rect(int x, int y, unsigned width, unsigned height)
{
    unsigned old_w, old_h;
    int sx = x, sy = y;

    if (!tui_active || !tui_win || !tui_surf)
        return -1;
    if (width == 0u || height == 0u)
        return -1;
    if (width > tui_display_w) width = tui_display_w;
    if (height > tui_display_h) height = tui_display_h;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if ((unsigned)sx + width > tui_display_w)
        sx = tui_display_w > width ? (int)(tui_display_w - width) : 0;
    if ((unsigned)sy + height > tui_display_h)
        sy = tui_display_h > height ? (int)(tui_display_h - height) : 0;
    old_w = tui_w > 0 ? (unsigned)tui_w : 0u;
    old_h = tui_h > 0 ? (unsigned)tui_h : 0u;
    if (meteorit_window_set_rect(tui_win, sx, sy, width, height) != 0)
        return -1;
    tui_x = sx;
    tui_y = sy;
    tui_surf = meteorit_window_surface(tui_win);
    if (!tui_surf || !tui_surf->pixels)
        return -1;
    tui_format = tui_surf->format;
    if (width != old_w || height != old_h) {
        if (tui_rebuild_grid((unsigned)tui_surf->width,
                             (unsigned)tui_surf->height) != 0)
            return -1;
    } else {
        /* Перемещение окна не меняет содержимое сетки и буфер поверхности:
         * не помечаем все строки грязными, иначе drag вызывает полную
         * перерисовку TUI на каждом событии мыши. */
        tui_w = tui_surf->width;
        tui_h = tui_surf->height;
    }
    return 0;
}

void meteorit_tui_clear(void)
{
    int i;
    int total;
    if (!tui_active || !tui_cells)
        return;
    total = tui_cols * tui_rows;
    for (i = 0; i < total; i++) {
        tui_cells[i].ch = ' ';
        tui_cells[i].fg = 7u;
        tui_cells[i].bg = 0u;
        tui_cells[i].fg_idx = 1u;
        tui_cells[i].bg_idx = 1u;
    }
    tui_invalidate_bg_all();
    for (i = 0; i < tui_rows; i++)
        tui_row_dirty[i] = 1;
    tui_dirty = 1;
}

void meteorit_tui_put_cell(int x, int y, char ch,
                           unsigned short fg, unsigned short bg)
{
    dgl_cell_t *c;
    unsigned char uc;
    if (!tui_active || !tui_cells || x < 0 || y < 0 ||
        x >= tui_cols || y >= tui_rows)
        return;
    uc = (unsigned char)ch;
    if (uc == 0u) uc = ' ';
    c = &tui_cells[y * tui_cols + x];
    if (c->ch == (uint32_t)uc && c->fg == (uint32_t)fg &&
        c->bg == (uint32_t)bg)
        return;
    if (c->bg != (uint32_t)bg)
        tui_invalidate_bg(y);
    c->ch = (uint32_t)uc;
    c->fg = (uint32_t)fg;
    c->bg = (uint32_t)bg;
    c->fg_idx = 1u;
    c->bg_idx = 1u;
    tui_row_dirty[y] = 1;
    tui_dirty = 1;
}

void meteorit_tui_put_cell_cp(int x, int y, uint32_t cp,
                              unsigned short fg, unsigned short bg)
{
    dgl_cell_t *c;
    if (!tui_active || !tui_cells || x < 0 || y < 0 ||
        x >= tui_cols || y >= tui_rows)
        return;
    if (cp == 0u) cp = ' ';
    c = &tui_cells[y * tui_cols + x];
    if (c->ch == cp && c->fg == (uint32_t)fg && c->bg == (uint32_t)bg)
        return;
    if (c->bg != (uint32_t)bg)
        tui_invalidate_bg(y);
    c->ch = cp;
    c->fg = (uint32_t)fg;
    c->bg = (uint32_t)bg;
    c->fg_idx = 1u;
    c->bg_idx = 1u;
    tui_row_dirty[y] = 1;
    tui_dirty = 1;
}

void meteorit_tui_put_utf8(int x, int y, const char *s,
                           unsigned short fg, unsigned short bg)
{
    const unsigned char *p = (const unsigned char *)s;
    if (!tui_active || !tui_cells || !p)
        return;
    while (*p && x >= 0 && y >= 0 && x < tui_cols && y < tui_rows) {
        uint32_t cp;
        if (*p < 0x80u) {
            cp = *p++;
        } else if ((p[0] & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
            cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
            p += 2;
        } else if ((p[0] & 0xF0u) == 0xE0u &&
                   (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
            cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
                 ((uint32_t)(p[1] & 0x3Fu) << 6) |
                 (uint32_t)(p[2] & 0x3Fu);
            p += 3;
        } else {
            cp = '?';
            p++;
        }
        meteorit_tui_put_cell_cp(x, y, cp, fg, bg);
        x++;
    }
}

void meteorit_tui_set_cursor(int x, int y, int visible)
{
    int nv = visible ? 1 : 0;
    if (!tui_active || !tui_cells)
        return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= tui_cols) x = tui_cols - 1;
    if (y >= tui_rows) y = tui_rows - 1;
    if (x == tui_cursor_x && y == tui_cursor_y &&
        nv == tui_cursor_visible)
        return;
    tui_cursor_x = x;
    tui_cursor_y = y;
    tui_cursor_visible = nv;
    tui_dirty = 1;
}

void meteorit_tui_cursor_visibility(int visible)
{
    meteorit_tui_set_cursor(tui_cursor_x, tui_cursor_y, visible);
}

void meteorit_tui_present(void)
{
    if (tui_active)
        tui_render();
}

int meteorit_tui_poll_key(void)
{
    int key;
    unsigned mods;
    if (!tui_active)
        return 0;
    if (tui_qcount == 0)
        tui_pump_events();
    /* Закрытие окна крестиком должно завершать TUI-приложение, даже если
     * его собственный цикл не проверяет close_requested (mc/nano и др.). */
    if (tui_close_flag) {
        meteorit_tui_shutdown();
        delta_exit();
    }
    if (tui_qcount == 0) {
        if (tui_dirty)
            tui_render();
        if (tui_qcount == 0) {
            /* Не busy-loop: спим до прихода IPC-события/ввода, иначе
             * btop/nano/mc выжигают CPU и душат композитор. */
            (void)delta_ipc_wait(0u, 5u);
            return 0;
        }
    }
    key = tui_keys[tui_qhead];
    mods = tui_key_mods[tui_qhead];
    tui_qhead = (tui_qhead + 1u) % TUI_KEYQ;
    tui_qcount--;
    tui_last_mods = mods;
    return key;
}

unsigned meteorit_tui_mods(void)
{
    return tui_last_mods;
}

int meteorit_tui_mouse_state(int *x, int *y, unsigned *buttons)
{
    unsigned report;
    if (!tui_active)
        return 0;
    tui_pump_events();
    if (x) *x = tui_mouse_x;
    if (y) *y = tui_mouse_y;
    report = tui_mouse_buttons;
    if (tui_mouse_click_pending) {
        report = tui_mouse_report_buttons;
        tui_mouse_click_pending = 0;
    }
    if (buttons) *buttons = report;
    return 1;
}

void meteorit_tui_shutdown(void)
{
    if (!tui_active && !tui_ctx && !tui_win && !tui_dpy)
        return;
    if (tui_ctx) {
        dglMakeCurrent(0);
        dglDestroyContext(tui_ctx);
        tui_ctx = 0;
    }
    if (tui_font) {
        dglFontFree(tui_font);
        tui_font = 0;
    }
    if (tui_cells) { delta_free(tui_cells); tui_cells = 0; }
    if (tui_win) { meteorit_window_destroy(tui_win); tui_win = 0; }
    if (tui_dpy) { meteorit_shutdown(tui_dpy); tui_dpy = 0; }
    tui_surf = 0;
    tui_active = 0;
    tui_dirty = 0;
    tui_scroll_dmg_valid = 0;
    tui_scroll_dmg_rows = 0;
    tui_cols = tui_rows = 0;
}
