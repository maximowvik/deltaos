#include <stddef.h>
#include "vga.h"
#include "fbfont.h"
#include "font.h"
#include "mouse_cursor.h"
#include "kernel/heap.h"
#include "kernel/printk.h"
#include "kernel/syscall.h"
#include "kernel/vt.h"
#include "kernel/process.h"
#include "kernel/bootconsole.h"

/* Cursor и text-mode cells (0xB8000) владеет отдельный модуль boot console
 * (kernel/bootconsole.c) — renderer делегирует text-mode путь туда. */

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long u64;

static int vga_vt_id(void)
{
    int id = proc_current_vt();
    return (id > 0 && vt_exists(id)) ? id : 0;
}

/* Row 0 belongs to the status bar in both backends. */
#define CONSOLE_TOP 1
#define STATUS_FG VGA_BRIGHTWHITE
#define STATUS_BG VGA_BLUE
#define FB_STATUS_BG 24

/* Курсор и text-mode cells (0xB8000) владеет отдельный модуль boot console
 * (kernel/bootconsole.c) — renderer делегирует text-mode путь туда. */

/* ------------------------------------------------------------------ */
/* Framebuffer backend (VBE linear framebuffer, 8 бит на пиксель)     */
/* Шрифт TrueType растеризован заранее; маски сглаживают края букв.  */
/* Цвет каждой ячейки хранится в теневой сетке (палитра 256 цветов).  */
/* ────────────────────────────────────────────────────────────────── */

#define FB_CELL_W  FBFONT_CELL_W   /* 12 */
#define FB_CELL_H  FBFONT_CELL_H   /* 24 */
#define FB_MAX_COLS 96  /* максимум сетки: 1280/12 = 106, ширина кадра 96 колонок */
#define FB_MAX_ROWS 42  /* максимум по высоте режима 1024/24 = 42 строки */

