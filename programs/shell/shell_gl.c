/* shell_gl.c — OpenGL-рендер интерактивного shell: текст из dfnt/fbfont,
 * плавная прокрутка, курсор, полоса прокрутки и курсор мыши через
 * /system/src/meteorit (dgl) поверх DRM framebuffer. */

#include "libdelta.h"
#include "GL/gl.h"
#include "GL/dgl.h"
#include "meteorit/meteorit.h"
#include "shell_gl.h"
#include "glcursor.h"
#include "drivers/video/vga.h"

#define SHGL_MAX_COLS 96
#define SHGL_MAX_ROWS 42
#define SHGL_MAX_HIST 128
#define SHGL_MAX_STREAM (SHGL_MAX_HIST + SHGL_MAX_ROWS + 1)
#define SHGL_MAX_CELLS (SHGL_MAX_COLS * SHGL_MAX_STREAM)
#define SHGL_SNAP_CAP (sizeof(struct sys_screen_snapshot) + \
                       SHGL_MAX_CELLS * sizeof(struct sys_screen_cell))

static int active;
static int suspended;
static int need_snapshot;
static int dirty_any;
static int force_full;
static MeteoritDisplay *dpy;
static MeteoritWindow *win;
static void *fb_map;
static unsigned last_mode_ms;
static int W, H;
static DGLContext *ctx;
static dgl_surface_t surf;
static DGLFont *font;
static unsigned char *snap_buf;
static struct sys_screen_cell *prev_cells;
static struct sys_screen_cell *cells;
static struct sys_screen_snapshot *hdr;
static unsigned snap_cols, snap_rows, snap_stream, snap_hist;
static unsigned prev_cols, prev_rows, prev_stream, prev_hist;
static int prev_valid;
static int prev_cursor_x, prev_cursor_y;
static unsigned char row_dirty[SHGL_MAX_STREAM];
static uint32_t last_snap_ms;
static uint32_t last_render_ms;
static uint32_t shgl_clear_bg;
static int target_scroll;
static float scroll_pos;
static float scroll_from;
static uint32_t anim_start;
static uint32_t anim_dur;
static int animating;
static int mouse_known;
static int mouse_changed;
static int mouse_x, mouse_y;
static int mouse_old_x, mouse_old_y;
static int mouse_drawn_x = -1, mouse_drawn_y = -1;
static int pending_scroll;
static int scroll_status_dirty;
static unsigned base_w, base_h;
static unsigned home_w, home_h;

static void shgl_setup_gl(void);
static void shgl_release_fb(void);
static int shgl_acquire_fb(unsigned width, unsigned height, unsigned format,
                           unsigned pitch);
static void shgl_recover_mode(const MeteoritDisplayInfo *info);
static void shgl_draw_bg_span(int y, int col0, int count, int cw, int ch,
                              const dgl_cell_t *line);
static void shgl_redraw_rect_from(const struct sys_screen_cell *src,
                                  unsigned cols, unsigned rows,
                                  unsigned stream, unsigned hist,
                                  int px0, int py0, int px1, int py1);
static void shgl_erase_old_overlays(unsigned cols, unsigned rows,
                                    unsigned stream, unsigned hist);

static uint32_t shgl_cell_bg(const dgl_cell_t *cell)
{
    uint32_t v = cell->bg;
    return cell->bg_idx ? dglFontPaletteGet(v) : (v & 0xFFFFFFu);
}

