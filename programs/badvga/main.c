/* Технический test-helper: «сломанный» видеодрайвер, который сразу
 * завершается с ошибкой. Тест копирует его вместо qemu-vga.drv, чтобы
 * проверить hot-restart и fallback на стандартный stdvga. */
#include "libdelta.h"

int delta_main(unsigned arg)
{
    (void)arg;
    serial_print("BROKEN-VGA-TEST: exit with error\n");
    return 7;
}