static inline void fb_outb(u16 port, u8 val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

/* Единый источник правды о палитре 256 цветов: RGB-значения индексов 0-255.
 * Используется и при загрузке в VGA DAC, и при альфа-блендинге глифов. */
static const u8 fb_palette_rgb[256][3] = {
    /* 0-15: классическая VGA */
    {0x00,0x00,0x00}, {0x00,0x00,0xAA}, {0x00,0xAA,0x00}, {0x00,0xAA,0xAA},
    {0xAA,0x00,0x00}, {0xAA,0x00,0xAA}, {0xAA,0x55,0x00}, {0xAA,0xAA,0xAA},
    {0x55,0x55,0x55}, {0x55,0x55,0xFF}, {0x55,0xFF,0x55}, {0x55,0xFF,0xFF},
    {0xFF,0x55,0x55}, {0xFF,0x55,0xFF}, {0xFF,0xFF,0x55}, {0xFF,0xFF,0xFF},
    /* 16-231: куб 6x6x6 */
    {0x00,0x00,0x00},{0x00,0x00,0x5F},{0x00,0x00,0x87},{0x00,0x00,0xAF},{0x00,0x00,0xD7},{0x00,0x00,0xFF},
    {0x00,0x5F,0x00},{0x00,0x5F,0x5F},{0x00,0x5F,0x87},{0x00,0x5F,0xAF},{0x00,0x5F,0xD7},{0x00,0x5F,0xFF},
    {0x00,0x87,0x00},{0x00,0x87,0x5F},{0x00,0x87,0x87},{0x00,0x87,0xAF},{0x00,0x87,0xD7},{0x00,0x87,0xFF},
    {0x00,0xAF,0x00},{0x00,0xAF,0x5F},{0x00,0xAF,0x87},{0x00,0xAF,0xAF},{0x00,0xAF,0xD7},{0x00,0xAF,0xFF},
    {0x00,0xD7,0x00},{0x00,0xD7,0x5F},{0x00,0xD7,0x87},{0x00,0xD7,0xAF},{0x00,0xD7,0xD7},{0x00,0xD7,0xFF},
    {0x00,0xFF,0x00},{0x00,0xFF,0x5F},{0x00,0xFF,0x87},{0x00,0xFF,0xAF},{0x00,0xFF,0xD7},{0x00,0xFF,0xFF},
    {0x5F,0x00,0x00},{0x5F,0x00,0x5F},{0x5F,0x00,0x87},{0x5F,0x00,0xAF},{0x5F,0x00,0xD7},{0x5F,0x00,0xFF},
    {0x5F,0x5F,0x00},{0x5F,0x5F,0x5F},{0x5F,0x5F,0x87},{0x5F,0x5F,0xAF},{0x5F,0x5F,0xD7},{0x5F,0x5F,0xFF},
    {0x5F,0x87,0x00},{0x5F,0x87,0x5F},{0x5F,0x87,0x87},{0x5F,0x87,0xAF},{0x5F,0x87,0xD7},{0x5F,0x87,0xFF},
    {0x5F,0xAF,0x00},{0x5F,0xAF,0x5F},{0x5F,0xAF,0x87},{0x5F,0xAF,0xAF},{0x5F,0xAF,0xD7},{0x5F,0xAF,0xFF},
    {0x5F,0xD7,0x00},{0x5F,0xD7,0x5F},{0x5F,0xD7,0x87},{0x5F,0xD7,0xAF},{0x5F,0xD7,0xD7},{0x5F,0xD7,0xFF},
    {0x5F,0xFF,0x00},{0x5F,0xFF,0x5F},{0x5F,0xFF,0x87},{0x5F,0xFF,0xAF},{0x5F,0xFF,0xD7},{0x5F,0xFF,0xFF},
    {0x87,0x00,0x00},{0x87,0x00,0x5F},{0x87,0x00,0x87},{0x87,0x00,0xAF},{0x87,0x00,0xD7},{0x87,0x00,0xFF},
    {0x87,0x5F,0x00},{0x87,0x5F,0x5F},{0x87,0x5F,0x87},{0x87,0x5F,0xAF},{0x87,0x5F,0xD7},{0x87,0x5F,0xFF},
    {0x87,0x87,0x00},{0x87,0x87,0x5F},{0x87,0x87,0x87},{0x87,0x87,0xAF},{0x87,0x87,0xD7},{0x87,0x87,0xFF},
    {0x87,0xAF,0x00},{0x87,0xAF,0x5F},{0x87,0xAF,0x87},{0x87,0xAF,0xAF},{0x87,0xAF,0xD7},{0x87,0xAF,0xFF},
    {0x87,0xD7,0x00},{0x87,0xD7,0x5F},{0x87,0xD7,0x87},{0x87,0xD7,0xAF},{0x87,0xD7,0xD7},{0x87,0xD7,0xFF},
    {0x87,0xFF,0x00},{0x87,0xFF,0x5F},{0x87,0xFF,0x87},{0x87,0xFF,0xAF},{0x87,0xFF,0xD7},{0x87,0xFF,0xFF},
    {0xAF,0x00,0x00},{0xAF,0x00,0x5F},{0xAF,0x00,0x87},{0xAF,0x00,0xAF},{0xAF,0x00,0xD7},{0xAF,0x00,0xFF},
    {0xAF,0x5F,0x00},{0xAF,0x5F,0x5F},{0xAF,0x5F,0x87},{0xAF,0x5F,0xAF},{0xAF,0x5F,0xD7},{0xAF,0x5F,0xFF},
    {0xAF,0x87,0x00},{0xAF,0x87,0x5F},{0xAF,0x87,0x87},{0xAF,0x87,0xAF},{0xAF,0x87,0xD7},{0xAF,0x87,0xFF},
    {0xAF,0xAF,0x00},{0xAF,0xAF,0x5F},{0xAF,0xAF,0x87},{0xAF,0xAF,0xAF},{0xAF,0xAF,0xD7},{0xAF,0xAF,0xFF},
    {0xAF,0xD7,0x00},{0xAF,0xD7,0x5F},{0xAF,0xD7,0x87},{0xAF,0xD7,0xAF},{0xAF,0xD7,0xD7},{0xAF,0xD7,0xFF},
    {0xAF,0xFF,0x00},{0xAF,0xFF,0x5F},{0xAF,0xFF,0x87},{0xAF,0xFF,0xAF},{0xAF,0xFF,0xD7},{0xAF,0xFF,0xFF},
    {0xD7,0x00,0x00},{0xD7,0x00,0x5F},{0xD7,0x00,0x87},{0xD7,0x00,0xAF},{0xD7,0x00,0xD7},{0xD7,0x00,0xFF},
    {0xD7,0x5F,0x00},{0xD7,0x5F,0x5F},{0xD7,0x5F,0x87},{0xD7,0x5F,0xAF},{0xD7,0x5F,0xD7},{0xD7,0x5F,0xFF},
    {0xD7,0x87,0x00},{0xD7,0x87,0x5F},{0xD7,0x87,0x87},{0xD7,0x87,0xAF},{0xD7,0x87,0xD7},{0xD7,0x87,0xFF},
    {0xD7,0xAF,0x00},{0xD7,0xAF,0x5F},{0xD7,0xAF,0x87},{0xD7,0xAF,0xAF},{0xD7,0xAF,0xD7},{0xD7,0xAF,0xFF},
    {0xD7,0xD7,0x00},{0xD7,0xD7,0x5F},{0xD7,0xD7,0x87},{0xD7,0xD7,0xAF},{0xD7,0xD7,0xD7},{0xD7,0xD7,0xFF},
    {0xD7,0xFF,0x00},{0xD7,0xFF,0x5F},{0xD7,0xFF,0x87},{0xD7,0xFF,0xAF},{0xD7,0xFF,0xD7},{0xD7,0xFF,0xFF},
    {0xFF,0x00,0x00},{0xFF,0x00,0x5F},{0xFF,0x00,0x87},{0xFF,0x00,0xAF},{0xFF,0x00,0xD7},{0xFF,0x00,0xFF},
    {0xFF,0x5F,0x00},{0xFF,0x5F,0x5F},{0xFF,0x5F,0x87},{0xFF,0x5F,0xAF},{0xFF,0x5F,0xD7},{0xFF,0x5F,0xFF},
    {0xFF,0x87,0x00},{0xFF,0x87,0x5F},{0xFF,0x87,0x87},{0xFF,0x87,0xAF},{0xFF,0x87,0xD7},{0xFF,0x87,0xFF},
    {0xFF,0xAF,0x00},{0xFF,0xAF,0x5F},{0xFF,0xAF,0x87},{0xFF,0xAF,0xAF},{0xFF,0xAF,0xD7},{0xFF,0xAF,0xFF},
    {0xFF,0xD7,0x00},{0xFF,0xD7,0x5F},{0xFF,0xD7,0x87},{0xFF,0xD7,0xAF},{0xFF,0xD7,0xD7},{0xFF,0xD7,0xFF},
    {0xFF,0xFF,0x00},{0xFF,0xFF,0x5F},{0xFF,0xFF,0x87},{0xFF,0xFF,0xAF},{0xFF,0xFF,0xD7},{0xFF,0xFF,0xFF},
    /* 232-255: оттенки серого */
    {0x08,0x08,0x08},{0x12,0x12,0x12},{0x1C,0x1C,0x1C},{0x26,0x26,0x26},
    {0x30,0x30,0x30},{0x3A,0x3A,0x3A},{0x44,0x44,0x44},{0x4E,0x4E,0x4E},
    {0x58,0x58,0x58},{0x62,0x62,0x62},{0x6C,0x6C,0x6C},{0x76,0x76,0x76},
    {0x80,0x80,0x80},{0x8A,0x8A,0x8A},{0x94,0x94,0x94},{0x9E,0x9E,0x9E},
    {0xA8,0xA8,0xA8},{0xB2,0xB2,0xB2},{0xBC,0xBC,0xBC},{0xC6,0xC6,0xC6},
    {0xD0,0xD0,0xD0},{0xDA,0xDA,0xDA},{0xE4,0xE4,0xE4},{0xEE,0xEE,0xEE},
};

/* Загрузить палитру в VGA DAC (порты 0x3C8/0x3C9).
 * BIOS не гарантирует содержимое DAC в VBE-режимах, поэтому прошиваем сами.
 * DAC 6-битный — пишем значение >> 2. */
static void fb_load_palette(void)
{
    fb_outb(0x3C8, 0); /* начиная с индекса 0 */
    for (u32 i = 0; i < 256; i++) {
        fb_outb(0x3C9, fb_palette_rgb[i][0] >> 2);
        fb_outb(0x3C9, fb_palette_rgb[i][1] >> 2);
        fb_outb(0x3C9, fb_palette_rgb[i][2] >> 2);
    }
}

/* Ближайший по RGB индекс в палитре (линейный поиск, 256 итераций) */
static u8 fb_nearest(u8 r, u8 g, u8 b)
{
    u32 best = 0;
    u32 best_d = 0xFFFFFFFFu;
    for (u32 i = 0; i < 256; i++) {
        int dr = (int)r - fb_palette_rgb[i][0];
        int dg = (int)g - fb_palette_rgb[i][1];
        int db = (int)b - fb_palette_rgb[i][2];
        u32 d = (u32)(dr * dr + dg * dg + db * db);
        if (d < best_d) { best_d = d; best = i; }
        if (d == 0) break;
    }
    return (u8)best;
}

/* Кэш индексов для последней пары цветов: не ищем оттенок заново для каждого пикселя. */
static u8 fb_blend(u8 bg, u8 fg, u8 a)
{
    static u8 last_fg, last_bg, shades[256], valid[256];
    if (a == 0 || bg == fg) return bg;
    if (a == 255) return fg;

    if (fg != last_fg || bg != last_bg) {
        last_fg = fg;
        last_bg = bg;
        for (u32 i = 0; i < 256; i++)
            valid[i] = 0;
    }
    if (!valid[a]) {
        int ia = a, ib = 255 - ia;
        u8 r = (u8)((fb_palette_rgb[bg][0] * ib + fb_palette_rgb[fg][0] * ia + 127) / 255);
        u8 g = (u8)((fb_palette_rgb[bg][1] * ib + fb_palette_rgb[fg][1] * ia + 127) / 255);
        u8 b = (u8)((fb_palette_rgb[bg][2] * ib + fb_palette_rgb[fg][2] * ia + 127) / 255);
        shades[a] = fb_nearest(r, g, b);
        valid[a] = 1;
    }
    return shades[a];
}

static int g_gfx = 0;
static u32 g_fb_bpp = 8;      /* 8 = VBE палитра, 32 = UEFI GOP */
static u32 g_fb_format = 0;   /* FB_FORMAT_BGR / FB_FORMAT_RGB (bootinfo.h) */
static volatile u8 *g_fb = 0;
static u32 g_pitch = 0, g_w = 0, g_h = 0;
static u32 g_cols = VGA_WIDTH, g_rows = VGA_HEIGHT;
static u16 g_chars[FB_MAX_COLS * FB_MAX_ROWS]; /* тень сетки: Unicode BMP */
static u8 g_fg[FB_MAX_COLS * FB_MAX_ROWS];    /* тень сетки: цвет текста */
static u8 g_bg[FB_MAX_COLS * FB_MAX_ROWS];    /* тень сетки: цвет фона */
static int fb_drawn_x = -1, fb_drawn_y = -1;  /* где нарисован курсор */

/* ---- Прокрутка истории консоли (scrollback) ---------------------- */
/* Кольцевой буфер строк, ушедших вверх за пределы консоли. Позволяет
 * колесиком мыши листать старый вывод; при новом выводе вид сбрасывается
 * на «живой» экран. Работает для framebuffer-консоли. */
#define SB_LINES 128
#define SB_CELLS (SB_LINES * FB_MAX_COLS)
static u16 *sb_ch;
static u8 *sb_fg;
static u8 *sb_bg;
static unsigned sb_start;   /* индекс самой старой строки в кольце */
static unsigned sb_count;   /* число сохранённых строк */
static int sb_view;         /* на сколько строк прокручено вверх (0 = live) */

/* ---- Графический курсор мыши -------------------------------------- */
/* SVG-исходник assets/cursors/default.svg растеризован в
 * mouse_cursor.h; здесь хранится фон под курсором, чтобы текст и
 * прокрутка не затирали его и не оставляли «хвостов» при движении. */
static int fb_mouse_x = 0, fb_mouse_y = 0;
static int fb_mouse_visible = 0;
static int fb_mouse_drawn = 0;
static int fb_mouse_nest = 0;
static int fb_mouse_saved_x = 0, fb_mouse_saved_y = 0;
static u32 *fb_mouse_bg;

/* Режим теневой сетки: OpenGL-shell рисует экран сам из vga_screen_snapshot(),
 * поэтому ядру достаточно обновлять только текстовую сетку (g_chars/g_fg/g_bg),
 * без растеризации тысяч глифов в скрытый консольный framebuffer. */
static int fb_shadow_mode;
static int fb_fallback_com1;
int fb_shadow_active(void) { return fb_shadow_mode && g_gfx; }
void vga_set_fallback_com1(int enable) { fb_fallback_com1 = enable ? 1 : 0; }
int vga_fallback_com1(void) { return fb_fallback_com1; }

static u32 fb_get_raw(u32 x, u32 y)
{
    if (x >= g_w || y >= g_h)
        return 0;
    volatile u8 *line = g_fb + (u32)y * g_pitch;
    if (g_fb_bpp == 32)
        return ((volatile u32 *)line)[x];
    return line[x];
}

static void fb_set_raw(u32 x, u32 y, u32 value)
{
    if (x >= g_w || y >= g_h)
        return;
    volatile u8 *line = g_fb + (u32)y * g_pitch;
    if (g_fb_bpp == 32)
        ((volatile u32 *)line)[x] = value;
    else
        line[x] = (u8)value;
}

static u32 fb_pack_rgb(u8 r, u8 g, u8 b)
{
    /* Та же раскладка, что и в fb_pixel(): она зависит от fb_format. */
    if (g_fb_format == DELTA_FMT_XBGR8888_LE)
        return (u32)r | ((u32)g << 8) | ((u32)b << 16);
    return (u32)b | ((u32)g << 8) | ((u32)r << 16);
}

/* Индекс палитры -> значение пикселя для текущего backend'а */
static u32 fb_pixel(u8 idx)
{
    if (g_fb_bpp == 32) {
        u32 r = fb_palette_rgb[idx][0];
        u32 g = fb_palette_rgb[idx][1];
        u32 b = fb_palette_rgb[idx][2];
        /* FB_FORMAT_RGB=1: память R,G,B -> dword 0x00BBGGRR;
           FB_FORMAT_BGR=0: память B,G,R -> dword 0x00RRGGBB. */
        return g_fb_format == DELTA_FMT_XBGR8888_LE ? (b << 16) | (g << 8) | r
                                  : (r << 16) | (g << 8) | b;
    }
    return idx;
}

static void fb_mouse_restore(void)
{
    if (!g_gfx || !fb_mouse_drawn || !fb_mouse_bg)
        return;
    for (u32 y = 0; y < MOUSE_CURSOR_HEIGHT; y++) {
        u32 yy = (u32)fb_mouse_saved_y + y;
        for (u32 x = 0; x < MOUSE_CURSOR_WIDTH; x++) {
            u32 xx = (u32)fb_mouse_saved_x + x;
            if (xx < g_w && yy < g_h)
                fb_set_raw(xx, yy, fb_mouse_bg[y * MOUSE_CURSOR_WIDTH + x]);
        }
    }
    fb_mouse_drawn = 0;
}

static void fb_mouse_paint_pixel(u32 x, u32 y, u32 raw_bg, u8 alpha, u8 color)
{
    if (alpha == 0) {
        fb_set_raw(x, y, raw_bg);
        return;
    }
    if (alpha == 255) {
        fb_set_raw(x, y, fb_pixel(color));
        return;
    }
    if (g_fb_bpp == 32) {
        u8 br, bg, bb, fr, fg, fb;
        u32 raw_fg = fb_pixel(color);
        if (g_fb_format == DELTA_FMT_XBGR8888_LE) {
            br = (u8)(raw_bg & 0xFF);
            bg = (u8)((raw_bg >> 8) & 0xFF);
            bb = (u8)((raw_bg >> 16) & 0xFF);
            fr = (u8)(raw_fg & 0xFF);
            fg = (u8)((raw_fg >> 8) & 0xFF);
            fb = (u8)((raw_fg >> 16) & 0xFF);
        } else {
            bb = (u8)(raw_bg & 0xFF);
            bg = (u8)((raw_bg >> 8) & 0xFF);
            br = (u8)((raw_bg >> 16) & 0xFF);
            fb = (u8)(raw_fg & 0xFF);
            fg = (u8)((raw_fg >> 8) & 0xFF);
            fr = (u8)((raw_fg >> 16) & 0xFF);
        }
        u32 r = ((u32)br * (255 - alpha) + (u32)fr * alpha + 127) / 255;
        u32 g = ((u32)bg * (255 - alpha) + (u32)fg * alpha + 127) / 255;
        u32 b = ((u32)bb * (255 - alpha) + (u32)fb * alpha + 127) / 255;
        fb_set_raw(x, y, fb_pack_rgb((u8)r, (u8)g, (u8)b));
    } else {
        u8 bg_idx = (u8)raw_bg;
        fb_set_raw(x, y, fb_blend(bg_idx, color, alpha));
    }
}

static void fb_mouse_paint(void)
{
    if (!g_gfx || !fb_mouse_visible || fb_mouse_drawn || fb_shadow_mode)
        return;
    if (!fb_mouse_bg) {
        fb_mouse_bg = (u32 *)kmalloc(sizeof(u32) * MOUSE_CURSOR_WIDTH * MOUSE_CURSOR_HEIGHT);
        if (!fb_mouse_bg)
            return;
    }

    fb_mouse_saved_x = fb_mouse_x - MOUSE_CURSOR_HOTSPOT_X;
    fb_mouse_saved_y = fb_mouse_y - MOUSE_CURSOR_HOTSPOT_Y;

    for (u32 y = 0; y < MOUSE_CURSOR_HEIGHT; y++) {
        int yy = fb_mouse_saved_y + (int)y;
        for (u32 x = 0; x < MOUSE_CURSOR_WIDTH; x++) {
            int xx = fb_mouse_saved_x + (int)x;
            if (xx < 0 || yy < 0 || (u32)xx >= g_w || (u32)yy >= g_h)
                continue;
            u32 raw = fb_get_raw((u32)xx, (u32)yy);
            fb_mouse_bg[y * MOUSE_CURSOR_WIDTH + x] = raw;
            fb_mouse_paint_pixel((u32)xx, (u32)yy, raw,
                                 mouse_cursor_alpha[y][x],
                                 mouse_cursor_color[y][x]);
        }
    }
    fb_mouse_drawn = 1;
}

/* Все операции над framebuffer'ом прячут курсор на время рисования,
 * а затем возвращают его поверх нового содержимого. Вложенные вызовы
 * (например, fb_scroll -> fb_fill_rect) считаются через nest. */
static void fb_mouse_hide(void)
{
    if (fb_mouse_nest++ == 0)
        fb_mouse_restore();
}

static void fb_mouse_show(void)
{
    if (fb_mouse_nest > 0)
        fb_mouse_nest--;
    if (fb_mouse_nest == 0)
        fb_mouse_paint();
}

static void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u8 c)
{
    u32 x_end = x + w;
    if (fb_shadow_mode)
        return;
    if (g_gfx)
        fb_mouse_hide();
    if (x_end > g_w)
        x_end = g_w;
    if (g_fb_bpp == 32) {
        u32 pix = fb_pixel(c);
        u64 pair = ((u64)pix << 32) | pix;
        for (u32 row = 0; row < h; row++) {
            u32 yy = y + row;
            volatile u32 *line32;
            u32 xx;
            if (yy >= g_h || x >= x_end)
                continue;
            line32 = (volatile u32 *)(g_fb + yy * g_pitch);
            xx = x;
            if ((xx & 1u) && xx < x_end)
                line32[xx++] = pix;
            for (; xx + 1u < x_end; xx += 2u)
                *(volatile u64 *)(line32 + xx) = pair;
            if (xx < x_end)
                line32[xx] = pix;
        }
    } else {
        for (u32 row = 0; row < h; row++) {
            u32 yy = y + row;
            volatile u8 *line;
            if (yy >= g_h || x >= x_end)
                continue;
            line = g_fb + yy * g_pitch;
            for (u32 xx = x; xx < x_end; xx++)
                line[xx] = c;
        }
    }
    if (g_gfx)
        fb_mouse_show();
}

