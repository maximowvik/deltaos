#ifndef KERNEL_PANIC_H
#define KERNEL_PANIC_H

#include <stddef.h>

/* Паника ядра: выводит сообщение в debugcon (порт 0xE9) и останавливает CPU.
 * Реализована в kernel/panic.c. */
void panic(const char *msg);

#endif /* KERNEL_PANIC_H */
