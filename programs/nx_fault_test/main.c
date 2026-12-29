/* programs/nx_fault_test — ring3-тест ELF-001: RW data и NX stack.
 * data-сегмент должен быть доступен на запись/чтение (PF_W), а страницы
 * стека/данных отображаются NX (W^X), поэтому вызов кода на стеке должен
 * дать #PF с err=0x15 (present|user|instruction-fetch) и завершить
 * процесс, не затрагивая ядро и оболочку. */
#include "libdelta.h"
#include <stdint.h>

static volatile unsigned char g_data_probe = 0x11;

int delta_main(unsigned drive)
{
    volatile unsigned char code[32];
    void (*fn)(void);
    unsigned i;

    (void)drive;
    if (g_data_probe != 0x11) {
        delta_serial_print("NX_FAULT_TEST: DATA_READ_FAIL\n");
        return 1;
    }
    g_data_probe = 0x5A;
    if (g_data_probe != 0x5A) {
        delta_serial_print("NX_FAULT_TEST: DATA_WRITE_FAIL\n");
        return 1;
    }
    delta_serial_print("NX_FAULT_TEST: data RW ok\n");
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
