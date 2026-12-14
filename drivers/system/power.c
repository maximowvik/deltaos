#include "drivers/system/power.h"
#include "drivers/video/vga.h"

static inline void outb(unsigned short port, unsigned char val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

void hw_reboot(void)
{
    vga_print("Rebooting...\n");
    outb(0x64, 0xFE);
    while (1)
        __asm__ volatile("hlt");
}

void hw_poweroff(void)
{
    vga_print("Power off.\n");
    vga_print("CPU halted. Close QEMU window to exit.\n");
    while (1)
        __asm__ volatile("hlt");
}
