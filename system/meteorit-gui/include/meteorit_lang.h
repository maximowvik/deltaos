#ifndef METEORIT_LANG_H
#define METEORIT_LANG_H

/* Локализация интерфейса DeltaOS.
 * Язык выбирается ключом `language` в /etc/theme.conf.
 * Переводы лежат в /system/resources/language/<language>.lang строками
 * "<id> = <translate>". */

void ml_init(void);
const char *ml_get(const char *id, const char *fallback);
const char *ml_language(void);
/* Прочитать строковое значение ключа из /etc/theme.conf (без кавычек). */
int ml_conf_get(const char *key, char *out, unsigned cap);

#endif /* METEORIT_LANG_H */
