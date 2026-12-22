/* /system/bin/env-desktop.elf — пример графического рабочего стола DeltaOS
 * в стиле Windows 98 на Meteorit GUI/DGL. Рисует обои, значки и панель задач
 * (без TUI/VGA); шрифты latin/cyrillic/symbols/emoji грузятся из /system/fonts. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"

static void copy_str(char *d, unsigned cap, const char *s)
{
    unsigned i = 0;
    while (s && s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static uint32_t utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t cp;
    if (!*p) return 0;
    if (p[0] < 0x80) { cp = p[0]; *pp += 1; return cp; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        cp = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
        *pp += 2; return cp;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        cp = ((uint32_t)(p[0] & 0x0F) << 12) |
             ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
        *pp += 3; return cp;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        cp = ((uint32_t)(p[0] & 0x07) << 18) |
             ((uint32_t)(p[1] & 0x3F) << 12) |
             ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
        *pp += 4; return cp;
    }
    *pp += 1; return '?';
}
static void draw_text(DGLContext *ctx, DGLFont *font, int x, int y,
                      const char *text, uint32_t fg, uint32_t bg,
                      int max_cells)
{
    dgl_cell_t cells[96];
    int n = 0;
    const char *p = text;
    while (p && *p && n < 96 && n < max_cells) {
        uint32_t cp = utf8_next(&p);
        if (!cp) break;
        cells[n].ch = cp;
        cells[n].fg = fg;
        cells[n].bg = bg;
        cells[n].fg_idx = 0;
        cells[n].bg_idx = 0;
        n++;
    }
    if (n > 0) {
        dglMakeCurrent(ctx);
        dglDrawCellsGL(font, x, y, n, 1, cells);
    }
}
static void bevel(DGLContext *ctx, int x, int y, int w, int h,
                  uint32_t face, int sunken)
{
    dgl2dFillRect(ctx, x, y, w, h, face);
    if (!sunken) {
        dgl2dFillRect(ctx, x, y, w, 2, 0xFFFFFFFFu);
        dgl2dFillRect(ctx, x, y, 2, h, 0xFFFFFFFFu);
        dgl2dFillRect(ctx, x, y + h - 2, w, 2, 0xFF808080u);
        dgl2dFillRect(ctx, x + w - 2, y, 2, h, 0xFF000000u);
    } else {
        dgl2dFillRect(ctx, x, y, w, 2, 0xFF808080u);
        dgl2dFillRect(ctx, x, y, 2, h, 0xFF808080u);
        dgl2dFillRect(ctx, x, y + h - 2, w, 2, 0xFFFFFFFFu);
        dgl2dFillRect(ctx, x + w - 2, y, 2, h, 0xFFFFFFFFu);
    }
}
static void draw_icon(DGLContext *ctx, DGLFont *font, int x, int y,
                      const char *glyph, const char *label)
{
    bevel(ctx, x, y, 40, 36, 0xFFC0C0C0u, 0);
    draw_text(ctx, font, x + 8, y + 5, glyph, 0xFF000000u, 0xFFC0C0C0u, 4);
    draw_text(ctx, font, x - 4, y + 40, label, 0xFFFFFFFFu, 0xFF008080u, 16);
}
int delta_main(unsigned drive)
{
    MeteoritDisplay *dpy = 0;
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    MeteoritSurface *ws;
    DGLContext *ctx;
    DGLFont *font;
    dgl_surface_t ds;
    unsigned frames = 0;
    int running = 1;
    (void)drive;
    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("ENV-DESKTOP: FAIL no Meteorit display\n");
        if (dpy) meteorit_shutdown(dpy);
        return 1;
    }
    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    {
        unsigned ww = di.width > 960u ? 960u : di.width;
        unsigned hh = di.height > 624u ? 624u : di.height;
        wd.x = (int)((di.width - ww) / 2u);
        wd.y = (int)((di.height - hh) / 2u);
        wd.width = ww;
        wd.height = hh;
    }
    copy_str(wd.title, sizeof(wd.title), "DeltaOS Desktop");
    if (meteorit_window_create(dpy, &wd, &win) != 0 || !win) {
        delta_serial_print("ENV-DESKTOP: FAIL window\n");
        meteorit_shutdown(dpy);
        return 1;
    }
    ws = meteorit_window_surface(win);
    if (!ws || !ws->pixels || ws->width <= 0 || ws->height <= 0) {
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    ctx = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!ctx) {
        meteorit_window_destroy(win);
        meteorit_shutdown(dpy);
        return 1;
    }
    dglMakeCurrent(ctx);
    glViewport(0, 0, ws->width, ws->height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, ws->width, ws->height, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    font = dglFontLoadBuiltin(0);
    if (font) {
        (void)dglFontLoadFile(font, "/system/fonts/cyrillic.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/symbols.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/emoji.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/latin.dfnt");
        dglBindFont(font);
    }
    {
        int w = ws->width, h = ws->height;
        int taskbar_h = 32;
        int i;
        dgl2dClear(ctx, 0xFF008080u);
        static const char *icons[] = {
            "\xF0\x9F\x96\xA5", "\xF0\x9F\x97\x91", "\xF0\x9F\x8C\x90",
            "\xF0\x9F\x92\xBB", "\xF0\x9F\x93\x81", "\xE2\x9A\x99",
            "\xF0\x9F\x93\xA7", "\xF0\x9F\x8E\xA8"
        };
        static const char *labels[] = {
            "My Computer", "Recycle Bin", "Network", "Terminal",
            "Files", "Settings", "Mail", "Apps"
        };
        int cols = (w > 900) ? 2 : 1;
        for (i = 0; i < 8; i++) {
            int cx = 16 + (i % cols) * 130;
            int cy = 16 + (i / cols) * 88;
            draw_icon(ctx, font, cx, cy, icons[i], labels[i]);
        }
        /* Логотип/надпись в центре рабочего стола */
        draw_text(ctx, font, w / 2 - 150, h / 2 - 60,
                  "DeltaOS 98", 0xFFFFFFFFu, 0xFF008080u, 16);
        draw_text(ctx, font, w / 2 - 150, h / 2 - 30,
                  "Meteorit GUI " "\xE2\x98\xBA", 0xFFC0C0C0u, 0xFF008080u, 24);
        /* Панель задач */
        bevel(ctx, 0, h - taskbar_h, w, taskbar_h, 0xFFC0C0C0u, 0);
        bevel(ctx, 4, h - taskbar_h + 4, 78, taskbar_h - 8, 0xFFC0C0C0u, 0);
        draw_text(ctx, font, 14, h - taskbar_h + 10, "Start", 0xFF000000u,
                  0xFFC0C0C0u, 10);
        bevel(ctx, 90, h - taskbar_h + 4, 180, taskbar_h - 8,
              0xFF000080u, 1);
        draw_text(ctx, font, 100, h - taskbar_h + 10, "Desktop",
                  0xFFFFFFFFu, 0xFF000080u, 16);
        draw_text(ctx, font, w - 210, h - taskbar_h + 10,
                  "RAM ONLINE  " "\xE2\x98\xBA", 0xFF000000u,
                  0xFFC0C0C0u, 28);
    }
    (void)meteorit_window_present(win, frames++);
    delta_serial_print("ENV-DESKTOP: READY\n");
    while (running) {
        MeteoritEvent ev;
        while (meteorit_poll_event(&ev)) {
            if (ev.type == METEORIT_EVENT_CLOSE ||
                (ev.type == METEORIT_EVENT_KEY && ev.key == 27))
                running = 0;
        }
        delta_sleep_idle(10);
    }
    delta_serial_print("ENV-DESKTOP: QUIT\n");
    if (font) dglFontFree(font);
    dglDestroyContext(ctx);
    dglMakeCurrent(0);
    meteorit_window_destroy(win);
    meteorit_shutdown(dpy);
    return 0;
}
