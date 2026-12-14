#ifndef KERNEL_KEYINPUT_H
#define KERNEL_KEYINPUT_H

/* kernel/keyinput.h — перевод события клавиатуры в байты stdin.
 *
 * Используется SYS_READ(fd=0): расширенные клавиши превращаются в
 * стандартные ANSI-последовательности (стрелки, Home/End, Delete...),
 * Ctrl+буква — в управляющие коды 1..26. Модуль не зависит от железа,
 * поэтому проверяется на хосте (tests/test_keyinput.c). */

#include <stdint.h>

/* mods: бит 0 — Ctrl (MOD_CTRL), бит 1 — Shift, бит 2 — Caps.
 * Пишет до 8 байт в out и возвращает число байт (0 — клавиша не
 * отображается в байтовый поток). */
unsigned keyinput_to_bytes(int key, unsigned mods, char out[8]);

#endif /* KERNEL_KEYINPUT_H */
