/* kernel/bootconsole.c — ранняя text-mode консоль (VGA 80x25, 0xB8000).
 *
 * Отделенная от графического renderer'а (vga.c) консоль: пишет текст в
 * видеопамять напрямую, без framebuffer, VT или кучи. Используется boot-
 * загрузчиком, ранним kernel-выводом и boot self-test'ом. Renderer (vga.c)
 * делегирует свой text-mode путь сюда, поэтому text-mode поведение не
 * меняется.
 */
#include "bootconsole.h"
#include <stdint.h>

/* VGA text mode: 0xB8000, 80x25. */
#define VIDEO_BASE 0xB8000u
#define VGA_MAX   (BOOT_CONSOLE_WIDTH * BOOT_CONSOLE_HEIGHT)

/* Собственные цвета text-mode (совпадают с VGA_* в vga.h, чтобы поведение
 * было идентично renderer-у, но boot console не зависит от него). */
#define BC_VGA_BLACK   0u
#define BC_VGA_WHITE   7u
#define BC_LIGHTGRAY   7u
#define BC_COLOR_DEFAULT 0xFFFFu

static volatile unsigned short *g_video = (volatile unsigned short *)VIDEO_BASE;
static int g_cursor_x = 0;
static int g_cursor_y = BOOT_CONSOLE_TOP;

/* Регистры CRT Controller (hardware cursor). */
#define VGA_CRTC_INDEX 0x3D4u
#define VGA_CRTC_DATA  0x3D5u

static inline void outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void crtc_write(uint8_t reg, uint8_t val)
{
    outb(VGA_CRTC_INDEX, reg);
    outb(VGA_CRTC_DATA, val);
}

static inline uint8_t crtc_read(uint8_t reg)
{
    outb(VGA_CRTC_INDEX, reg);
    return inb(VGA_CRTC_DATA);
}

/* Совпадает с GET_INDEX/VGA_COLOR в vga.c (text-mode semantics). */
static inline uint32_t vga_index(int x, int y)
{
    return (uint32_t)y * BOOT_CONSOLE_WIDTH + (uint32_t)x;
}

static inline uint8_t vga_color(uint8_t fg, uint8_t bg)
{
    return (uint8_t)((bg << 4) | (fg & 0x0Fu));
}

static void blank_cell(uint32_t idx)
{
    g_video[idx] = (unsigned short)((vga_color(BC_VGA_WHITE, BC_VGA_BLACK) << 8) | ' ');
}

void boot_console_update_hw(void)
{
    unsigned int pos = (unsigned int)g_cursor_y * BOOT_CONSOLE_WIDTH + (unsigned int)g_cursor_x;
    if (pos >= VGA_MAX)
        pos = VGA_MAX - 1u;
    crtc_write(0x0E, (uint8_t)((pos >> 8) & 0xFFu));
    crtc_write(0x0F, (uint8_t)(pos & 0xFFu));
}

void boot_console_cursor_init(void)
{
    /* Форма: нижние две строки (start=14, end=15), видимый курсор. */
    crtc_write(0x0A, (uint8_t)14);
    crtc_write(0x0B, (uint8_t)15);
    boot_console_set_visibility(1);
    boot_console_update_hw();
}

void boot_console_set_visibility(int visible)
{
    uint8_t start = crtc_read(0x0A);
    if (visible)
        start &= (uint8_t)~0x20u; /* бит 5 = 0 -> курсор включён */
    else
        start |= 0x20u;           /* бит 5 = 1 -> курсор отключён */
    crtc_write(0x0A, start);
}

void boot_console_set_shape(int top, int bottom)
{
    crtc_write(0x0A, (uint8_t)top);
    crtc_write(0x0B, (uint8_t)bottom);
}

void boot_console_scroll(void)
{
    int y, x;

    for (y = BOOT_CONSOLE_TOP + 1; y < (int)BOOT_CONSOLE_HEIGHT; y++)
        for (x = 0; x < (int)BOOT_CONSOLE_WIDTH; x++)
            g_video[vga_index(x, y - 1)] = g_video[vga_index(x, y)];
    for (x = 0; x < (int)BOOT_CONSOLE_WIDTH; x++)
        blank_cell(vga_index(x, BOOT_CONSOLE_HEIGHT - 1));
}

void boot_console_clear(void)
{
    int x, y;

    for (y = BOOT_CONSOLE_TOP; y < (int)BOOT_CONSOLE_HEIGHT; y++)
        for (x = 0; x < (int)BOOT_CONSOLE_WIDTH; x++)
            blank_cell(vga_index(x, y));
    g_cursor_x = 0;
    g_cursor_y = BOOT_CONSOLE_TOP;
    boot_console_update_hw();
}