static int shgl_clamp_scroll(int v)
{
    int max = snap_hist ? (int)snap_hist : 0;
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

static int shgl_row_equal(const struct sys_screen_cell *a,
                          const struct sys_screen_cell *b, unsigned n)
{
    const uint32_t *pa = (const uint32_t *)a;
    const uint32_t *pb = (const uint32_t *)b;
    unsigned i;
    for (i = 0; i < n; i++)
        if (pa[i] != pb[i]) return 0;
    return 1;
}

static void shgl_copy_row(struct sys_screen_cell *dst,
                          const struct sys_screen_cell *src, unsigned n)
{
    uint32_t *d = (uint32_t *)dst;
    const uint32_t *s = (const uint32_t *)src;
    unsigned i;
    for (i = 0; i < n; i++) d[i] = s[i];
}

static void shgl_mark_row(unsigned idx)
{
    if (idx < SHGL_MAX_STREAM) {
        row_dirty[idx] = 1;
        dirty_any = 1;
    }
}

static int shgl_take_snapshot(void)
{
    uint32_t need = delta_screen_snapshot(snap_buf, (uint32_t)SHGL_SNAP_CAP);
    unsigned old_cols, old_rows, old_stream, old_hist;
    unsigned r, total_rows;
    if (!need || need > SHGL_SNAP_CAP) return 0;
    hdr = (struct sys_screen_snapshot *)snap_buf;
    if (hdr->magic != SCREEN_SNAPSHOT_MAGIC ||
        hdr->version != SCREEN_SNAPSHOT_VERSION ||
        hdr->cols == 0 || hdr->cols > SHGL_MAX_COLS ||
        hdr->rows == 0 || hdr->rows > SHGL_MAX_ROWS ||
        hdr->cell_count > SHGL_MAX_CELLS) return 0;
    old_cols = snap_cols; old_rows = snap_rows;
    old_stream = snap_stream; old_hist = snap_hist;
    snap_cols = hdr->cols;
    snap_rows = hdr->rows;
    snap_stream = hdr->stream_rows;
    snap_hist = hdr->history_rows;
    cells = (struct sys_screen_cell *)(hdr + 1);
    if (target_scroll > (int)snap_hist) target_scroll = (int)snap_hist;
    if (target_scroll < 0) target_scroll = 0;
    if (scroll_pos > (float)snap_hist) scroll_pos = (float)snap_hist;

    {
        int geometry = !prev_valid || snap_cols != old_cols ||
                       snap_rows != old_rows || snap_stream != old_stream ||
                       snap_hist != old_hist;
        if (geometry) {
            int scroll_ok = prev_valid && snap_cols == old_cols &&
                            snap_rows == old_rows &&
                            snap_hist > old_hist &&
                            snap_stream > old_stream &&
                            (snap_hist - old_hist) ==
                                (snap_stream - old_stream) &&
                            target_scroll == 0 && !animating &&
                            scroll_pos == 0.0f;
            for (r = 0; r < SHGL_MAX_STREAM; r++) row_dirty[r] = 0;
            if (scroll_ok) {
                int status_diff = 1;
                if (snap_cols == old_cols && old_cols > 0 && prev_valid &&
                    snap_stream < SHGL_MAX_STREAM &&
                    old_stream < SHGL_MAX_STREAM)
                    status_diff = !shgl_row_equal(
                        &cells[snap_stream * snap_cols],
                        &prev_cells[old_stream * old_cols], snap_cols);
                shgl_erase_old_overlays(old_cols, old_rows, old_stream,
                                        old_hist);
                pending_scroll = (int)(snap_hist - old_hist);
                scroll_status_dirty = status_diff;
                force_full = 0;
            } else {
                pending_scroll = 0;
                scroll_status_dirty = 0;
                force_full = 1;
            }
            dirty_any = 1;
            if (snap_cols > 0) {
                total_rows = snap_stream + 1u;
                if (total_rows > SHGL_MAX_STREAM)
                    total_rows = SHGL_MAX_STREAM;
                for (r = 0; r < total_rows; r++)
                    shgl_copy_row(&prev_cells[r * snap_cols],
                                  &cells[r * snap_cols], snap_cols);
            }
        } else if (snap_cols > 0) {
            total_rows = snap_stream + 1u;
            if (total_rows > SHGL_MAX_STREAM)
                total_rows = SHGL_MAX_STREAM;
            for (r = 0; r < total_rows; r++) {
                struct sys_screen_cell *cur = &cells[r * snap_cols];
                struct sys_screen_cell *old = &prev_cells[r * snap_cols];
                if (!shgl_row_equal(cur, old, snap_cols)) {
                    row_dirty[r] = 1;
                    dirty_any = 1;
                }
                shgl_copy_row(old, cur, snap_cols);
            }
            if (prev_cursor_x != (int)hdr->cursor_x ||
                prev_cursor_y != (int)hdr->cursor_y) {
                if (prev_cursor_y >= 1 &&
                    (unsigned)prev_cursor_y < snap_rows) {
                    unsigned idx = snap_hist +
                                   (unsigned)(prev_cursor_y - 1);
                    if (idx < snap_stream) shgl_mark_row(idx);
                }
                if (hdr->cursor_y >= 1 && hdr->cursor_y < snap_rows) {
                    unsigned idx = snap_hist + (hdr->cursor_y - 1u);
                    if (idx < snap_stream) shgl_mark_row(idx);
                }
            }
        }
    }
    prev_cols = snap_cols;
    prev_rows = snap_rows;
    prev_stream = snap_stream;
    prev_hist = snap_hist;
    prev_cursor_x = (int)hdr->cursor_x;
    prev_cursor_y = (int)hdr->cursor_y;
    prev_valid = 1;
    return 1;
}

static void shgl_fill_line(unsigned stream_idx, dgl_cell_t *line)
{
    unsigned x;
    const struct sys_screen_cell *row = &cells[stream_idx * snap_cols];
    for (x = 0; x < snap_cols; x++) {
        line[x].ch = row[x].ch;
        line[x].fg = row[x].fg;
        line[x].bg = row[x].bg;
        line[x].fg_idx = 1;
        line[x].bg_idx = 1;
    }
}

static void shgl_setup_gl(void)
{
    glViewport(0, 0, W, H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, H, 0, -1, 1);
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

static void shgl_draw_row_bg(int y, int cols, int cw, int ch,
                             const dgl_cell_t *line, int force)
{
    int c;
    uint32_t first = shgl_cell_bg(&line[0]);
    uint32_t rgb = first;
    for (c = 0; c < cols; c++)
        if (shgl_cell_bg(&line[c]) != first) break;
    glDisable(GL_TEXTURE_2D);
    if (c == cols) {
        if (!force && first == shgl_clear_bg) return;
        glBegin(GL_QUADS);
        glColor4f((float)((first >> 16) & 255u) / 255.0f,
                  (float)((first >> 8) & 255u) / 255.0f,
                  (float)(first & 255u) / 255.0f, 1.0f);
        glVertex2f(0.0f, (float)y);
        glVertex2f((float)(cols * cw), (float)y);
        glVertex2f((float)(cols * cw), (float)(y + ch));
        glVertex2f(0.0f, (float)(y + ch));
        glEnd();
        return;
    }
    glBegin(GL_QUADS);
    for (c = 0; c < cols; c++) {
        float x0 = (float)(c * cw), y0 = (float)y;
        rgb = shgl_cell_bg(&line[c]);
        glColor4f((float)((rgb >> 16) & 255u) / 255.0f,
                  (float)((rgb >> 8) & 255u) / 255.0f,
                  (float)(rgb & 255u) / 255.0f, 1.0f);
        glVertex2f(x0, y0);
        glVertex2f(x0 + cw, y0);
        glVertex2f(x0 + cw, y0 + ch);
        glVertex2f(x0, y0 + ch);
    }
    glEnd();
}

static void shgl_draw_bg_span(int y, int col0, int count, int cw, int ch,
                              const dgl_cell_t *line)
{
    int c;
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    for (c = 0; c < count; c++) {
        float x0 = (float)((col0 + c) * cw), y0 = (float)y;
        uint32_t rgb = shgl_cell_bg(&line[c]);
        glColor4f((float)((rgb >> 16) & 255u) / 255.0f,
                  (float)((rgb >> 8) & 255u) / 255.0f,
                  (float)(rgb & 255u) / 255.0f, 1.0f);
        glVertex2f(x0, y0);
        glVertex2f(x0 + cw, y0);
        glVertex2f(x0 + cw, y0 + ch);
        glVertex2f(x0, y0 + ch);
    }
    glEnd();
}

static void shgl_draw_scrollbar(void)
{
    int cw = dglFontCellW(font);
    float tx = (float)(snap_cols * (unsigned)cw);
    float strip_w;
    if (tx >= (float)W) return;
    strip_w = (float)W - tx;
    if (strip_w > 4.0f) strip_w = 4.0f;
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glColor4f((float)((shgl_clear_bg >> 16) & 255u) / 255.0f,
              (float)((shgl_clear_bg >> 8) & 255u) / 255.0f,
              (float)(shgl_clear_bg & 255u) / 255.0f, 1.0f);
    glVertex2f(tx, 0.0f);
    glVertex2f(tx + strip_w, 0.0f);
    glVertex2f(tx + strip_w, (float)H);
    glVertex2f(tx, (float)H);
    glEnd();
    if (snap_hist > 0) {
        int ch = dglFontCellH(font);
        int live_rows = (int)snap_rows - 1;
        float th = (float)(H - ch);
        float thumb_h = th * (float)live_rows /
                        (float)(snap_stream ? snap_stream : 1);
        float maxoff = th - thumb_h;
        float pos = (float)target_scroll / (float)snap_hist;
        float ty = (float)ch + maxoff * (1.0f - pos);
        if (thumb_h < 12.0f) thumb_h = 12.0f;
        glBegin(GL_QUADS);
        glColor4f(0.08f, 0.12f, 0.18f, 0.75f);
        glVertex2f(tx, (float)ch);
        glVertex2f(tx + strip_w, (float)ch);
        glVertex2f(tx + strip_w, (float)H);
        glVertex2f(tx, (float)H);
        glColor4f(0.35f, 0.70f, 0.95f, 0.95f);
        glVertex2f(tx, ty);
        glVertex2f(tx + strip_w, ty);
        glVertex2f(tx + strip_w, ty + thumb_h);
        glVertex2f(tx, ty + thumb_h);
        glEnd();
    }
}

static void shgl_draw_input_cursor(void)
{
    int cw = dglFontCellW(font);
    int ch = dglFontCellH(font);
    if (scroll_pos < 0.02f && hdr->cursor_y >= 1 &&
        hdr->cursor_y < snap_rows && hdr->cursor_x < snap_cols) {
        float cx = (float)hdr->cursor_x * (float)cw + 1.0f;
        float cy = (float)hdr->cursor_y * (float)ch + (float)ch - 3.0f;
        glDisable(GL_TEXTURE_2D);
        glBegin(GL_QUADS);
        glColor4f(1.0f, 0.84f, 0.25f, 0.95f);
        glVertex2f(cx, cy);
        glVertex2f(cx + (float)cw - 2.0f, cy);
        glVertex2f(cx + (float)cw - 2.0f, cy + 3.0f);
        glVertex2f(cx, cy + 3.0f);
        glEnd();
    }
}

static void shgl_draw_mouse(void)
{
    if (mouse_known)
        glcursor_draw(ctx, mouse_x, mouse_y);
}

static void shgl_fill_bg_rect(int x, int y, int w, int h)
{
    uint32_t rgb = shgl_clear_bg;
    if (w <= 0 || h <= 0 || W <= 0 || H <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    glDisable(GL_TEXTURE_2D);
    glColor4f((float)((rgb >> 16) & 255u) / 255.0f,
              (float)((rgb >> 8) & 255u) / 255.0f,
              (float)(rgb & 255u) / 255.0f, 1.0f);
    glBegin(GL_QUADS);
    glVertex2f((float)x, (float)y);
    glVertex2f((float)(x + w), (float)y);
    glVertex2f((float)(x + w), (float)(y + h));
    glVertex2f((float)x, (float)(y + h));
    glEnd();
}

static int shgl_dmg_valid;
static int shgl_dmg_x0, shgl_dmg_y0, shgl_dmg_x1, shgl_dmg_y1;

static void shgl_damage_reset(void) { shgl_dmg_valid = 0; }
static void shgl_damage_add(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0 || W <= 0 || H <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    if (!shgl_dmg_valid) {
        shgl_dmg_x0 = x; shgl_dmg_y0 = y;
        shgl_dmg_x1 = x + w; shgl_dmg_y1 = y + h;
        shgl_dmg_valid = 1;
        return;
    }
    if (x < shgl_dmg_x0) shgl_dmg_x0 = x;
    if (y < shgl_dmg_y0) shgl_dmg_y0 = y;
    if (x + w > shgl_dmg_x1) shgl_dmg_x1 = x + w;
    if (y + h > shgl_dmg_y1) shgl_dmg_y1 = y + h;
}
static void shgl_damage_present(void)
{
    if (!win || !shgl_dmg_valid) return;
    if (shgl_dmg_x1 > shgl_dmg_x0 && shgl_dmg_y1 > shgl_dmg_y0)
        (void)meteorit_window_present_rect(win, 0, shgl_dmg_x0, shgl_dmg_y0,
                                            (unsigned)(shgl_dmg_x1 - shgl_dmg_x0),
                                            (unsigned)(shgl_dmg_y1 - shgl_dmg_y0));
    shgl_dmg_valid = 0;
}

static void shgl_render_full(void)
{
    int ch, cw, status_h, term_h, live_rows;
    float startf, frac;
    int base;
    dgl_cell_t line[SHGL_MAX_COLS];

    if (!active || !ctx || !font || !hdr || !cells) return;
    shgl_damage_reset();
    shgl_damage_add(0, 0, W, H);
    cw = dglFontCellW(font);
    ch = dglFontCellH(font);
    status_h = ch;
    term_h = H - status_h;
    live_rows = (int)snap_rows - 1;
    if (live_rows <= 0) live_rows = 1;

    shgl_setup_gl();

    {
        uint32_t bg = dglFontPaletteGet(FB_DEFAULT_BG);
        if (snap_stream > 0 && snap_cols > 0) {
            struct sys_screen_cell *c =
                &cells[((snap_stream - 1) * snap_cols) + (snap_cols - 1)];
            bg = dglFontPaletteGet(c->bg);
        }
        shgl_clear_bg = bg;
        glClearColor((float)((bg >> 16) & 255u) / 255.0f,
                     (float)((bg >> 8) & 255u) / 255.0f,
                     (float)(bg & 255u) / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    /* Плавная прокрутка: рисуем строки со сдвигом и scissor под статус-баром. */
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W, term_h > 0 ? term_h : 0);
    startf = (float)((int)snap_stream - live_rows) - scroll_pos;
    if (startf < 0.0f) startf = 0.0f;
    base = (int)startf;
    if ((float)base > startf) base--;
    frac = startf - (float)base;
    glPushMatrix();
    glTranslatef(0.0f, -frac * (float)ch, 0.0f);
    for (int k = 0; k <= live_rows; k++) {
        int idx = base + k;
        int y = status_h + k * ch;
        if (idx < 0 || (unsigned)idx >= snap_stream) continue;
        shgl_fill_line((unsigned)idx, line);
        shgl_draw_row_bg(y, (int)snap_cols, cw, ch, line, 0);
        dglDrawCellsGL(font, 0, y, (int)snap_cols, 1, line);
    }
    glPopMatrix();
    glDisable(GL_SCISSOR_TEST);

    /* Статусная строка (строка 0 сетки). */
    if (snap_stream < hdr->cell_count / (snap_cols ? snap_cols : 1)) {
        shgl_fill_line(snap_stream, line);
        shgl_draw_row_bg(0, (int)snap_cols, cw, ch, line, 0);
        dglDrawCellsGL(font, 0, 0, (int)snap_cols, 1, line);
    }

    shgl_draw_scrollbar();
    shgl_draw_input_cursor();
    shgl_draw_mouse();
    mouse_drawn_x = mouse_known ? mouse_x : -1;
    mouse_drawn_y = mouse_known ? mouse_y : -1;
    {
        unsigned r;
        for (r = 0; r < SHGL_MAX_STREAM; r++) row_dirty[r] = 0;
    }
}

static void shgl_render_scroll(int rows)
{
    int ch, cw, live_rows, shift, top, y, r;
    int start_idx, start_r;
    dgl_cell_t line[SHGL_MAX_COLS];
    uint32_t *fb;
    uint32_t stride;

    if (!active || !ctx || !font || !hdr || !cells || rows <= 0) return;
    cw = dglFontCellW(font);
    ch = dglFontCellH(font);
    shgl_damage_reset();
    if (scroll_status_dirty)
        shgl_damage_add(0, 0, W, H);
    else
        shgl_damage_add(0, ch, W, H - ch);
    scroll_status_dirty = 0;
    live_rows = (int)snap_rows - 1;
    if (live_rows <= 0) live_rows = 1;
    if (snap_cols > 0) {
        struct sys_screen_cell *c =
            &cells[((snap_stream - 1) * snap_cols) + (snap_cols - 1)];
        shgl_clear_bg = dglFontPaletteGet(c->bg);
    }
    shift = rows * ch;
    top = ch;
    if (shift > 0 && shift < H - top) {
        fb = (uint32_t *)fb_map;
        stride = surf.pitch / 4u;
        for (y = top; y + shift < H; y++) {
            uint32_t *dst = fb + (uint64_t)y * stride;
            const uint32_t *src = fb + (uint64_t)(y + shift) * stride;
            if ((W & 1) == 0) {
                uint64_t *d64 = (uint64_t *)dst;
                const uint64_t *s64 = (const uint64_t *)src;
                for (int x = 0; x < W / 2; x++) d64[x] = s64[x];
            } else {
                for (int x = 0; x < W; x++) dst[x] = src[x];
            }
        }
    }
    shgl_setup_gl();
    start_idx = (int)snap_stream - live_rows;
    start_r = live_rows - rows + 1;
    if (start_r < 1) start_r = 1;
    for (r = start_r; r <= live_rows; r++) {
        int stream_idx = start_idx + (r - 1);
        if (stream_idx < 0 || (unsigned)stream_idx >= snap_stream) continue;
        shgl_fill_line((unsigned)stream_idx, line);
        shgl_draw_row_bg(r * ch, (int)snap_cols, cw, ch, line, 1);
        dglDrawCellsGL(font, 0, r * ch, (int)snap_cols, 1, line);
    }
    if (snap_cols > 0) {
        shgl_fill_line(snap_stream, line);
        shgl_draw_row_bg(0, (int)snap_cols, cw, ch, line, 1);
        dglDrawCellsGL(font, 0, 0, (int)snap_cols, 1, line);
    }
    shgl_draw_scrollbar();
    shgl_draw_input_cursor();
    shgl_draw_mouse();
    mouse_drawn_x = mouse_known ? mouse_x : -1;
    mouse_drawn_y = mouse_known ? mouse_y : -1;
}

static void shgl_redraw_rect_from(const struct sys_screen_cell *src,
                                  unsigned cols, unsigned rows,
                                  unsigned stream, unsigned hist,
                                  int px0, int py0, int px1, int py1)
{
    int cw, ch, r0, r1, c0, c1, r, c;
    int live_rows, start_idx, cell_px1;
    dgl_cell_t line[SHGL_MAX_COLS];

    if (!src || cols == 0 || rows == 0 || !font) return;
    cw = dglFontCellW(font);
    ch = dglFontCellH(font);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > W) px1 = W;
    if (py1 > H) py1 = H;
    if (px1 <= px0 || py1 <= py0) return;
    r0 = py0 / ch;
    r1 = (py1 - 1) / ch;
    if (r0 < 0) r0 = 0;
    if (r1 >= (int)rows) r1 = (int)rows - 1;
    cell_px1 = (int)(cols * (unsigned)cw);
    if (px0 >= cell_px1 || px1 <= 0) return;
    c0 = px0 / cw;
    c1 = (px1 - 1) / cw;
    if (c0 < 0) c0 = 0;
    if (c1 >= (int)cols) c1 = (int)cols - 1;
    live_rows = (int)rows - 1;
    if (live_rows <= 0) live_rows = 1;
    start_idx = (int)stream - live_rows;
    shgl_setup_gl();
    for (r = r0; r <= r1; r++) {
        int stream_idx;
        int y = r * ch;
        if (r == 0)
            stream_idx = (int)stream;
        else
            stream_idx = start_idx + (r - 1);
        if (stream_idx < 0 || (unsigned)stream_idx > stream) continue;
        for (c = c0; c <= c1; c++) {
            const struct sys_screen_cell *sc =
                &src[(unsigned)stream_idx * cols + (unsigned)c];
            line[c - c0].ch = sc->ch;
            line[c - c0].fg = sc->fg;
            line[c - c0].bg = sc->bg;
            line[c - c0].fg_idx = 1;
            line[c - c0].bg_idx = 1;
        }
        shgl_draw_bg_span(y, c0, c1 - c0 + 1, cw, ch, line);
        dglDrawCellsGL(font, c0 * cw, y, c1 - c0 + 1, 1, line);
    }
}

static void shgl_erase_old_overlays(unsigned cols, unsigned rows,
                                    unsigned stream, unsigned hist)
{
    if (cols == 0 || rows == 0 || !prev_cells || !font) return;
    if (mouse_drawn_x >= 0 && mouse_drawn_y >= 0) {
        shgl_redraw_rect_from(prev_cells, cols, rows, stream, hist,
                              mouse_drawn_x - MOUSE_CURSOR_HOTSPOT_X,
                              mouse_drawn_y - MOUSE_CURSOR_HOTSPOT_Y,
                              mouse_drawn_x - MOUSE_CURSOR_HOTSPOT_X +
                                  MOUSE_CURSOR_WIDTH,
                              mouse_drawn_y - MOUSE_CURSOR_HOTSPOT_Y +
                                  MOUSE_CURSOR_HEIGHT);
    }
    if (prev_cursor_x >= 0 && prev_cursor_x < (int)cols &&
        prev_cursor_y >= 1 && prev_cursor_y < (int)rows) {
        int cw = dglFontCellW(font);
        int ch = dglFontCellH(font);
        int x0 = prev_cursor_x * cw;
        int y0 = prev_cursor_y * ch;
        shgl_redraw_rect_from(prev_cells, cols, rows, stream, hist,
                              x0, y0, x0 + cw, y0 + ch);
    }
}

/* Перерисовать ячейки под прямоугольником курсора мыши. */
static void shgl_redraw_under_rect(int mx, int my)
{
    if (!hdr || !cells || snap_cols == 0 || snap_rows == 0) return;
    shgl_redraw_rect_from(cells, snap_cols, snap_rows, snap_stream, snap_hist,
                          mx - MOUSE_CURSOR_HOTSPOT_X,
                          my - MOUSE_CURSOR_HOTSPOT_Y,
                          mx - MOUSE_CURSOR_HOTSPOT_X + MOUSE_CURSOR_WIDTH,
                          my - MOUSE_CURSOR_HOTSPOT_Y + MOUSE_CURSOR_HEIGHT);
}

static void shgl_render_partial(int mouse_moved, int old_mx, int old_my)
{
    int ch, cw, status_h, live_rows, start_idx;
    dgl_cell_t line[SHGL_MAX_COLS];
    unsigned r;

    if (!active || !ctx || !font || !hdr || !cells || !prev_valid) return;
    cw = dglFontCellW(font);
    ch = dglFontCellH(font);
    status_h = ch;
    live_rows = (int)snap_rows - 1;
    if (live_rows <= 0) live_rows = 1;
    start_idx = (int)snap_stream - live_rows;
    shgl_damage_reset();
    if (mouse_moved && old_mx >= 0 && old_my >= 0)
        shgl_damage_add(old_mx - MOUSE_CURSOR_HOTSPOT_X,
                        old_my - MOUSE_CURSOR_HOTSPOT_Y,
                        MOUSE_CURSOR_WIDTH, MOUSE_CURSOR_HEIGHT);
    if (mouse_moved && mouse_known)
        shgl_damage_add(mouse_x - MOUSE_CURSOR_HOTSPOT_X,
                        mouse_y - MOUSE_CURSOR_HOTSPOT_Y,
                        MOUSE_CURSOR_WIDTH, MOUSE_CURSOR_HEIGHT);

    shgl_setup_gl();
    if (mouse_moved && old_mx >= 0 && old_my >= 0) {
        shgl_fill_bg_rect(old_mx - MOUSE_CURSOR_HOTSPOT_X,
                          old_my - MOUSE_CURSOR_HOTSPOT_Y,
                          MOUSE_CURSOR_WIDTH, MOUSE_CURSOR_HEIGHT);
        shgl_redraw_under_rect(old_mx, old_my);
    }

    if (dirty_any) {
        for (r = 0; r <= snap_stream && r < SHGL_MAX_STREAM; r++) {
            if (!row_dirty[r]) continue;
            if (r == snap_stream) {
                shgl_fill_line(r, line);
                shgl_damage_add(0, 0, (int)(snap_cols * (unsigned)cw), ch);
                shgl_draw_row_bg(0, (int)snap_cols, cw, ch, line, 1);
                dglDrawCellsGL(font, 0, 0, (int)snap_cols, 1, line);
            } else if ((int)r >= start_idx &&
                       (int)r < start_idx + live_rows) {
                int y = status_h + ((int)r - start_idx) * ch;
                shgl_fill_line(r, line);
                shgl_damage_add(0, y, (int)(snap_cols * (unsigned)cw), ch);
                shgl_draw_row_bg(y, (int)snap_cols, cw, ch, line, 1);
                dglDrawCellsGL(font, 0, y, (int)snap_cols, 1, line);
            }
            row_dirty[r] = 0;
        }
    }
    shgl_draw_scrollbar();
    shgl_draw_input_cursor();
    shgl_draw_mouse();
    mouse_drawn_x = mouse_known ? mouse_x : -1;
    mouse_drawn_y = mouse_known ? mouse_y : -1;
}

void shgl_invalidate(void)
{
    need_snapshot = 1;
}

void shgl_scroll_reset(void)
{
    if (target_scroll == 0 && scroll_pos == 0.0f && !animating)
        return;
    target_scroll = 0;
    scroll_from = scroll_pos;
    anim_start = delta_uptime_ms();
    anim_dur = 70u;
    animating = 1;
    dirty_any = 1;
}

void shgl_scroll_add(int lines)
{
    uint32_t now;
    int old;
    if (!active) return;
    old = target_scroll;
    target_scroll = shgl_clamp_scroll(target_scroll + lines);
    if (target_scroll == old) return;
    scroll_from = scroll_pos;
    anim_start = delta_uptime_ms();
    now = (uint32_t)(target_scroll - old);
    if ((int)now < 0) now = (uint32_t)(-((int)now));
    anim_dur = 45u + now * 10u;
    if (anim_dur > 110u) anim_dur = 110u;
    animating = 1;
    dirty_any = 1;
}

void shgl_mouse_event(int x, int y)
{
    if (!active || suspended) return;
    if (!mouse_known) {
        mouse_known = 1;
        mouse_x = x;
        mouse_y = y;
        mouse_old_x = -1;
        mouse_old_y = -1;
        mouse_changed = 1;
        return;
    }
    if (x != mouse_x || y != mouse_y) {
        mouse_old_x = mouse_drawn_x;
        mouse_old_y = mouse_drawn_y;
        mouse_x = x;
        mouse_y = y;
        mouse_changed = 1;
    }
}

void shgl_tick(void)
{
    uint32_t now;
    int live;
    int rendered = 0;
    if (!active || suspended) return;
    now = delta_uptime_ms();
    if (now - last_mode_ms >= 250u) {
        MeteoritDisplayInfo di;
        last_mode_ms = now;
        if (dpy && meteorit_get_display_info(dpy, &di) == 0 &&
            di.width && di.height && di.bpp == 32u &&
            (di.width != (unsigned)W || di.height != (unsigned)H))
            shgl_recover_mode(&di);
        if (!active || suspended)
            return;
    }
    if (animating) {
        uint32_t el = now - anim_start;
        if (el >= anim_dur) {
            scroll_pos = (float)target_scroll;
            animating = 0;
            dirty_any = 1;
            force_full = 1;
        } else {
            float t = (float)el / (float)anim_dur;
            float inv = 1.0f - t;
            float e = 1.0f - inv * inv * inv;
            scroll_pos = scroll_from + ((float)target_scroll - scroll_from) * e;
        }
    }
    if (need_snapshot || now - last_snap_ms >= 500u) {
        if (shgl_take_snapshot()) {
            need_snapshot = 0;
            last_snap_ms = now;
        }
    }
    live = !animating && target_scroll == 0 && scroll_pos == 0.0f;
    if (!live) {
        if (now - last_render_ms >= 25u || force_full || dirty_any) {
            shgl_render_full();
            rendered = 1;
            mouse_changed = 0;
            dirty_any = 0;
            last_render_ms = now;
            if (live) force_full = 0;
        }
    } else if (force_full || pending_scroll > 0 || dirty_any || mouse_changed) {
        if (force_full) {
            shgl_render_full();
            force_full = 0;
            pending_scroll = 0;
            dirty_any = 0;
            mouse_changed = 0;
        } else if (pending_scroll > 0) {
            int ps = pending_scroll;
            pending_scroll = 0;
            shgl_render_scroll(ps);
            dirty_any = 0;
            mouse_changed = 0;
        } else {
            shgl_render_partial(mouse_changed, mouse_old_x, mouse_old_y);
            dirty_any = 0;
            mouse_changed = 0;
        }
        rendered = 1;
        last_render_ms = now;
    }
    if (rendered)
        shgl_damage_present();
}

void shgl_redraw_now(void)
{
    if (!active || suspended) return;
    need_snapshot = 1;
    shgl_tick();
}

static void shgl_release_fb(void)
{
    if (win) {
        meteorit_window_destroy(win);
        win = 0;
    }
    fb_map = NULL;
    surf.pixels = NULL;
}

static int shgl_acquire_fb(unsigned width, unsigned height, unsigned format,
                           unsigned pitch)
{
    MeteoritWindowDesc desc;
    MeteoritSurface *ms;
    unsigned i;
    (void)width; (void)height; (void)format; (void)pitch;
    if (!dpy) return 0;
    for (i = 0; i < sizeof(desc); i++) ((unsigned char *)&desc)[i] = 0;
    desc.flags = METEORIT_WINDOW_FULLSCREEN;
    desc.title[0] = 's'; desc.title[1] = 'h'; desc.title[2] = 'e';
    desc.title[3] = 'l'; desc.title[4] = 'l'; desc.title[5] = '\0';
    if (meteorit_window_create(dpy, &desc, &win) != 0 || !win)
        return 0;
    ms = meteorit_window_surface(win);
    if (!ms || !ms->pixels || ms->width <= 0 || ms->height <= 0) {
        meteorit_window_destroy(win);
        win = 0;
        return 0;
    }
    W = ms->width;
    H = ms->height;
    surf.pixels = ms->pixels;
    surf.width = ms->width;
    surf.height = ms->height;
    surf.pitch = ms->pitch;
    surf.format = ms->format;
    fb_map = ms->pixels;
    return 1;
}

void shgl_suspend(void)
{
    if (!active || suspended) return;
    delta_vga_shadow_mode(0);
    shgl_release_fb();
    suspended = 1;
}

static void shgl_recover_mode(const MeteoritDisplayInfo *info)
{
    if (!active || suspended || !info || !info->width || !info->height)
        return;
    shgl_release_fb();
    if (!shgl_acquire_fb(info->width, info->height, info->format,
                         info->pitch))
        return;
    if (!ctx) {
        ctx = dglCreateContextSurface(&surf, 0, 0, 0);
        if (!ctx) {
            shgl_release_fb();
            return;
        }
        font = dglFontLoadBuiltin(NULL);
        if (font)
            (void)dglFontLoadFile(font, "/system/fonts/cyrillic.dfnt");
    } else if (dglAttachSurface(ctx, &surf, 0) != 0) {
        shgl_release_fb();
        return;
    }
    dglMakeCurrent(ctx);
    if (font) dglBindFont(font);
    base_w = info->width;
    base_h = info->height;
    home_w = info->width;
    home_h = info->height;
    prev_valid = 0;
    snap_cols = snap_rows = snap_stream = snap_hist = 0;
    need_snapshot = 1;
    dirty_any = 1;
    force_full = 1;
    pending_scroll = 0;
    scroll_status_dirty = 0;
    target_scroll = 0;
    scroll_pos = 0.0f;
    animating = 0;
    mouse_drawn_x = mouse_drawn_y = -1;
    delta_vga_shadow_mode(1);
}

void shgl_resume(void)
{
    MeteoritDisplayInfo di;
    if (!active || !suspended || !dpy) return;
    if (meteorit_get_display_info(dpy, &di) != 0 || di.bpp != 32u ||
        di.width == 0 || di.height == 0)
        return;
    base_w = di.width;
    base_h = di.height;
    if (!shgl_acquire_fb(di.width, di.height, di.format, di.pitch))
        return;
    if (dglAttachSurface(ctx, &surf, 0) != 0) {
        shgl_release_fb();
        return;
    }
    dglMakeCurrent(ctx);
    dglBindFont(font);
    suspended = 0;
    prev_valid = 0;
    snap_cols = snap_rows = snap_stream = snap_hist = 0;
    target_scroll = 0;
    scroll_pos = 0.0f;
    animating = 0;
    need_snapshot = 1;
    force_full = 1;
    dirty_any = 1;
    pending_scroll = 0;
    scroll_status_dirty = 0;
    mouse_drawn_x = mouse_drawn_y = -1;
    delta_vga_shadow_mode(1);
}

int shgl_set_resolution(unsigned width, unsigned height, unsigned bpp)
{
    MeteoritDisplayInfo di;

    if (!active || suspended || !dpy || !width || !height || bpp != 32u)
        return -1;
    if (meteorit_set_mode(dpy, width, height, bpp) != 0)
        return -1;
    if (meteorit_get_display_info(dpy, &di) != 0)
        return -1;
    if (di.width && di.height && di.bpp == 32u &&
        (di.width != (unsigned)W || di.height != (unsigned)H))
        shgl_recover_mode(&di);
    need_snapshot = 1;
    dirty_any = 1;
    force_full = 1;
    last_mode_ms = delta_uptime_ms();
    return 0;
}

int shgl_active(void) { return active; }

int shgl_is_suspended(void) { return suspended; }

int shgl_can_resume_after_external(void)
{
    struct sys_drm_info di;

    if (!active)
        return 0;
    if (delta_drm_info(0, &di) != 1)
        return 1;
    if (di.current_fb != 1u)
        return 0;
    if (home_w && home_h && (di.width != home_w || di.height != home_h))
        return 0;
    return 1;
}

int shgl_init(void)
{
    MeteoritDisplayInfo di;
    if (!dpy && meteorit_init(&dpy) != 0)
        return 0;
    if (meteorit_get_display_info(dpy, &di) != 0 || di.bpp != 32u ||
        di.width == 0 || di.height == 0) {
        meteorit_shutdown(dpy);
        dpy = 0;
        return 0;
    }
    base_w = di.width;
    base_h = di.height;
    home_w = di.width;
    home_h = di.height;
    if (!shgl_acquire_fb(di.width, di.height, di.format, di.pitch)) {
        meteorit_shutdown(dpy);
        dpy = 0;
        return 0;
    }
    ctx = dglCreateContextSurface(&surf, 0, 0, 0);
    if (!ctx) {
        shgl_release_fb();
        meteorit_shutdown(dpy);
        dpy = 0;
        return 0;
    }
    dglMakeCurrent(ctx);
    font = dglFontLoadBuiltin(NULL);
    if (!font) {
        dglDestroyContext(ctx);
        dglMakeCurrent(NULL);
        shgl_release_fb();
        meteorit_shutdown(dpy);
        dpy = 0;
        return 0;
    }
    (void)dglFontLoadFile(font, "/system/fonts/cyrillic.dfnt");
    dglBindFont(font);
    snap_buf = (unsigned char *)delta_alloc((unsigned)SHGL_SNAP_CAP);
    prev_cells = (struct sys_screen_cell *)delta_alloc(
        (unsigned)(sizeof(struct sys_screen_cell) * SHGL_MAX_CELLS));
    if (!snap_buf || !prev_cells) {
        if (snap_buf) delta_free(snap_buf);
        if (prev_cells) delta_free(prev_cells);
        snap_buf = NULL;
        prev_cells = NULL;
        dglFontFree(font);
        dglDestroyContext(ctx);
        dglMakeCurrent(NULL);
        shgl_release_fb();
        meteorit_shutdown(dpy);
        dpy = 0;
        return 0;
    }
    hdr = NULL;
    cells = NULL;
    prev_valid = 0;
    snap_cols = snap_rows = snap_stream = snap_hist = 0;
    mouse_known = 0;
    mouse_changed = 0;
    last_snap_ms = 0;
    last_render_ms = 0;
    last_mode_ms = 0;
    need_snapshot = 1;
    dirty_any = 1;
    force_full = 1;
    pending_scroll = 0;
    scroll_status_dirty = 0;
    mouse_drawn_x = mouse_drawn_y = -1;
    active = 1;
    suspended = 0;
    delta_vga_shadow_mode(1);
    return 1;
}
