#ifndef KERNEL_PANIC_H
#define KERNEL_PANIC_H

/* Паника ядра: выводит сообщение через ранний printk (debugcon, порт 0xE9,
 * без фильтра по уровню) и останавливает CPU. Реализована в kernel/panic.c
 * поверх kernel/printk.c; msg == NULL печатается как "(null)". */
void panic(const char *msg);

/* Останов CPU после panic(); слабая, хост-тесты подменяют её сильной
 * версией. Объявлена здесь, чтобы тесты могли её переопределить с
 * совпадающим прототипом. */
void delta_panic_halt(void);

#endif /* KERNEL_PANIC_H */