/* Курсор мыши нужно прятать только если перерисовываемая область
 * пересекается с сохранённым прямоугольником курсора. Иначе каждый
 * символ вызывал бы дорогое alpha-смешивание 16x22 пикселей впустую
 * (полная перерисовка экрана TUI — тысячи ячеек). */
static int fb_mouse_touches(u32 x, u32 y, u32 w, u32 h)
{
    int mx0, my0, mx1, my1;

    if (!g_gfx || !fb_mouse_visible || !fb_mouse_drawn)
        return 0;
    mx0 = fb_mouse_saved_x;
    my0 = fb_mouse_saved_y;
    mx1 = mx0 + MOUSE_CURSOR_WIDTH;
    my1 = my0 + MOUSE_CURSOR_HEIGHT;
    return !((int)(x + w) <= mx0 || (int)x >= mx1 ||
             (int)(y + h) <= my0 || (int)y >= my1);
}

static void fb_draw_cell_vals(u32 cx, u32 cy, u32 ch, u8 fg, u8 bg)
{
    u32 px = cx * FB_CELL_W, py = cy * FB_CELL_H;
    const u8 *glyph;
    int touch;

    if (cx >= g_cols || cy >= g_rows)
        return;
    touch = fb_mouse_touches(px, py, FB_CELL_W, FB_CELL_H);
    if (touch)
        fb_mouse_hide();
    glyph = font_glyph(ch);
    if (!glyph)
        glyph = font_glyph('?');
    if (!glyph) {
        if (touch)
            fb_mouse_show();
        return;
    }

    if (ch == ' ') {
        /* Пробел в fbfont полностью прозрачный: заливаем фоном напрямую,
         * без обхода 288 прозрачных пикселей глифа. */
        if (g_fb_bpp == 32) {
            u32 raw = fb_pixel(bg);
            u64 pair = ((u64)raw << 32) | raw;
            for (u32 y = 0; y < FB_CELL_H; y++) {
                volatile u32 *line32;
                if (py + y >= g_h || px >= g_w)
                    break;
                line32 = (volatile u32 *)(g_fb + (u32)(py + y) * g_pitch) + px;
                for (u32 x = 0; x + 1u < FB_CELL_W; x += 2u)
                    *(volatile u64 *)(line32 + x) = pair;
            }
        } else {
            for (u32 y = 0; y < FB_CELL_H; y++) {
                volatile u8 *line;
                u32 lim = FB_CELL_W;
                if (py + y >= g_h)
                    break;
                line = g_fb + (u32)(py + y) * g_pitch + px;
                if (px + lim > g_w)
                    lim = g_w > px ? g_w - px : 0;
                for (u32 x = 0; x < lim; x++)
                    line[x] = bg;
            }
        }
        if (touch)
            fb_mouse_show();
        return;
    }

    if (g_fb_bpp == 32) {
        /* Прямой 32bpp alpha-blend: без поиска ближайшего цвета палитры
         * и без лишнего fb_pixel() на каждый пиксель глифа. */
        const u8 *bgc = fb_palette_rgb[bg];
        const u8 *fgc = fb_palette_rgb[fg];
        u32 bg_raw = fb_pixel(bg);
        u32 fg_raw = fb_pixel(fg);
        for (u32 y = 0; y < FB_CELL_H; y++) {
            volatile u32 *line32;
            const u8 *grow = glyph + y * FB_CELL_W;
            if (py + y >= g_h)
                break;
            line32 = (volatile u32 *)(g_fb + (u32)(py + y) * g_pitch);
            for (u32 x = 0; x < FB_CELL_W; x++) {
                u32 xx = px + x;
                u8 a;
                u32 raw;
                if (xx >= g_w)
                    continue;
                a = grow[x];
                if (a == 0u) {
                    raw = bg_raw;
                } else if (a == 255u) {
                    raw = fg_raw;
                } else {
                    u32 ia = a, ib = 255u - ia;
                    u8 r = (u8)((bgc[0] * ib + fgc[0] * ia + 127u) / 255u);
                    u8 g = (u8)((bgc[1] * ib + fgc[1] * ia + 127u) / 255u);
                    u8 b = (u8)((bgc[2] * ib + fgc[2] * ia + 127u) / 255u);
                    raw = fb_pack_rgb(r, g, b);
                }
                line32[xx] = raw;
            }
        }
    } else {
        for (u32 y = 0; y < FB_CELL_H; y++) {
            volatile u8 *line = g_fb + (u32)(py + y) * g_pitch;
            const u8 *grow = glyph + y * FB_CELL_W;
            for (u32 x = 0; x < FB_CELL_W; x++) {
                u32 xx = px + x;
                if (xx >= g_w || py + y >= g_h)
                    continue;
                line[xx] = fb_blend(bg, fg, grow[x]);
            }
        }
    }
    if (touch)
        fb_mouse_show();
}

static void fb_draw_cell(u32 cx, u32 cy)
{
    u32 idx;
    if (cx >= g_cols || cy >= g_rows)
        return;
    if (fb_shadow_mode)
        return;
    idx = cy * g_cols + cx;
    fb_draw_cell_vals(cx, cy, g_chars[idx], g_fg[idx], g_bg[idx]);
}

/* Сохранить верхнюю строку консоли (CONSOLE_TOP) в историю. */
void vga_scrollback_init(void)
{
    if (sb_ch && sb_fg && sb_bg)
        return;
    if (!sb_ch)
        sb_ch = (u16 *)kmalloc(sizeof(u16) * SB_CELLS);
    if (!sb_fg)
        sb_fg = (u8 *)kmalloc(SB_CELLS);
    if (!sb_bg)
        sb_bg = (u8 *)kmalloc(SB_CELLS);
    if (!sb_ch || !sb_fg || !sb_bg) {
        if (sb_ch)
            kfree(sb_ch);
        if (sb_fg)
            kfree(sb_fg);
        if (sb_bg)
            kfree(sb_bg);
        sb_ch = NULL;
        sb_fg = NULL;
        sb_bg = NULL;
    }
    sb_start = 0;
    sb_count = 0;
    sb_view = 0;
}

static void sb_push_line(void)
{
    unsigned idx;
    if (!sb_ch || !sb_fg || !sb_bg)
        return;
    if (sb_count == SB_LINES) {
        sb_start = (sb_start + 1) % SB_LINES;
        sb_count--;
    }
    idx = (sb_start + sb_count) % SB_LINES;
    for (u32 x = 0; x < g_cols; x++) {
        u32 si = CONSOLE_TOP * g_cols + x;
        u32 di = idx * FB_MAX_COLS + x;
        sb_ch[di] = g_chars[si];
        sb_fg[di] = g_fg[si];
        sb_bg[di] = g_bg[si];
    }
    sb_count++;
}

/* Перерисовать консольную область с учётом прокрутки. При sb_view == 0
 * показывается живая сетка, при sb_view > 0 верхние строки берутся из
 * истории, а нижние — из живой сетки. */
