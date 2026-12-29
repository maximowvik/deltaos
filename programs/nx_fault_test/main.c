/* programs/nx_fault_test — ring3-тест NX: исполнение кода со стека.
 * Страницы стека и данных отображаются NX (ELF-001/W^X), поэтому вызов
 * кода на стеке должен дать #PF с err=0x15 (present|user|instruction-fetch)
 * и завершить процесс, не затрагивая ядро и оболочку. */
#include "libdelta.h"
#include <stdint.h>

int delta_main(unsigned drive)
{
    volatile unsigned char code[32];
    void (*fn)(void);
    unsigned i;

    (void)drive;
    for (i = 0; i < sizeof(code); i++)
        code[i] = 0x90; /* nop */
    code[0] = 0xC3;     /* ret */
    {
        uintptr_t addr = (uintptr_t)&code[0];
        fn = (void (*)(void))addr;
    }
    delta_serial_print("NX_FAULT_TEST: attempting execute from stack\n");
    fn();
    delta_serial_print("NX_FAULT_TEST: NO_FAULT\n");
    return 1;
}
