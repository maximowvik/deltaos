#ifndef DELTA_METEORIT_TUI_H
#define DELTA_METEORIT_TUI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Оконный TUI-рантайм для консольных программ DeltaOS (mc/nano).
 * При наличии meteoritd программа рисует сетку ячеек в shm-поверхность
 * окна Meteorit и получает ввод через METEORIT_EVENT_KEY; при недоступности
 * композитора возвращает 0 и вызывающий код остаётся на legacy VGA/PS2. */
int meteorit_tui_init(const char *title);
/* Создать окно заданного прямоугольника (для оконного, а не полноэкранного
 * TUI). Координаты/размер клампятся по размеру дисплея. */
int meteorit_tui_init_window(const char *title, int x, int y,
                             unsigned width, unsigned height);
/* Создать отдельное оформленное окно терминала (по умолчанию 960x624,
 * центрируется на дисплее) и инициализировать TUI-сетку. */
int meteorit_tui_init_terminal(const char *title, unsigned width,
                               unsigned height);
/* Переместить/изменить размер окна; сетка и DGL-поверхность обновляются. */
int meteorit_tui_set_window_rect(int x, int y, unsigned width, unsigned height);
void meteorit_tui_get_window_rect(int *x, int *y, unsigned *width,
                                  unsigned *height);
void meteorit_tui_display_size(unsigned *width, unsigned *height);
int meteorit_tui_cell_width(void);
int meteorit_tui_cell_height(void);
int meteorit_tui_active(void);
int meteorit_tui_cols(void);
int meteorit_tui_rows(void);
void meteorit_tui_clear(void);
void meteorit_tui_put_cell(int x, int y, char ch,
                           unsigned short fg, unsigned short bg);
void meteorit_tui_put_cell_cp(int x, int y, uint32_t cp,
                              unsigned short fg, unsigned short bg);
/* Записать UTF-8 строку (включая кириллицу) в ячейки, начиная с x. */
void meteorit_tui_put_utf8(int x, int y, const char *s,
                           unsigned short fg, unsigned short bg);
void meteorit_tui_set_cursor(int x, int y, int visible);
void meteorit_tui_cursor_visibility(int visible);
/* 9.6.1: прокрутка содержимого первых row_count строк на delta_rows
 * (delta_rows > 0 — вверх/новый вывод снизу, < 0 — вниз/PageUp).
 * Сдвигает пиксели и сетку ячеек; damage ограничивается диапазоном
 * сдвинутых строк. */
void meteorit_tui_scroll_content(int delta_rows, int row_count);
void meteorit_tui_present(void);
int meteorit_tui_poll_key(void);
unsigned meteorit_tui_mods(void);
int meteorit_tui_mouse_state(int *x, int *y, unsigned *buttons);
void meteorit_tui_shutdown(void);
int meteorit_tui_close_requested(void);
int meteorit_tui_set_title(const char *title);

#ifdef __cplusplus
}
#endif

#endif /* DELTA_METEORIT_TUI_H */
