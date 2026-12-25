/* kernel/vt.h — независимые виртуальные терминалы для экземпляров cmd.
 *
 * Каждый терминал хранит собственную текстовую сетку, курсор и историю
 * прокрутки в куче ядра. Процессы, привязанные к терминалу (vt_id), все
 * операции вывода/снимка экрана направляют в его буфер, а не в общую
 * VGA-консоль. id == 0 означает глобальную VGA-консоль. */
#ifndef KERNEL_VT_H
#define KERNEL_VT_H

#include <stdint.h>

int vt_create(unsigned cols, unsigned rows, int owner_pid);
void vt_destroy(int id);
int vt_exists(int id);
int vt_resize(int id, unsigned cols, unsigned rows);

void vt_put_cell_cp(int id, int x, int y, unsigned int cp,
                    unsigned short fg_color, unsigned short bg_color);
void vt_put_codepoint(int id, unsigned int cp,
                      unsigned short fg_color, unsigned short bg_color);
void vt_clear(int id);
void vt_scroll(int id);
void vt_backspace(int id);

unsigned vt_cols(int id);
unsigned vt_rows(int id);
void vt_set_cursor(int id, int x, int y);
void vt_get_cursor(int id, int *x, int *y);

int vt_scrollback(int id, int lines);
uint32_t vt_snapshot(int id, void *out, uint32_t capacity);
void vt_screen_save(int id);
void vt_screen_restore(int id);

#endif /* KERNEL_VT_H */
