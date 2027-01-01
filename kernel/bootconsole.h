/* kernel/bootconsole.h — консоль раннего boot (text VGA 80x25, 0xB8000).
 *
 * Отделенная от графического renderer'а (vga.c) ранняя консоль: пишет
 * текст в видеопамять напрямую, без framebuffer, VT или кучи. Включается
 * до любой инициализации видео и используется boot-загрузчиком, ранним
 * kernel-выводом и boot-selftest-ом. Графический renderer (vga.c)
 * делегирует свой text-mode путь сюда — разделение boot console и
 * renderer (GFX-001).
 *
 * Курсор общий в рамках text-mode: состояние влазит здесь, renderer
 * читает/пишет его через accessors, поэтому text-mode курсор и
 * framebuffer-курсор не расходятся.
 */
#ifndef BOOTCONSOLE_H
#define BOOTCONSOLE_H

#include <stdint.h>

#define BOOT_CONSOLE_WIDTH  80u
#define BOOT_CONSOLE_HEIGHT 25u
#define BOOT_CONSOLE_TOP    1u   /* строка 0 — статусная, как в VGA-консоли */

/* Инициализация (очистка экрана, курсор в начало). */
void boot_console_init(void);

/* Очистка консольной области и сброс курсора в начало. */
void boot_console_clear(void);

/* Прокрутка консольной области на строку вверх. */
void boot_console_scroll(void);

/* Печать символа и строки с цветом (COLOR_DEFAULT = фолбэк). */
void boot_console_putc(char c, unsigned short fg, unsigned short bg);
void boot_console_vputs(const char *s, unsigned short fg, unsigned short bg);

/* Конкретный ячейка (не двигает курсор), как vga_put_cell в text-режиме. */
void boot_console_put_cell(int x, int y, unsigned int cp,
                          unsigned short fg, unsigned short bg);

/* Backspace: курсор влево + стёрта область под ним. */
void boot_console_backspace(void);

/* Hardware-курсор (CRTC): init/visibility/shape. */
void boot_console_cursor_init(void);
void boot_console_set_visibility(int visible);
void boot_console_set_shape(int top, int bottom);

/* Обновить позицию аппаратного курсора (CRTC). */
void boot_console_update_hw(void);

/* Курсор: получение/установка (синхронно с аппаратной позицией). */
int  boot_console_cursor_x(void);
int  boot_console_cursor_y(void);
void boot_console_set_cursor(int x, int y);

/* Сырые ячейки 0xB8000 (для vga_screen_save/restore). */
unsigned short *boot_console_cells(void);

#endif /* BOOTCONSOLE_H */