static void fb_redraw_view(void)
{
    int rows_console = (int)g_rows - CONSOLE_TOP;

    if (fb_shadow_mode)
        return;
    fb_drawn_x = fb_drawn_y = -1;
    if (g_gfx)
        fb_mouse_hide();
    for (int r = 0; r < rows_console; r++) {
        int stream = (int)sb_count - sb_view + r;
        int sy = CONSOLE_TOP + r;
        for (u32 x = 0; x < g_cols; x++) {
            u32 ch = ' ';
            u8 fg = FB_DEFAULT_FG, bg = FB_DEFAULT_BG;
            if (stream < (int)sb_count) {
                if (stream >= 0 && sb_ch && sb_fg && sb_bg) {
                    unsigned idx = (sb_start + (unsigned)stream) % SB_LINES;
                    u32 di = idx * FB_MAX_COLS + x;
                    ch = sb_ch[di];
                    fg = sb_fg[di];
                    bg = sb_bg[di];
                }
            } else {
                int live = stream - (int)sb_count; /* == r - sb_view */
                if (live >= 0 && live < rows_console) {
                    u32 si = (u32)(CONSOLE_TOP + live) * g_cols + x;
                    ch = g_chars[si];
                    fg = g_fg[si];
                    bg = g_bg[si];
                }
            }
            fb_draw_cell_vals(x, (u32)sy, ch, fg, bg);
        }
    }
    if (g_gfx)
        fb_mouse_show();
    if (sb_view == 0)
        vga_update_cursor_hw();
}

int vga_scrollback(int lines)
{
    int nv;
    int vt = vga_vt_id();

    if (vt)
        return vt_scrollback(vt, lines);
    if (!g_gfx)
        return 0;
    if (lines == 0) {
        if (sb_view == 0)
            return 0;
        sb_view = 0;
        fb_redraw_view();
        return 1;
    }
    nv = sb_view + lines;
    if (nv < 0)
        nv = 0;
    if (nv > (int)sb_count)
        nv = (int)sb_count;
    if (nv == sb_view)
        return 0;
    sb_view = nv;
    fb_redraw_view();
    return 1;
}

/* Перерисовать ячейку; on != 0 — подчёркнуть курсор (нижние 3 пикселя) */
static void fb_cursor_at(u32 cx, u32 cy, int on)
{
    if (fb_shadow_mode)
        return;
    fb_draw_cell(cx, cy);
    if (on) {
        /* Рисуем курсор напрямую в framebuffer без fb_fill_rect: он вызывает
         * fb_mouse_hide/show и перерисовывает знакоместо целиком, что даёт
         * мерцание. Только нижние 3 пикселя строки (подчёркивание). */
        u32 py = cy * FB_CELL_H + FB_CELL_H - 3;
        u32 px = cx * FB_CELL_W;
        u32 pix = fb_pixel(VGA_YELLOW);
        u64 pair = ((u64)pix << 32) | pix;
        if (g_fb_bpp == 32) {
            for (u32 dy = 0; dy < 3; dy++) {
                u32 yy = py + dy;
                volatile u32 *line;
                if (yy >= g_h) break;
                line = (volatile u32 *)(g_fb + yy * g_pitch) + px;
                line[0] = pix;
                for (u32 dx = 1; dx + 1 < FB_CELL_W; dx += 2)
                    *(volatile u64 *)(line + dx) = pair;
            }
        } else {
            for (u32 dy = 0; dy < 3; dy++) {
                u32 yy = py + dy;
                volatile u8 *line;
                if (yy >= g_h) break;
                line = g_fb + yy * g_pitch + px;
                for (u32 dx = 0; dx < FB_CELL_W; dx++) line[dx] = (u8)pix;
            }
        }
    }
}

static void fb_clear_pixels(u8 bg, u32 first_row)
{
    uint64_t first = (uint64_t)g_pitch * FB_CELL_H * first_row;
    uint64_t total = (uint64_t)g_pitch * g_h;

    if (g_gfx)
        fb_mouse_hide();
    if ((g_pitch & 3) == 0) {
        volatile u32 *p = (volatile u32 *)g_fb;
        u32 v = (g_fb_bpp == 32) ? fb_pixel(bg) : (u32)bg * 0x01010101u;
        for (uint64_t i = first / 4; i < total / 4; i++)
            p[i] = v;
    } else {
        for (uint64_t i = first; i < total; i++)
            g_fb[i] = bg;
    }
    if (g_gfx)
        fb_mouse_show();
}

static void fb_clear(u8 bg, u32 first_row)
{
    if (fb_shadow_mode) {
        for (u32 i = first_row * g_cols; i < g_cols * g_rows; i++) {
            g_chars[i] = ' ';
            g_fg[i] = FB_DEFAULT_FG;
            g_bg[i] = FB_DEFAULT_BG;
        }
        sb_view = 0;
        sb_count = 0;
        sb_start = 0;
        return;
    }
    fb_clear_pixels(bg, first_row);
    for (u32 i = first_row * g_cols; i < g_cols * g_rows; i++) {
        g_chars[i] = ' ';
        g_fg[i] = FB_DEFAULT_FG;
        g_bg[i] = FB_DEFAULT_BG;
    }
    sb_view = 0;
    sb_count = 0;
    sb_start = 0;
}

static void fb_scroll(void)
{
    sb_push_line();
    sb_view = 0;
    if (fb_shadow_mode) {
        for (u32 i = CONSOLE_TOP * g_cols; i < (g_rows - 1) * g_cols; i++) {
            g_chars[i] = g_chars[i + g_cols];
            g_fg[i] = g_fg[i + g_cols];
            g_bg[i] = g_bg[i + g_cols];
        }
        for (u32 i = (g_rows - 1) * g_cols; i < g_rows * g_cols; i++) {
            g_chars[i] = ' ';
            g_fg[i] = FB_DEFAULT_FG;
            g_bg[i] = FB_DEFAULT_BG;
        }
        return;
    }
    if (g_gfx)
        fb_mouse_hide();
    if (fb_drawn_x >= 0 && fb_drawn_y >= 0 &&
        (u32)fb_drawn_x < g_cols && (u32)fb_drawn_y < g_rows)
        fb_cursor_at((u32)fb_drawn_x, (u32)fb_drawn_y, 0);
    fb_drawn_x = fb_drawn_y = -1;

    /* Scroll only console rows; leave the status bar's pixels untouched. */
    uint64_t line_bytes = (uint64_t)g_pitch * FB_CELL_H;
    uint64_t total = (uint64_t)g_pitch * g_rows * FB_CELL_H;

    if ((g_pitch & 3) == 0) {
        volatile u32 *d = (volatile u32 *)g_fb;
        uint64_t words = total / 4, shift = line_bytes / 4;
        for (uint64_t i = shift * CONSOLE_TOP; i + shift < words; i++)
            d[i] = d[i + shift];
    } else {
        for (uint64_t i = line_bytes * CONSOLE_TOP; i + line_bytes < total; i++)
            g_fb[i] = g_fb[i + line_bytes];
    }

    fb_fill_rect(0, (g_rows - 1) * FB_CELL_H, g_w, FB_CELL_H, FB_DEFAULT_BG);

    /* Keep the shadow of row 0 intact as well. */
    for (u32 i = CONSOLE_TOP * g_cols; i < (g_rows - 1) * g_cols; i++) {
        g_chars[i] = g_chars[i + g_cols];
        g_fg[i] = g_fg[i + g_cols];
        g_bg[i] = g_bg[i + g_cols];
    }
    for (u32 i = (g_rows - 1) * g_cols; i < g_rows * g_cols; i++) {
        g_chars[i] = ' ';
        g_fg[i] = FB_DEFAULT_FG;
        g_bg[i] = FB_DEFAULT_BG;
    }
    if (g_gfx)
        fb_mouse_show();
}

static void fb_newline(void)
{
    boot_console_set_cursor(0, boot_console_cursor_y() + 1);
    if ((u32)boot_console_cursor_y() >= g_rows) {
        fb_scroll();
        boot_console_set_cursor(0, (int)g_rows - 1);
    }
    vga_update_cursor_hw();
}

static void fb_put_codepoint(u32 c, unsigned short fg_color, unsigned short bg_color)
{
    u8 fg;
    if (sb_view != 0) {
        sb_view = 0;
        if (g_gfx)
            fb_redraw_view();
    }
    fg = (fg_color == COLOR_DEFAULT) ? FB_DEFAULT_FG : (u8)fg_color;
    u8 bg = (bg_color == COLOR_DEFAULT) ? FB_DEFAULT_BG : (u8)bg_color;

    int cx = boot_console_cursor_x();
    int cy = boot_console_cursor_y();

    if (c == '\n') {
        fb_newline();
        return;
    }
    if (c == '\t') {
        int next = (cx + 4) & ~3;
        while (cx < next && (u32)cx < g_cols)
            cx++;
        if ((u32)cx >= g_cols) {
            cx = 0;
            boot_console_set_cursor(cx, cy);
            fb_newline();
            return;
        }
        boot_console_set_cursor(cx, cy);
        vga_update_cursor_hw();
        return;
    }

    if ((u32)cx >= g_cols) {
        boot_console_set_cursor(0, cy);
        fb_newline();
        cx = 0;
        cy = boot_console_cursor_y();
    }

    u32 idx = (u32)boot_console_cursor_y() * g_cols + (u32)boot_console_cursor_x();
    if (c > 0xFFFFu)
        c = 0xFFFDu;
    g_chars[idx] = (u16)c;
    g_fg[idx] = fg;
    g_bg[idx] = bg;
    fb_draw_cell((u32)boot_console_cursor_x(), (u32)boot_console_cursor_y());
    boot_console_set_cursor(boot_console_cursor_x() + 1, cy);
    vga_update_cursor_hw();
}

/* Перестроить теневую сетку и scrollback под новую ширину/высоту
 * консоли после modeset. Возвращает 1, если содержимое сохранено. */
