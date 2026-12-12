/* kernel/panic.c — реализация panic() для panic ядра.
 *
 * panic() выводит сообщение посимвольно через delta_panic_dbg_putc()
 * и останавливает CPU через delta_panic_halt().
 * В тестах (build tests/test_panic.c) эти функции переопределяются.
 */

#include "panic.h"
#include <stdint.h>

void delta_panic_dbg_putc(char c)
{
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)c), "Nd"(0xE9));
}

void delta_panic_halt(void)
{
    __asm__ volatile("cli");
    __asm__ volatile("hlt");
}

void panic(const char *msg)
{
    for (const char *p = msg; *p != '\0'; ) {
        delta_panic_dbg_putc(*p);
        p++;
    }
    delta_panic_halt();
}