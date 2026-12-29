/* programs/ro_fault_test — ring3-тест #PF при записи в read-only страницу.
 * Код (.text) загружается ELF-загрузчиком как RX (PF_X, без PF_W): попытка
 * записи в него должна дать #PF с err=0x7, а процесс — завершиться, не
 * затронув ядро и оболочку. */
#include "libdelta.h"
#include <stdint.h>

unsigned char __attribute__((noinline, used)) ro_target(void)
{
    return 0x42;
}

int delta_main(unsigned drive)
{
    uintptr_t addr = (uintptr_t)ro_target;
    volatile unsigned char *p = (volatile unsigned char *)addr;
    (void)drive;

    delta_serial_print("RO_FAULT_TEST: attempting write to read-only text page\n");
    if (ro_target() != 0x42)
        delta_serial_print("RO_FAULT_TEST: unexpected code content\n");
    *p = 0x90;
    delta_serial_print("RO_FAULT_TEST: NO_FAULT\n");
    return 1;
}