static int vga_reflow_mode(u32 new_cols, u32 new_rows)
{
    u32 old_cols = g_cols, old_rows = g_rows;
    u32 old_live, new_live, old_sb, total_in;
    u32 ir, x, r;
    u16 *t_ch;
    u8 *t_fg, *t_bg;
    u32 out_rows = 0;
    u32 live_out_start = 0;
    int live_started = 0;
    u32 cursor_src_row = 0, cursor_src_col = 0;
    u32 cursor_abs_row = 0, cursor_col = 0;
    int cursor_found = 0;

    if (!sb_ch || !sb_fg || !sb_bg || old_cols == 0 || new_cols == 0 ||
        old_rows <= CONSOLE_TOP || new_rows <= CONSOLE_TOP)
        return 0;
    old_live = old_rows - CONSOLE_TOP;
    new_live = new_rows - CONSOLE_TOP;
    old_sb = sb_count > SB_LINES ? SB_LINES : sb_count;
    total_in = old_sb + old_live;
    if (total_in == 0 || total_in > SB_LINES + FB_MAX_ROWS)
        return 0;

    t_ch = (u16 *)kmalloc(sizeof(u16) * total_in * FB_MAX_COLS);
    t_fg = (u8 *)kmalloc(total_in * FB_MAX_COLS);
    t_bg = (u8 *)kmalloc(total_in * FB_MAX_COLS);
    if (!t_ch || !t_fg || !t_bg) {
        if (t_ch) kfree(t_ch);
        if (t_fg) kfree(t_fg);
        if (t_bg) kfree(t_bg);
        return 0;
    }
    for (ir = 0; ir < total_in; ir++) {
        for (x = 0; x < FB_MAX_COLS; x++) {
            u32 di = ir * FB_MAX_COLS + x;
            t_ch[di] = ' ';
            t_fg[di] = FB_DEFAULT_FG;
            t_bg[di] = FB_DEFAULT_BG;
        }
    }
    for (r = 0; r < old_sb; r++) {
        u32 idx = (sb_start + r) % SB_LINES;
        for (x = 0; x < old_cols && x < FB_MAX_COLS; x++) {
            u32 si = idx * FB_MAX_COLS + x;
            u32 di = r * FB_MAX_COLS + x;
            t_ch[di] = sb_ch[si];
            t_fg[di] = sb_fg[si];
            t_bg[di] = sb_bg[si];
        }
    }
    for (r = 0; r < old_live; r++) {
        u32 gy = CONSOLE_TOP + r;
        for (x = 0; x < old_cols && x < FB_MAX_COLS; x++) {
            u32 si = gy * old_cols + x;
            u32 di = (old_sb + r) * FB_MAX_COLS + x;
            t_ch[di] = g_chars[si];
            t_fg[di] = g_fg[si];
            t_bg[di] = g_bg[si];
        }
    }
    if (boot_console_cursor_y() >= (int)CONSOLE_TOP && (u32)boot_console_cursor_y() < old_rows) {
        cursor_src_row = old_sb + ((u32)boot_console_cursor_y() - CONSOLE_TOP);
        cursor_src_col = (u32)boot_console_cursor_x() < old_cols ? (u32)boot_console_cursor_x() :
                         (old_cols ? old_cols - 1u : 0u);
    } else {
        cursor_src_row = total_in - 1u;
        cursor_src_col = 0;
    }

    /* Сначала очищаем выходную сетку; временный буфер уже содержит
     * копию старого содержимого. */
    for (ir = 0; ir < new_cols * new_rows &&
               ir < FB_MAX_COLS * FB_MAX_ROWS; ir++) {
        g_chars[ir] = ' ';
        g_fg[ir] = FB_DEFAULT_FG;
        g_bg[ir] = FB_DEFAULT_BG;
    }
    sb_start = 0;
    sb_count = 0;
    sb_view = 0;

    for (ir = 0; ir < total_in; ir++) {
        u32 len = 0, need, chunks, c, base_out;
        if (!live_started && ir == old_sb) {
            live_out_start = out_rows;
            live_started = 1;
        }
        for (x = old_cols; x > 0; x--) {
            u16 ch = t_ch[ir * FB_MAX_COLS + x - 1u];
            if (ch != ' ' && ch != 0u) {
                len = x;
                break;
            }
        }
        need = len;
        if (ir == cursor_src_row && cursor_src_col >= need)
            need = cursor_src_col + 1u;
        chunks = need ? (need + new_cols - 1u) / new_cols : 1u;
        base_out = out_rows;
        if (ir == cursor_src_row) {
            cursor_abs_row = base_out + cursor_src_col / new_cols;
            cursor_col = cursor_src_col % new_cols;
            cursor_found = 1;
        }
        for (c = 0; c < chunks; c++) {
            u32 idx;
            if (sb_count == SB_LINES) {
                sb_start = (sb_start + 1u) % SB_LINES;
                sb_count--;
            }
            idx = (sb_start + sb_count) % SB_LINES;
            for (x = 0; x < new_cols; x++) {
                u32 src = c * new_cols + x;
                u32 di = idx * FB_MAX_COLS + x;
                if (src < len && src < old_cols) {
                    u32 si = ir * FB_MAX_COLS + src;
                    sb_ch[di] = t_ch[si];
                    sb_fg[di] = t_fg[si];
                    sb_bg[di] = t_bg[si];
                } else {
                    sb_ch[di] = ' ';
                    sb_fg[di] = FB_DEFAULT_FG;
                    sb_bg[di] = FB_DEFAULT_BG;
                }
            }
            sb_count++;
            out_rows++;
        }
    }

    {
        u32 cursor_live_row = 0, view_live_start = 0, view_start_abs;
        u32 first_logical = out_rows > sb_count ? out_rows - sb_count : 0u;
        if (cursor_found) {
            cursor_live_row = cursor_abs_row >= live_out_start ?
                              cursor_abs_row - live_out_start : 0u;
            if (cursor_live_row >= new_live)
                view_live_start = cursor_live_row - new_live + 1u;
        }
        view_start_abs = live_out_start + view_live_start;
        /* Берем видимые строки начиная с верха живой области (или сдвигаем
         * окно только если курсор не помещается), а не последние строки
         * потока — иначе пустые строки под контентом вытесняют текст. */
        for (r = 0; r < new_live; r++) {
            u32 logical = view_start_abs + r;
            if (logical >= first_logical && logical < out_rows) {
                u32 idx = (sb_start + (logical - first_logical)) % SB_LINES;
                for (x = 0; x < new_cols; x++) {
                    u32 di = (CONSOLE_TOP + r) * new_cols + x;
                    u32 si = idx * FB_MAX_COLS + x;
                    g_chars[di] = sb_ch[si];
                    g_fg[di] = sb_fg[si];
                    g_bg[di] = sb_bg[si];
                }
            }
        }
        if (view_start_abs > first_logical && sb_count > 0u) {
            u32 kept = view_start_abs - first_logical;
            if (kept > sb_count)
                kept = sb_count;
            sb_count = kept;
        } else {
            sb_count = 0;
        }
        if (cursor_found && cursor_live_row >= view_live_start &&
            cursor_live_row - view_live_start < new_live) {
            boot_console_set_cursor((int)cursor_col,
                                    (int)(CONSOLE_TOP +
                                        (cursor_live_row - view_live_start)));
        } else {
            boot_console_set_cursor(0, (int)(new_rows - 1u));
        }
    }
    kfree(t_ch);
    kfree(t_fg);
    kfree(t_bg);
    return 1;
}

void vga_init_framebuffer(unsigned long long addr, unsigned int pitch,
                          unsigned int width, unsigned int height,
                          unsigned int bpp, unsigned int fb_format)
{
    u32 new_cols, new_rows;
    int had_gfx;
    int preserve = 0;
    int reflow = 0;

    if (addr == 0 || width == 0 || height == 0 || pitch == 0)
        return;
    if (bpp != 8 && bpp != 32)
        return;
    /* Pitch должен покрывать реальное содержимое строки: иначе очистка,
     * отрисовка и вычисления размера пойдут за её границу. */
    {
        uint64_t row_bytes = (uint64_t)width * (bpp / 8);
        uint64_t total_bytes = (uint64_t)pitch * height;
        if ((uint64_t)pitch < row_bytes || total_bytes > 0xFFFFFFFFull)
            return;
    }
    if (g_gfx &&
        addr == (unsigned long long)(uintptr_t)g_fb &&
        pitch == g_pitch &&
        width == g_w &&
        height == g_h &&
        bpp == g_fb_bpp &&
        fb_format == g_fb_format) {
        /* Framebuffer одинаков — ничего не очищаем и не перерисовываем,
         * чтобы избежать мерцания при повторной инициализации. */
        fb_mouse_visible = 0;
        fb_mouse_drawn = 0;
        fb_mouse_nest = 0;
        return;
    }
    /* Зафиксировать параметры framebuffer: base/w/h/pitch/bpp/format. */
    klog_print(KLOG_INFO,
               "[video] framebuffer init: base=0x%llx %u x %u, pitch=%u, "
               "bpp=%u, format=%s\n",
               (unsigned long long)addr, width, height, pitch, bpp,
               bpp == 32 ?
                   (fb_format == DELTA_FMT_XBGR8888_LE ? "XBGR8888_LE" : "XRGB8888_LE")
                   : "RGB8(palette)");
    new_cols = width / FB_CELL_W;
    new_rows = height / FB_CELL_H;
    if (new_cols < 1 || new_rows <= CONSOLE_TOP)
        return;
    if (new_cols > FB_MAX_COLS) new_cols = FB_MAX_COLS;
    if (new_rows > FB_MAX_ROWS) new_rows = FB_MAX_ROWS;
    had_gfx = g_gfx;
    if (had_gfx) {
        if (new_cols == g_cols && new_rows == g_rows)
            preserve = 1;
        else
            reflow = vga_reflow_mode(new_cols, new_rows);
    }

    g_fb_bpp = bpp;
    g_fb_format = fb_format;
    g_fb = (volatile u8 *)(unsigned long)addr; /* identity-mapped: физ. == виртуальный */
    g_pitch = pitch;
    g_w = width;
    g_h = height;
    g_cols = new_cols;
    g_rows = new_rows;
    fb_mouse_visible = 0;
    fb_mouse_drawn = 0;
    fb_mouse_nest = 0;
    fb_mouse_x = (int)g_w / 2;
    fb_mouse_y = (int)g_h / 2;
    g_gfx = 1;
    if (g_fb_bpp == 8)
        fb_load_palette(); /* стандартная 256-цветная палитра (BIOS может не прошить её);
                              для GOP 32bpp палитра не нужна — цвета идут из RGB-таблицы */

    fb_drawn_x = fb_drawn_y = -1;
    if (!reflow && !preserve) {
        boot_console_set_cursor(0, CONSOLE_TOP);
        fb_clear(FB_DEFAULT_BG, 0);
    } else if (!fb_shadow_mode) {
        fb_clear_pixels(FB_DEFAULT_BG, 0);
        for (u32 yy = 0; yy < g_rows; yy++)
            for (u32 xx = 0; xx < g_cols; xx++)
                fb_draw_cell(xx, yy);
        vga_update_cursor_hw();
    }
    fb_fill_rect(g_cols * FB_CELL_W, 0, g_w - g_cols * FB_CELL_W,
                 FB_CELL_H, FB_STATUS_BG);
}

