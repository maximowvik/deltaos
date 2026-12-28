/* programs/meteorit-widgets/main.c — дочерний сервис meteoritd,
 * управляющий библиотекой meterorit-widgets как единым UI-слоем. */
#include "libdelta.h"
#include "system/meteoritd/meteoritd_ipc.h"
#include "meterorit_widgets.h"

static mw_context_t g_ctx;

static int32_t svc_find_server(void)
{
    int32_t pid = (int32_t)delta_find_process("meteoritd.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteorit-compositor.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd");
    return pid;
}

static void svc_register(void)
{
    uint32_t args[6] = { MD_SERVICE_WIDGETS, 0, 0, 0, 0, 0 };
    for (unsigned tries = 0u; tries < 100u; tries++) {
        int32_t pid = svc_find_server();
        int32_t st = 0;
        if (pid > 0 && md_ipc_call(pid, MD_OP_SERVICE_REGISTER, args, &st,
                                   0, 100u) == 0 && st == 0)
            return;
        delta_sleep(50u);
    }
}

int delta_main(unsigned drive)
{
    (void)drive;
    mw_ctx_init(&g_ctx, 0);
    (void)mw_add(&g_ctx, MW_VLAYOUT, 1, 0, 0, 320, 240);
    svc_register();
    delta_serial_print("METEORIT-WIDGETS: READY\n");
    for (;;)
        delta_sleep(1000u);
    return 0;
}
