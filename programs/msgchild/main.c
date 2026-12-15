/* msgchild — дочерний процесс для проверки delta_spawn/delta_ipc_send
 * (TODO 1.8.2): отправляет сообщение родителю и завершается с кодом 23. */

#include "libdelta.h"

int delta_main(unsigned drive)
{
    static const char payload[] = "hello-parent";
    int parent = delta_getppid();
    (void)drive;
    if (parent <= 0)
        return 91;
    if (delta_ipc_send(parent, 7, payload, 12) != 0)
        return 92;
    return 23;
}
