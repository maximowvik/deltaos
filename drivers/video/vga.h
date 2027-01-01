#ifndef VGA_H
#define VGA_H

#include <stdint.h>

#define VGA_ADDRESS 0xB8000
#define VGA_WIDTH 80
#define VGA_HEIGHT 25

#define GET_INDEX(x, y) ((y) * VGA_WIDTH + (x))
#define VGA_COLOR(fg, bg) ((bg) << 4 | (fg))

#define VGA_BLACK   0
#define VGA_BLUE    1
#define VGA_GREEN   2
#define VGA_CYAN    3
#define VGA_RED     4
#define VGA_MAGENTA 5
#define VGA_BROWN   6
#define VGA_LIGHTGRAY 7
#define VGA_WHITE   7
#define VGA_DARKGRAY    8
#define VGA_LIGHTBLUE   9
#define VGA_LIGHTGREEN  10
#define VGA_LIGHTCYAN   11
#define VGA_LIGHTRED    12
#define VGA_LIGHTMAGENTA 13
#define VGA_YELLOW      14
#define VGA_BRIGHTWHITE 15

/* Фоновый цвет по умолчанию для графического режима (индекс в 256-цветной
 * палитре; консоль сама прошивает стандартную VGA/xterm-256 палитру, см.
 * fb_load_palette()): тёмно-синий как в DOS-редакторах, в кубе 6x6x6. */
#define FB_DEFAULT_BG 18
#define FB_DEFAULT_FG VGA_BRIGHTWHITE

#define COLOR_DEFAULT 0xFFFF

/* Выбор backend'а: вызывается ядром до первого вывода.
 * Если адрес framebuffer'а ненулевой, включается графическая консоль
 * (fb.addr хранится в boot_info, см. boot/bootinfo.h). */
/* bpp: 8 (BIOS VBE, индексы палитры) или 32 (UEFI GOP, см. FB_FORMAT_*
 * в boot/bootinfo.h). pitch — байт на строку. */
void vga_init_framebuffer(unsigned long long addr, unsigned int pitch,
                          unsigned int width, unsigned int height,
                          unsigned int bpp, unsigned int fb_format);

/* Draw the fixed top row without moving the console cursor. */
void vga_set_status_line(const char *left, const char *right);
/* Forget cached status-row cells so the next vga_set_status_line redraws
 * them (used after direct framebuffer compositing overwrote the row). */
void vga_status_invalidate(void);

/* Basic output */
void print_char(char c, unsigned short fg_color, unsigned short bg_color);
void print_string(const char *str, unsigned short fg_color, unsigned short bg_color);
void clear_screen(void);
void scroll_screen(void);

/* Shell-friendly aliases */
#define vga_print(str) print_string(str, COLOR_DEFAULT, COLOR_DEFAULT)
#define vga_put_char(c) print_char(c, COLOR_DEFAULT, COLOR_DEFAULT)
#define vga_clear_screen() clear_screen()

/* Write one screen cell directly (used by TUI programs). Coordinates
 * are absolute screen cells; row 0 is the status bar and is left alone
 * by callers. Out-of-range coordinates are ignored. */
void vga_put_cell(int x, int y, char c, unsigned short fg_color, unsigned short bg_color);
/* Unicode codepoint variant for UTF-8/Cyrillic-capable TUI programs. */
void vga_put_cell_cp(int x, int y, unsigned int cp,
                     unsigned short fg_color, unsigned short bg_color);

/* Actual console size in character cells (80x25 in text mode; for
 * the 1024x768 graphics mode: 85x32). Used by TUI programs to lay out
 * their screens so nothing is clipped off-screen. */
unsigned vga_screen_cols(void);
unsigned vga_screen_rows(void);

/* Cursor control */
void vga_update_cursor(int x, int y);
void vga_get_cursor(int *x, int *y);
void vga_cursor_init(void);
void vga_cursor_set_visibility(int visible);
/* 1: update only the text shadow grid (GL/DRM client is scanout target);
 * 0: redraw the full console framebuffer from the grid and render normally. */
/* Выбрать режим рендеринга консоли. */
void vga_set_shadow_mode(int enable);
/* Статический тестовый pattern (полосы + сетка + перекрестие + угловые
 * метки + плитки) — прямой тест framebuffer, не зависящий от оконного
 * менеджера. Рисуется один раз; вызывается при boot cmdline "gfx_test". */
void vga_draw_test_pattern(void);
/* GFX-004: диагностические pattern-тесты framebuffer (статичное
 * изображение без WM/анимаций; отрисовка один раз, затем — halt).
 * mode: 0=fill, 1=vbars (вертикальные полосы full height),
 *       2=hbars (горизонтальные полосы), 3=checkerboard (шахматная сетка),
 *       4=border (рамка по периметру), 5=rgb (известные RGB/BGR цвета),
 *       6=composite (все тесты одним изображением, режим по умолчанию). */
void vga_draw_diag_pattern(uint32_t mode);
void vga_set_fallback_com1(int enable);
int vga_fallback_com1(void);
void vga_cursor_set_shape(int top, int bottom);
void vga_update_cursor_hw(void);

/* Backspace support */
void vga_backspace(void);

/* Mouse pointer overlay in the framebuffer console.  The bitmap is
 * rasterized from assets/cursors/default.svg at build time; in VGA text
 * mode these calls are harmless no-ops. */
int  vga_mouse_supported(void);
void vga_mouse_set_pos(int x, int y);
void vga_mouse_move(int dx, int dy);
void vga_mouse_center(void);
void vga_mouse_get_pos(int *x, int *y);
void vga_mouse_get_size(int *w, int *h);
void vga_mouse_overlay_hide(void);
void vga_mouse_overlay_show(void);

/* Save/restore the visible console before/after full-screen TUI programs. */
void vga_screen_save(void);
void vga_screen_restore(void);

/* Allocate the framebuffer scrollback ring in kernel heap. Call after
 * heap_init(); safe to call again (keeps existing buffers). */
void vga_scrollback_init(void);

/* Console scrollback (framebuffer backend). vga_scrollback(lines) shifts the
 * visible console view: positive scrolls up into history (older output),
 * negative scrolls back down towards live output, and 0 returns to the live
 * view. Returns 1 when the view changed. Mouse-wheel scrolling uses this. */
int vga_scrollback(int lines);

/* Скопировать полную текстовую сетку (scrollback + live + статусная строка)
 * в буфер формата struct sys_screen_snapshot (см. kernel/syscall.h).
 * Возвращает требуемый размер в байтах; копирует, если capacity достаточна. */
uint32_t vga_screen_snapshot(void *out, uint32_t capacity);

/* Number printing */
void print_dec(unsigned int num, unsigned short fg_color, unsigned short bg_color);
void print_hex(unsigned int num, unsigned short fg_color, unsigned short bg_color);

#endif /* VGA_H */
