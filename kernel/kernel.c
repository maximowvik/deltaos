/* kernel.c — deltaos: простая 32-битная ОС для x86 */
#include <stdint.h>
#include <stdbool.h>

#include <boot/bootinfo.h>

#include "vga.h"
#include "shell.h"
#include "status.h"
#include "version.h"
#include "input/keyboard/keyboard.h"
#include "input/keyboard/ps2.h"

/* Точка входа из kernel/entry.asm (после настройки сегментов и стека) */
int main(void)
{
    boot_info_t *info = (boot_info_t *)BOOT_INFO_ADDR;
    bool graphics = false;

    /* Если загрузчик смог включить VBE-режим — работаем в графике 800x600x256 */
    if (info->magic == BOOTINFO_MAGIC &&
        info->fb.addr != 0 &&
        info->fb.bpp == 8 &&
        info->fb.width != 0 && info->fb.height != 0 &&
        info->fb.pitch != 0)
    {
        vga_init_framebuffer(info->fb.addr, info->fb.pitch,
                             info->fb.width, info->fb.height);
        graphics = true;
    }

    vga_clear_screen();
    vga_cursor_init();
    status_init();

    if (graphics)
    {
        print_string("DeltaOS v" DELTA_OS_VERSION " - framebuffer 800x600x256 (VBE LFB)\n",
                     VGA_YELLOW, COLOR_DEFAULT);
    }
    else
    {
        print_string("DeltaOS v" DELTA_OS_VERSION " - VGA text mode 80x25\n",
                     VGA_YELLOW, COLOR_DEFAULT);
    }

    keyboard_init();
    shell_main(); /* не возвращается */

    return 0;
}
