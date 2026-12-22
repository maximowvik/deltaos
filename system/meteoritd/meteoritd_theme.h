#ifndef METEORITD_THEME_H
#define METEORITD_THEME_H

#include "meteoritd.h"

/* Разбор CSS-файла темы WM (/etc/wm.css). Поддерживаются CSS custom
 * properties (--desktop-bg, --window-bg, ...), комментарии и обычные
 * селекторы; неизвестные свойства и правила игнорируются.
 * Возвращает число применённых свойств. */
int md_theme_parse_css(md_theme_t *t, const char *css, uint32_t len);

#endif