void boot_console_init(void)
{
    boot_console_clear();
}

void boot_console_backspace(void)
{
    if (g_cursor_x > 0) {
        g_cursor_x--;
        blank_cell(vga_index(g_cursor_x, g_cursor_y));
        boot_console_update_hw();
    }
}

void boot_console_put_cell(int x, int y, unsigned int cp,
                          unsigned short fg_color, unsigned short bg_color)
{
    if (x < 0 || y < 0 || (unsigned)x >= BOOT_CONSOLE_WIDTH ||
        (unsigned)y >= BOOT_CONSOLE_HEIGHT)
        return;
    if (bg_color == BC_COLOR_DEFAULT)
        bg_color = BC_VGA_BLACK;
    if (fg_color == BC_COLOR_DEFAULT)
        fg_color = BC_LIGHTGRAY;
    if (cp >= 0x100u)
        cp = '?';
    g_video[vga_index(x, y)] =
        (unsigned short)((vga_color((uint8_t)fg_color, (uint8_t)bg_color) << 8) | (uint8_t)cp);
}

void boot_console_putc(char c, unsigned short fg_color, unsigned short bg_color)
{
    if (bg_color == BC_COLOR_DEFAULT)
        bg_color = BC_VGA_BLACK;
    if (fg_color == BC_COLOR_DEFAULT)
        fg_color = BC_LIGHTGRAY;

    if (c == '\n') {
        if (g_cursor_y < (int)BOOT_CONSOLE_HEIGHT - 1) {
            g_cursor_y++;
            g_cursor_x = 0;
        } else {
            boot_console_scroll();
            g_cursor_x = 0;
        }
        boot_console_update_hw();
        return;
    }
    if (c == '\t') {
        if (g_cursor_x <= (int)BOOT_CONSOLE_WIDTH - 5) {
            g_cursor_x += 4;
        } else {
            if (g_cursor_y < (int)BOOT_CONSOLE_HEIGHT - 1) {
                g_cursor_y++;
                g_cursor_x = 0;
            } else {
                boot_console_scroll();
                g_cursor_x = 0;
            }
        }
        boot_console_update_hw();
        return;
    }

    /* Обычный символ: перенос строки и прокрутка при переполнении. */
    if (g_cursor_x >= (int)BOOT_CONSOLE_WIDTH) {
        g_cursor_x = 0;
        if (g_cursor_y < (int)BOOT_CONSOLE_HEIGHT - 1) {
            g_cursor_y++;
        } else {
            boot_console_scroll();
        }
    }
    if (g_cursor_y >= (int)BOOT_CONSOLE_HEIGHT - 1) {
        if (g_cursor_x >= (int)BOOT_CONSOLE_WIDTH) {
            boot_console_scroll();
            g_cursor_x = 0;
            g_cursor_y = (int)BOOT_CONSOLE_HEIGHT - 1;
        }
    }

    g_video[vga_index(g_cursor_x, g_cursor_y)] =
        (unsigned short)((vga_color((uint8_t)fg_color, (uint8_t)bg_color) << 8) | ((uint8_t)c & 0xFFu));
    g_cursor_x++;
    boot_console_update_hw();
}

void boot_console_vputs(const char *s, unsigned short fg_color, unsigned short bg_color)
{
    if (!s)
        return;
    /* Аналогично renderer'у text-mode: не-ASCII/не-Latin-1 коды — один "?"
     * на последовательность; управляющие '\n'/'\t' — как у print_string. */
    while (*s) {
        unsigned char b0 = (unsigned char)*s;
        int adv = 1;
        if (b0 < 0x7F) {
            boot_console_putc((char)b0, fg_color, bg_color);
            s++;
            continue;
        }
        if ((b0 & 0xE0) == 0xC0) adv = 2;
        else if ((b0 & 0xF0) == 0xE0) adv = 3;
        else if ((b0 & 0xF8) == 0xF0) adv = 4;
        else adv = 1;
        boot_console_putc('?', fg_color, bg_color);
        s += adv;
    }
}

void boot_console_set_cursor(int x, int y)
{
    /* Чистый сеттер: никаких аппаратных побочных эффектов — hw-обновление
     * renderer/boot-console'а вызывает вызывающий код отдельно. */
    g_cursor_x = x;
    g_cursor_y = y;
}

int  boot_console_cursor_x(void) { return g_cursor_x; }
int  boot_console_cursor_y(void) { return g_cursor_y; }

unsigned short *boot_console_cells(void) { return (unsigned short *)g_video; }
