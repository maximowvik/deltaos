#ifndef DELTA_FONT_H
#define DELTA_FONT_H

#include <stdint.h>

/* Система шрифтов DeltaOS: встроенный latin fallback (fbfont.h) и
 * подгружаемые бинарные шрифты DFNT (см. tools/make_font.c). */

#define FONT_FILE_MAX     131072u /* максимум размера .dfnt */
#define FONT_MAX_GLYPHS   768u
#define FONT_MAX_FILES    8u

/* Сбросить динамически загруженные глифы. Встроенный latin остаётся
 * доступен как fallback до и после загрузки файлов. */
void font_init(void);

/* Загрузить .dfnt из файловой системы. Возвращает 1 при успехе. */
int font_load_file(const char *path);

/* Найти 8-битную alpha-маску глифа (row-major, cell_w*cell_h байт).
 * Для отсутствующего глифа возвращает NULL; для встроенной латиницы
 * возвращает указатель на fbfont_glyphs. */
const unsigned char *font_glyph(unsigned codepoint);

/* Есть ли глиф для кодовой точки (включая встроенный latin). */
int font_has_glyph(unsigned codepoint);

/* Декодировать один UTF-8 символ. advance получает число байт (>=1). */
unsigned font_utf8_decode(const char *s, unsigned *advance);

unsigned font_cell_w(void);
unsigned font_cell_h(void);
unsigned font_glyph_count(void);     /* загруженные из файлов */
unsigned font_file_count(void);
unsigned font_builtin_count(void);

#endif /* DELTA_FONT_H */