void vga_status_invalidate(void)
{
    u32 cols = g_gfx ? g_cols : VGA_WIDTH;

    for (u32 x = 0; x < cols && x < FB_MAX_COLS; x++)
        g_chars[x] = 0xFFFFu;
}

void vga_set_status_line(const char *left, const char *right)
{
    u32 cols = g_gfx ? g_cols : VGA_WIDTH;
    if (fb_shadow_mode) {
        /* Статусная строка только в теневой сетке: GL-shell рисует её сам. */
        u32 margin = cols > 2 ? 1 : 0, right_end = cols - margin;
        u32 right_len = 0, right_start, left_end, x;
        while (right[right_len]) ++right_len;
        if (right_len > right_end - margin) {
            right += right_len - (right_end - margin);
            right_len = right_end - margin;
        }
        right_start = right_end - right_len;
        left_end = right_len && right_start > margin ? right_start - 1 : right_start;
        for (x = 0; x < cols; ++x) {
            u32 ch = ' ';
            if (x >= right_start && x < right_end) ch = (u8)*right++;
            else if (x >= margin && x < left_end && *left) ch = (u8)*left++;
            if (g_chars[x] == (u16)ch && g_fg[x] == STATUS_FG &&
                g_bg[x] == FB_STATUS_BG)
                continue;
            g_chars[x] = (u16)ch;
            g_fg[x] = STATUS_FG;
            g_bg[x] = FB_STATUS_BG;
        }
        return;
    }
    u32 margin = cols > 2 ? 1 : 0;
    u32 right_end = cols - margin;
    u32 right_len = 0;
    while (right[right_len]) ++right_len;
    if (right_len > right_end - margin) {
        right += right_len - (right_end - margin);
        right_len = right_end - margin;
    }
    u32 right_start = right_end - right_len;
    u32 left_end = right_len && right_start > margin ? right_start - 1 : right_start;

    if (g_gfx)
        fb_mouse_hide();
    for (u32 x = 0; x < cols; ++x) {
        u32 ch = ' ';
        if (x >= right_start && x < right_end) ch = (u8)*right++;
        else if (x >= margin && x < left_end && *left) ch = (u8)*left++;

        if (g_gfx) {
            if (g_chars[x] == (u16)ch && g_fg[x] == STATUS_FG && g_bg[x] == FB_STATUS_BG)
                continue;
            g_chars[x] = (u16)ch;
            g_fg[x] = STATUS_FG;
            g_bg[x] = FB_STATUS_BG;
            fb_draw_cell(x, 0);
        } else {
            u16 cell = (VGA_COLOR(STATUS_FG, STATUS_BG) << 8) | (u8)ch;
            if (boot_console_cells()[x] != cell) boot_console_cells()[x] = cell;
        }
    }
    if (g_gfx)
        fb_mouse_show();
}

// Выводит один символ на экран в текущей позиции курсора
void print_char(
    char symbol,
    unsigned short fg_color,
    unsigned short bg_color
)
{
    int vt = vga_vt_id();
    if (vt) {
        vt_put_codepoint(vt, (unsigned char)symbol, fg_color, bg_color);
        return;
    }
    if (g_gfx) {
        /* Цветовой режим: fg/bg как в палитре 256 цветов */
        fb_put_codepoint((unsigned char)symbol, fg_color, bg_color);
        return;
    }

    /* Text-mode fallback: делегируем boot console (kernel/bootconsole.c) */
    boot_console_putc(symbol, fg_color, bg_color);
}

// вывод целочисленных значений
void print_dec(
    unsigned int num,
    unsigned short fg_color,
    unsigned short bg_color
)
{
    if (bg_color == COLOR_DEFAULT)
        bg_color = VGA_BLACK;
    if (fg_color == COLOR_DEFAULT)
        fg_color = VGA_WHITE;

    if (num > 0)
    {
        unsigned short nums[16]; // массив для чисел
        short real_nums = 0;      // количество чисел, запианных в массив

        // записываем числа в массив
        for (int i=0; num > 0 && i < 16; i++) {
            nums[i] = num % 10; // отделяем по 1 цифре от числа и записываем в массив
            num = num / 10;     // уменьшаем число
            real_nums++;        // увеличиваем количество записанных в массив цифр
        }
        // выводим числа начиная с конца
        for (int i=1; i < real_nums + 1; i++) {
            print_char(48 + nums[real_nums - i], fg_color, bg_color);
        }
    }
    else if (num == 0)
        print_char('0', fg_color, bg_color);
    else
        print_string("print_dec: Нельзя вывести число меньше 0", fg_color, bg_color);
}

// выводит числа в hex формате
// т.к любое передаваемое число будет ввиде обычного числа, то обрабатываем его в таком виде
void print_hex(
    unsigned int num,
    unsigned short fg_color,
    unsigned short bg_color
)
{
    if (bg_color == COLOR_DEFAULT)
        bg_color = VGA_BLACK;
    if (fg_color == COLOR_DEFAULT)
        fg_color = VGA_WHITE;

    if (num > 0)
    {
        unsigned short nums[16]; // массив для записи цифр
        short real_nums = 0; // количество цифр записанных в массив

        // разбиваем число на цифры
        for (int i=0; num > 0 && i < 16; i++) {
            nums[i] = num % 16;
            num = num / 16;
            real_nums++;
        }

        print_string("0x", fg_color, bg_color);

        // выводим число в 16ричном формате с проверкой на вывод букв
        for (int i=1; i < real_nums + 1 && i < 16; i++) {
            int d = nums[real_nums - i];
            if (d < 10) {
                print_char(48 + d, fg_color, bg_color);
            }
            else if (d >= 10) {
                print_char(55 + d, fg_color, bg_color);
            }
        }
    }
    else if (num == 0)
        print_string("0x00000", fg_color, bg_color);
    else
        print_string("print_hex: нельзя вывести число меньше 0", fg_color, bg_color);
}

// Выводит целую строку на экран
void print_string(
    const char *str,
    unsigned short fg_color,
    unsigned short bg_color
)
{
    if (!str)
        return;
    {
        int vt = vga_vt_id();
        if (vt) {
            while (*str) {
                unsigned adv = 0;
                unsigned cp = font_utf8_decode(str, &adv);
                if (!adv)
                    break;
                vt_put_codepoint(vt, cp, fg_color, bg_color);
                str += adv;
            }
            return;
        }
    }
    if (g_gfx) {
        while (*str) {
            unsigned adv = 0;
            unsigned cp = font_utf8_decode(str, &adv);
            if (!adv)
                break;
            fb_put_codepoint(cp, fg_color, bg_color);
            str += adv;
        }
        return;
    }
    /* Text-mode fallback: делегируем boot console (kernel/bootconsole.c) */
    boot_console_vputs(str, fg_color, bg_color);
}

// Очищает консоль под системной панелью
void clear_screen(void) {
    int vt = vga_vt_id();
    if (vt) {
        vt_clear(vt);
        return;
    }
    if (g_gfx) {
        fb_clear(FB_DEFAULT_BG, CONSOLE_TOP);
        boot_console_set_cursor(0, CONSOLE_TOP);
        fb_drawn_x = fb_drawn_y = -1;
        vga_update_cursor_hw();
        return;
    }

    /* Text-mode fallback: делегируем boot console */
    boot_console_clear();
}

// проматывает экран на строку вниз при переполнении его символами
void scroll_screen() {
    int vt = vga_vt_id();
    if (vt) {
        vt_scroll(vt);
        return;
    }
    if (g_gfx) {
        fb_scroll();
        return;
    }

    /* Text-mode fallback: делегируем boot console */
    boot_console_scroll();
}

void vga_put_cell_cp(int x, int y, unsigned int cp,
                     unsigned short fg_color, unsigned short bg_color)
{
    int vt = vga_vt_id();
    if (vt) {
        vt_put_cell_cp(vt, x, y, cp, fg_color, bg_color);
        return;
    }
    if (fb_fallback_com1) return;
    if (x < 0 || y < 0) return;
    if (g_gfx) {
        u8 fg, bg;
        u32 idx;
        if ((u32)x >= g_cols || (u32)y >= g_rows) return;
        fg = (fg_color == COLOR_DEFAULT) ? FB_DEFAULT_FG : (u8)fg_color;
        bg = (bg_color == COLOR_DEFAULT) ? FB_DEFAULT_BG : (u8)bg_color;
        idx = (u32)y * g_cols + (u32)x;
        if (cp > 0xFFFFu) cp = 0xFFFDu;
        g_chars[idx] = (u16)cp;
        g_fg[idx] = fg;
        g_bg[idx] = bg;
        fb_draw_cell((u32)x, (u32)y);
        return;
    }
    /* Text-mode fallback: делегируем boot console */
    boot_console_put_cell(x, y, cp, fg_color, bg_color);
}

void vga_put_cell(int x, int y, char c, unsigned short fg_color, unsigned short bg_color)
{
    vga_put_cell_cp(x, y, (unsigned char)c, fg_color, bg_color);
}

unsigned vga_screen_cols(void)
{
    int vt = vga_vt_id();
    if (vt)
        return vt_cols(vt);
    return g_gfx ? g_cols : VGA_WIDTH;
}

unsigned vga_screen_rows(void)
{
    int vt = vga_vt_id();
    if (vt)
        return vt_rows(vt);
    return g_gfx ? g_rows : VGA_HEIGHT;
}

/* ---- Программный курсор мыши (framebuffer) ------------------------- */

int vga_mouse_supported(void)
{
    return g_gfx ? 1 : 0;
}

void vga_mouse_set_pos(int x, int y)
{
    if (!g_gfx)
        return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if ((u32)x >= g_w) x = (int)g_w - 1;
    if ((u32)y >= g_h) y = (int)g_h - 1;
    if (fb_shadow_mode) {
        fb_mouse_x = x;
        fb_mouse_y = y;
        fb_mouse_visible = 1;
        return;
    }
    fb_mouse_hide();
    fb_mouse_x = x;
    fb_mouse_y = y;
    fb_mouse_visible = 1;
    fb_mouse_show();
}

void vga_mouse_move(int dx, int dy)
{
    if (!g_gfx)
        return;
    int nx = fb_mouse_x + dx;
    int ny = fb_mouse_y + dy;
    vga_mouse_set_pos(nx, ny);
}

void vga_mouse_center(void)
{
    if (!g_gfx)
        return;
    vga_mouse_set_pos((int)g_w / 2, (int)g_h / 2);
}

void vga_mouse_get_pos(int *x, int *y)
{
    if (x) *x = g_gfx ? fb_mouse_x : 0;
    if (y) *y = g_gfx ? fb_mouse_y : 0;
}

