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
#include "bsod.h"
#include "printk.h"
#include <stdint.h>

#if defined(__x86_64__) || defined(__i386__)
extern void bsod_fatal(uint32_t code, const char *detail,
                       const uint64_t *frame, uint64_t cr2)
    __attribute__((weak));
#endif

__attribute__((weak)) void delta_panic_halt(void)
{
    __asm__ volatile("cli");
    __asm__ volatile("hlt");
}

void panic(const char *msg)
{
    /* kputs(NULL) печатает "(null)": panic(NULL) не разыменовывает msg. */
    kputs(msg);
#if defined(__x86_64__) || defined(__i386__)
    if (bsod_fatal)
        bsod_fatal(0x00000001u, msg, 0, 0);
#endif
    delta_panic_halt();
}
