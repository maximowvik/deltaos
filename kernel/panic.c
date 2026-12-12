/* kernel/panic.c — реализация panic() для panic ядра (пункт 1.1.4 TODO).
 *
 * Сообщение уходит в ранний printk (debugcon 0xE9 + журнал klog) без
 * фильтра по уровню: kputs() пишется всегда, в том числе до klog_init()
 * и при поднятом пороге — паника не должна молчать. После вывода CPU
 * останавливается через delta_panic_halt().
 *
 * delta_panic_halt() — слабая точка подмены для хост-тестов
 * (tests/test_panic.c переопределяет её сильной версией).
 */

#include "panic.h"
#include "printk.h"
#include <stdint.h>

__attribute__((weak)) void delta_panic_halt(void)
{
    __asm__ volatile("cli");
    __asm__ volatile("hlt");
}

void panic(const char *msg)
{
    /* kputs(NULL) печатает "(null)": panic(NULL) не разыменовывает msg. */
    kputs(msg);
    delta_panic_halt();
}