void vga_mouse_get_size(int *w, int *h)
{
    if (w) *w = g_gfx ? (int)g_w : 0;
    if (h) *h = g_gfx ? (int)g_h : 0;
}

void vga_mouse_overlay_hide(void)
{
    if (g_gfx)
        fb_mouse_hide();
}

void vga_mouse_overlay_show(void)
{
    if (g_gfx)
        fb_mouse_show();
}

// Установка курсора в заданные координаты (для корректного вывода)
void vga_update_cursor(int x, int y) {
    int vt = vga_vt_id();
    if (vt) {
        vt_set_cursor(vt, x, y);
        return;
    }
    int max_x = g_gfx ? (int)g_cols : VGA_WIDTH;
    int max_y = g_gfx ? (int)g_rows : VGA_HEIGHT;

    if (x < 0) x = 0;
    if (x > max_x) x = max_x;
    if (y < CONSOLE_TOP) y = CONSOLE_TOP;
    if (y >= max_y) y = max_y - 1;
    boot_console_set_cursor(x, y);
    vga_update_cursor_hw();
}

// Получение координат курсора
void vga_get_cursor(int *x, int *y) {
    int vt = vga_vt_id();
    if (vt) {
        vt_get_cursor(vt, x, y);
        return;
    }
    if (x) *x = boot_console_cursor_x();
    if (y) *y = boot_console_cursor_y();
}

// Удаление предыдущего символа на экране (бэкспейс)
void vga_backspace(void) {
    int vt = vga_vt_id();
    if (vt) {
        vt_backspace(vt);
        return;
    }
    if (g_gfx) {
        int cx = boot_console_cursor_x();
        int cy = boot_console_cursor_y();
        if (cx > 0) {
            u32 idx = (u32)cy * g_cols + (u32)(cx - 1);
            cx--;
            g_chars[idx] = ' ';
            g_fg[idx] = FB_DEFAULT_FG;
            g_bg[idx] = FB_DEFAULT_BG;
            boot_console_set_cursor(cx, cy);
            fb_draw_cell((u32)cx, (u32)cy);
            vga_update_cursor_hw();
        }
        return;
    }

    /* Text-mode fallback: делегируем boot console */
    boot_console_backspace();
}

// Аппаратный курсор (VGA CRT Controller, порты 0x3D4/0x3D5)
// жил в этом файле раньше; теперь владеет boot console (kernel/bootconsole.c).

// Обновить курсор до текущей позиции (x, y)
void vga_update_cursor_hw(void) {
    if (fb_shadow_mode)
        return;
    if (g_gfx) {
        if (fb_drawn_x >= 0 && fb_drawn_y >= 0 &&
            (u32)fb_drawn_x < g_cols && (u32)fb_drawn_y < g_rows)
            fb_cursor_at((u32)fb_drawn_x, (u32)fb_drawn_y, 0);

        int cx = boot_console_cursor_x();
        int cy = boot_console_cursor_y();
        if ((u32)cx < g_cols && (u32)cy < g_rows)
            fb_cursor_at((u32)cx, (u32)cy, 1);

        fb_drawn_x = cx;
        fb_drawn_y = cy;
        return;
    }

    /* Text-mode fallback: делегируем boot console */
    boot_console_update_hw();
}

// Инициализация аппаратного курсора: видимость, форма (подчёркивающий/блочный)
void vga_cursor_init(void) {
    if (g_gfx) {
        /* В графическом режиме курсор рисуется программно */
        vga_update_cursor_hw();
        return;
    }

    /* Text-mode fallback: делегируем boot console */
    boot_console_cursor_init();
}

// Включить/выключить аппаратный курсор
void vga_cursor_set_visibility(int visible) {
    if (g_gfx)
        return; /* видимость курсора в fb-консоли всегда включена */

    boot_console_set_visibility(visible);
}

// Установить границы формы курсора (top, bottom)
void vga_cursor_set_shape(int top, int bottom) {
    if (g_gfx)
        return;

    boot_console_set_shape(top, bottom);
}

/* -------------------------------------------------------------------
 * Сохранение/восстановление экрана для полноэкранных TUI-программ.
 * Снимок живёт в куче ядра, чтобы не раздувать .bss (лимит 0x90000).
 * ------------------------------------------------------------------- */

typedef struct {
    int gfx;
    int cursor_x;
    int cursor_y;
    u32 cols;
    u32 rows;
    unsigned short text[VGA_WIDTH * VGA_HEIGHT];
    u16 chars[FB_MAX_COLS * FB_MAX_ROWS];
    u8 fg[FB_MAX_COLS * FB_MAX_ROWS];
    u8 bg[FB_MAX_COLS * FB_MAX_ROWS];
} vga_snapshot_t;

static vga_snapshot_t *g_snapshot;

void vga_screen_save(void)
{
    u32 cells;
    int vt = vga_vt_id();

    if (vt) {
        vt_screen_save(vt);
        return;
    }
    if (g_snapshot) {
        kfree(g_snapshot);
        g_snapshot = NULL;
    }
    g_snapshot = (vga_snapshot_t *)kmalloc(sizeof(vga_snapshot_t));
    if (!g_snapshot)
        return;

    g_snapshot->gfx = g_gfx;
    g_snapshot->cursor_x = boot_console_cursor_x();
    g_snapshot->cursor_y = boot_console_cursor_y();
    g_snapshot->cols = g_gfx ? g_cols : VGA_WIDTH;
    g_snapshot->rows = g_gfx ? g_rows : VGA_HEIGHT;

    if (g_gfx) {
        cells = g_cols * g_rows;
        for (u32 i = 0; i < cells; i++) {
            g_snapshot->chars[i] = g_chars[i];
            g_snapshot->fg[i] = g_fg[i];
            g_snapshot->bg[i] = g_bg[i];
        }
    } else {
        u32 cells2 = VGA_WIDTH * VGA_HEIGHT;
        for (u32 i = 0; i < cells2; i++)
            g_snapshot->text[i] = boot_console_cells()[i];
    }
}

