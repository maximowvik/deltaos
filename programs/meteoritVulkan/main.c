/* programs/meteoritVulkan/main.c — дочерний сервис meteoritd для
 * клиентского Vulkan-бэкенда подсистемы Meteorit. */
#include "libdelta.h"
#include "system/meteoritd/meteoritd_ipc.h"

static int32_t vk_find_server(void)
{
    int32_t pid = (int32_t)delta_find_process("meteoritd.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteorit-compositor.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd");
    return pid;
}

int delta_main(unsigned drive)
{
    uint32_t args[6] = { MD_SERVICE_VULKAN, 0, 0, 0, 0, 0 };
    (void)drive;
    for (unsigned tries = 0u; tries < 100u; tries++) {
        int32_t pid = vk_find_server();
        int32_t st = 0;
        if (pid > 0 && md_ipc_call(pid, MD_OP_SERVICE_REGISTER, args, &st,
                                   0, 100u) == 0 && st == 0)
            break;
        delta_sleep(50u);
    }
    delta_serial_print("METEORIT-VULKAN: READY\n");
    for (;;)
        delta_sleep(1000u);
    return 0;
}
