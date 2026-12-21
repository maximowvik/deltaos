#ifndef DELTA_METEORIT_TUI_H
#define DELTA_METEORIT_TUI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Оконный TUI-рантайм для консольных программ DeltaOS (mc/nano).
 * При наличии meteoritd программа рисует сетку ячеек в shm-поверхность
 * окна Meteorit и получает ввод через METEORIT_EVENT_KEY; при недоступности
 * композитора возвращает 0 и вызывающий код остаётся на legacy VGA/PS2. */
int meteorit_tui_init(const char *title);
int meteorit_tui_active(void);
int meteorit_tui_cols(void);
int meteorit_tui_rows(void);
void meteorit_tui_clear(void);
void meteorit_tui_put_cell(int x, int y, char ch,
                           unsigned short fg, unsigned short bg);
void meteorit_tui_set_cursor(int x, int y, int visible);
void meteorit_tui_cursor_visibility(int visible);
void meteorit_tui_present(void);
int meteorit_tui_poll_key(void);
unsigned meteorit_tui_mods(void);
int meteorit_tui_mouse_state(int *x, int *y, unsigned *buttons);
void meteorit_tui_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* DELTA_METEORIT_TUI_H */