void vga_screen_restore(void)
{
    int vt = vga_vt_id();
    if (vt) {
        vt_screen_restore(vt);
        return;
    }
    if (!g_snapshot)
        return;

    if (g_snapshot->gfx && g_gfx) {
        u32 cells = g_cols * g_rows;
        if (g_snapshot->cols == g_cols && g_snapshot->rows == g_rows) {
            for (u32 i = 0; i < cells; i++) {
                g_chars[i] = g_snapshot->chars[i];
                g_fg[i] = g_snapshot->fg[i];
                g_bg[i] = g_snapshot->bg[i];
            }
            fb_drawn_x = fb_drawn_y = -1;
            for (u32 y = 0; y < g_rows; y++)
                for (u32 x = 0; x < g_cols; x++)
                    fb_draw_cell(x, y);
        }
    } else if (!g_snapshot->gfx && !g_gfx) {
        for (u32 i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
            boot_console_cells()[i] = g_snapshot->text[i];
    }

    boot_console_set_cursor(g_snapshot->cursor_x, g_snapshot->cursor_y);
    vga_update_cursor_hw();

    kfree(g_snapshot);
    g_snapshot = NULL;
}

/* Скопировать полную текстовую сетку для OpenGL-shell: историю scrollback,
 * живую консоль (строки 1..rows-1) и статусную строку 0. */
uint32_t vga_screen_snapshot(void *out, uint32_t capacity)
{
    struct sys_screen_snapshot *hdr;
    struct sys_screen_cell *cells;
    uint32_t hist, live, stream, count, need, i, x;
    int vt = vga_vt_id();

    if (vt)
        return vt_snapshot(vt, out, capacity);
    if (!g_gfx)
        return 0;
    hist = (sb_ch && sb_fg && sb_bg) ? sb_count : 0u;
    live = g_rows > CONSOLE_TOP ? g_rows - CONSOLE_TOP : 0u;
    stream = hist + live;
    count = (stream + 1u) * g_cols;
    need = (uint32_t)sizeof(*hdr) + count * (uint32_t)sizeof(*cells);
    if (!out || capacity < need)
        return need;

    hdr = (struct sys_screen_snapshot *)out;
    hdr->magic = SCREEN_SNAPSHOT_MAGIC;
    hdr->version = SCREEN_SNAPSHOT_VERSION;
    hdr->cols = g_cols;
    hdr->rows = g_rows;
    hdr->history_rows = hist;
    hdr->stream_rows = stream;
    hdr->cursor_x = (uint32_t)boot_console_cursor_x();
    hdr->cursor_y = (uint32_t)boot_console_cursor_y();
    hdr->sb_view = (uint32_t)(sb_view < 0 ? 0 : sb_view);
    hdr->cell_count = count;

    cells = (struct sys_screen_cell *)(hdr + 1);
    for (i = 0; i < hist; i++) {
        unsigned idx = (sb_start + i) % SB_LINES;
        for (x = 0; x < g_cols; x++) {
            uint32_t di = idx * FB_MAX_COLS + x;
            cells[i * g_cols + x].ch = sb_ch[di];
            cells[i * g_cols + x].fg = sb_fg[di];
            cells[i * g_cols + x].bg = sb_bg[di];
        }
    }
    for (i = 0; i < live; i++) {
        uint32_t gy = CONSOLE_TOP + i;
        for (x = 0; x < g_cols; x++) {
            uint32_t si = gy * g_cols + x;
            cells[(hist + i) * g_cols + x].ch = g_chars[si];
            cells[(hist + i) * g_cols + x].fg = g_fg[si];
            cells[(hist + i) * g_cols + x].bg = g_bg[si];
        }
    }
    for (x = 0; x < g_cols; x++) {
        struct sys_screen_cell *c = &cells[stream * g_cols + x];
        c->ch = g_chars[x];
        c->fg = g_fg[x];
        c->bg = g_bg[x];
    }
    return need;
}

void vga_set_shadow_mode(int enable)
{
    int want = enable ? 1 : 0;
    if (!g_gfx || fb_shadow_mode == want)
        return;
    if (want) {
        if (fb_mouse_drawn)
            fb_mouse_restore();
        fb_mouse_drawn = 0;
        fb_drawn_x = fb_drawn_y = -1;
        fb_shadow_mode = 1;
        return;
    }
    fb_shadow_mode = 0;
    fb_drawn_x = fb_drawn_y = -1;
    for (u32 yy = 0; yy < g_rows; yy++)
        for (u32 xx = 0; xx < g_cols; xx++)
            fb_draw_cell(xx, yy);
    if (fb_mouse_visible)
        fb_mouse_paint();
    vga_update_cursor_hw();
}

/* Статический тестовый pattern framebuffer: цветовые полосы + сетка +
 * перекрестие + угловые метки. Отрисовывается один раз и не зависит от
 * оконного менеджера или теневой сетки — это прямой тест видеокарты/GOP
 * при поднятии железа. Вызывается вручную (bootcmdline "gfx_test"). */
void vga_draw_test_pattern(void)
{
    static const u8 bars[8] = {15, 14, 11, 10, 13, 12, 9, 0};
    u32 w, h, bar_h, bar_w, grid_step, x, y;

    if (!g_gfx)
        return;
    w = g_w;
    h = g_h;

    /* Цветовые полосы: 8 вертикальных полос по верху экрана (1/4 высоты). */
    bar_h = h / 4u;
    bar_w = w / 8u;
    for (x = 0; x < 8; x++) {
        u32 x0 = x * bar_w;
        u32 x1 = (x == 7) ? w : (x0 + bar_w);
        for (y = 0; y < bar_h; y++)
            for (u32 i = x0; i < x1; i++)
                fb_set_raw(i, y, fb_pixel(bars[x]));
    }

    /* Сетка разметки каждые 64 пикселя (серый индекс 8). */
    grid_step = 64u;
    if (grid_step > w || grid_step > h)
        grid_step = (w < h ? w : h) / 8u;
    if (grid_step < 1u)
        grid_step = 1u;
    for (y = 0; y < h; y += grid_step) {
        for (x = 0; x < w; x++)
            fb_set_raw(x, y, fb_pixel(8));
    }
    for (x = 0; x < w; x += grid_step) {
        for (y = 0; y < h; y++)
            fb_set_raw(x, y, fb_pixel(8));
    }

    /* Перекрестие по центру (белый, 2 пикселя толщиной). */
    {
        u32 cx = w / 2u, cy = h / 2u;
        for (u32 i = 0; i < w; i++) {
            fb_set_raw(i, cy, fb_pixel(15));
            if (cy + 1u < h) fb_set_raw(i, cy + 1u, fb_pixel(15));
        }
        for (u32 j = 0; j < h; j++) {
            fb_set_raw(cx, j, fb_pixel(15));
            if (cx + 1u < w) fb_set_raw(cx + 1u, j, fb_pixel(15));
        }
    }

    /* Угловые метки: «L»-рамка 32x3 px у каждого угла (белый). */
    {
        u32 gx, gy, vx, vy;
        u32 i;
        for (u32 c = 0; c < 4; c++) {
            /* c: 0=top-left, 1=top-right, 2=bottom-left, 3=bottom-right */
            u32 gx = (c == 0 || c == 2) ? 0 : (w - 32u);
            u32 gy = (c == 0 || c == 1) ? 0 : (h - 3u);
            u32 vx = (c == 0 || c == 2) ? 0 : (w - 3u);
            u32 vy = (c == 0 || c == 1) ? 0 : (h - 32u);
            if (gx > w || gy > h || vx > w || vy > h)
                continue;
            for (i = 0; i < 32u && gx + i < w; i++)
                for (u32 t = 0; t < 3u && gy + t < h; t++)
                    fb_set_raw(gx + i, gy + t, fb_pixel(15));
            for (i = 0; i < 32u && vy + i < h; i++)
                for (u32 t = 0; t < 3u && vx + t < w; t++)
                    fb_set_raw(vx + t, vy + i, fb_pixel(15));
        }
    }

    /* Плитки по нижней части: 16x16, индексы 1..7. */
    {
        u32 tile = 16u;
        for (y = bar_h; y < h; y += tile) {
            for (x = 0; x < w; x += tile) {
                u8 idx = (u8)(((x / tile) + (y / tile)) & 7u) + 1u;
                    for (u32 dy = 0; dy < tile && y + dy < h; dy++)
                        for (u32 dx = 0; dx < tile && x + dx < w; dx++)
                            fb_set_raw(x + dx, y + dy, fb_pixel(idx));
            }
        }
    }
}

/* ================================================================ */
/* GFX-004: диагностические pattern-тесты framebuffer.               */
/* mode: 0=fill, 1=vbars, 2=hbars, 3=checkerboard, 4=border,          */
/*       5=rgb known colors, 6=composite (по умолчанию).              */
/* ================================================================ */

/* Заливка области одним цветом. */
static void diag_fill(u32 x0, u32 y0, u32 w, u32 h, u8 color)
{
    u32 px = fb_pixel(color);
    for (u32 y = y0; y < y0 + h; y++)
        for (u32 x = x0; x < x0 + w; x++)
            fb_set_raw(x, y, px);
}

/* Вертикальные полосы на всю высоту region. */
static void diag_vbars(u32 x0, u32 y0, u32 w, u32 h)
{
    u32 bar_w = w / 16u;
    for (u32 i = 0; i < 16u; i++) {
        u32 xa = x0 + i * bar_w;
        u32 xb = (i == 15u) ? x0 + w : xa + bar_w;
        u32 px = fb_pixel((u8)i);
        for (u32 y = y0; y < y0 + h; y++)
            for (u32 x = xa; x < xb; x++)
                fb_set_raw(x, y, px);
    }
}

/* Горизонтальные полосы на всю ширину region. */
static void diag_hbars(u32 x0, u32 y0, u32 w, u32 h)
{
    u32 bar_h = h / 16u;
    for (u32 i = 0; i < 16u; i++) {
        u32 ya = y0 + i * bar_h;
        u32 yb = (i == 15u) ? y0 + h : ya + bar_h;
        u32 px = fb_pixel((u8)i);
        for (u32 y = ya; y < yb; y++)
            for (u32 x = x0; x < x0 + w; x++)
                fb_set_raw(x, y, px);
    }
}

/* Шахматная сетка 32x32 px (белый/чёрный). */
static void diag_checkerboard(u32 x0, u32 y0, u32 w, u32 h)
{
    u32 cell = 32u;
    if (cell * 2u > w || cell * 2u > h)
        cell = 16u;
    u32 px_a = fb_pixel(15); /* белый */
    u32 px_b = fb_pixel(0);  /* чёрный */
    for (u32 y = y0; y < y0 + h; y++) {
        u32 row = (y / cell) & 1u;
        for (u32 x = x0; x < x0 + w; x++) {
            u32 col = (x / cell) & 1u;
            fb_set_raw(x, y, (row ^ col) ? px_a : px_b);
        }
    }
}

/* Рамка по периметру region (белый, 16 px). */
static void diag_border(u32 x0, u32 y0, u32 w, u32 h)
{
    u32 thick = 16u;
    u32 px = fb_pixel(15);
    for (u32 x = x0; x < x0 + w; x++)
        for (u32 t = 0; t < thick && t < h; t++) {
            fb_set_raw(x, y0 + t, px);
            fb_set_raw(x, y0 + h - 1u - t, px);
        }
    for (u32 y = y0; y < y0 + h; y++)
        for (u32 t = 0; t < thick && t < w; t++) {
            fb_set_raw(x0 + t, y, px);
            fb_set_raw(x0 + w - 1u - t, y, px);
        }
}

/* Известные RGB/BGR цвета: сетка 4x2 блоков известных цветов. */
static void diag_rgb_colors(u32 x0, u32 y0, u32 w, u32 h)
{
    static const struct { u8 r, g, b, idx; } known[8] = {
        { 0xFF, 0x00, 0x00, 4  },  /* красный  */
        { 0x00, 0xFF, 0x00, 2  },  /* зелёный  */
        { 0x00, 0x00, 0xFF, 1  },  /* синий    */
        { 0xFF, 0xFF, 0xFF, 15 },  /* белый    */
        { 0x00, 0x00, 0x00, 0  },  /* чёрный   */
        { 0xFF, 0xFF, 0x00, 14 },  /* жёлтый   */
        { 0x00, 0xFF, 0xFF, 3  },  /* голубой  */
        { 0xFF, 0x00, 0xFF, 5  },  /* пурпурный */
    };
    u32 cols = 4u, rows = 2u;
    u32 cw = w / cols;
    u32 ch = h / rows;
    for (u32 i = 0; i < 8u; i++) {
        u32 col = i % cols;
        u32 row = i / cols;
        u32 xa = x0 + col * cw;
        u32 ya = y0 + row * ch;
        u32 xb = (col == cols - 1u) ? x0 + w : xa + cw;
        u32 yb = (row == rows - 1u) ? y0 + h : ya + ch;
        u32 px;
        if (g_fb_bpp == 32)
            px = fb_pack_rgb(known[i].r, known[i].g, known[i].b);
        else
            px = fb_pixel(known[i].idx);
        for (u32 y = ya; y < yb; y++)
            for (u32 x = xa; x < xb; x++)
                fb_set_raw(x, y, px);
    }
}

/* Композит: фон + квадранты (vbars, hbars, checkerboard, rgb) + рамка. */
static void diag_composite(void)
{
    u32 w = g_w, h = g_h;
    u32 half_w = w / 2u;
    u32 half_h = h / 2u;
    diag_fill(0, 0, w, h, 0u);                 /* чёрный фон */
    diag_vbars(0, 0, half_w, half_h);          /* верх-лево: вертикальные */
    diag_hbars(half_w, 0, w - half_w, half_h); /* верх-право: горизонтальные */
    diag_checkerboard(0, half_h, half_w, h - half_h);  /* низ-лево: шахматка */
    diag_rgb_colors(half_w, half_h, w - half_w, h - half_h); /* низ-право: RGB */
    diag_border(0, 0, w, h);                   /* рамка по периметру */
}

void vga_draw_diag_pattern(uint32_t mode)
{
    if (!g_gfx)
        return;
    switch (mode) {
    case 0:  /* полная заливка одним цветом (лёгкий зелёный) */
        diag_fill(0, 0, g_w, g_h, 10u);
        break;
    case 1:  /* вертикальные полосы */
        diag_vbars(0, 0, g_w, g_h);
        break;
    case 2:  /* горизонтальные полосы */
        diag_hbars(0, 0, g_w, g_h);
        break;
    case 3:  /* шахматная сетка */
        diag_checkerboard(0, 0, g_w, g_h);
        break;
    case 4:  /* рамка по периметру */
        diag_fill(0, 0, g_w, g_h, 0u);
        diag_border(0, 0, g_w, g_h);
        break;
    case 5:  /* известные RGB/BGR цвета */
        diag_fill(0, 0, g_w, g_h, 0u);
        diag_rgb_colors(0, 0, g_w, g_h);
        break;
    case 6:  /* композит */
    default:
        diag_composite();
        break;
    }
}
