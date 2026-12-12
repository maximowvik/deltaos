/* kernel.c — deltaos: простая 32-битная ОС для x86 */
#include <stdint.h>
#include <stdbool.h>

#include <boot/bootinfo.h>

#include "vga.h"
#include "idt.h"
#include "syscall.h"
#include "shell.h"
#include "status.h"
#include "version.h"
#include "panic.h"
#include "physmem.h"
#include "vmem.h"
#include "printk.h"
#include "input/keyboard/keyboard.h"
#include "input/keyboard/ps2.h"

/* Точка входа из kernel/entry.asm (после настройки сегментов и стека) */
int main(void)
{
    boot_info_t *info = (boot_info_t *)BOOT_INFO_ADDR;
    bool graphics = false;

    /* Полная IDT (исключения + int 0x80) — до любого кода, который
     * может сгенерировать исключение. Прерывания при этом не включаем (sti): poll-ядро обходится без IRQ. */
    idt_init();

    /* Ранний printk/klog (пункт 1.1.4 TODO): debugcon работает уже сейчас,
     * до VGA, и переживает будущие падения в журнале (shell `dmesg`). */
    klog_init();
    klog_print(KLOG_INFO, "[boot] DeltaOS %s (early printk ready)\n",
               DELTA_OS_VERSION);
    if (info->magic == BOOTINFO_MAGIC) {
        klog_print(KLOG_INFO,
                   "[boot] boot_info ok: total_memory=%u fb=%ux%u@%u "
                   "fb_addr=0x%x rsdp=0x%x\n",
                   info->total_memory, info->fb.width, info->fb.height,
                   info->fb.bpp, info->fb.addr, info->rsdp_addr);
    } else {
        klog_print(KLOG_WARNING,
                   "[boot] boot_info magic invalid (0x%x), text mode assumed\n",
                   info->magic);
    }

    /* Если загрузчик смог включить VBE-режим — работаем в графике 800x600x256 */
    if (info->magic == BOOTINFO_MAGIC &&
        info->fb.addr != 0 &&
        (info->fb.bpp == 8 || info->fb.bpp == 32) &&
        info->fb.width != 0 && info->fb.height != 0 &&
        info->fb.pitch != 0)
    {
        vga_init_framebuffer(info->fb.addr, info->fb.pitch,
                             info->fb.width, info->fb.height,
                             info->fb.bpp, info->fb_format);
        graphics = true;
    }

    vga_clear_screen();
    vga_cursor_init();
    status_init();

    if (graphics && info->fb.bpp == 32)
    {
        print_string("DeltaOS v" DELTA_OS_VERSION " - framebuffer GOP 32bpp (UEFI)\n",
                     VGA_YELLOW, COLOR_DEFAULT);
    }
    else if (graphics)
    {
        print_string("DeltaOS v" DELTA_OS_VERSION " - framebuffer 800x600x256 (VBE LFB)\n",
                     VGA_YELLOW, COLOR_DEFAULT);
    }
    else
    {
        print_string("DeltaOS v" DELTA_OS_VERSION " - VGA text mode 80x25\n",
                     VGA_YELLOW, COLOR_DEFAULT);
    }

    /* Физическая память (TODO 1.2.1): bitmap-аллокатор по карте памяти
     * загрузчика. Метка 'Y' в debugcon — аллокатор готов и пробная
     * страница выделяется/освобождается; 'N' — карте нет/памяти нет. */
    {
        bool mem_ok = physmem_init();
        uint32_t probe = 0;

        if (mem_ok) {
            probe = alloc_page();
            if (probe != 0)
                free_page(probe);
            else
                mem_ok = false;
        }
        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)(mem_ok ? 'Y' : 'N')),
                         "Nd"((uint16_t)0xE9));
        if (mem_ok) {
            print_string("Physical memory: ", VGA_CYAN, COLOR_DEFAULT);
            print_dec(physmem_total_pages(), VGA_CYAN, COLOR_DEFAULT);
            print_string(" pages (free ", VGA_CYAN, COLOR_DEFAULT);
            print_dec(physmem_free_pages(), VGA_CYAN, COLOR_DEFAULT);
            print_string(")\n", VGA_CYAN, COLOR_DEFAULT);
        } else {
            print_string("Physical memory unavailable\n", VGA_RED,
                         COLOR_DEFAULT);
        }
    }

    /* Виртуальная память (TODO 1.2.2): строит таблицы страниц поверх
     * physmem, identity-картит низкую память/RAM/framebuffer и включает
     * paging 4 KiB; внутри — пробные map и CoW page fault. Метка 'V'
     * в debugcon — paging работает, 'v' — ядро живёт без него. */
    {
        bool vm_ok = vmem_init();

        __asm__ volatile("outb %0, %1" : :
                         "a"((uint8_t)(vm_ok ? 'V' : 'v')),
                         "Nd"((uint16_t)0xE9));
        if (vm_ok) {
            print_string("Virtual memory: paging on (4 KiB pages)\n",
                         VGA_CYAN, COLOR_DEFAULT);
            klog_print(KLOG_INFO,
                       "[vmem] paging on: pd=0x%x mapped=%u pages\n",
                       vmem_kernel_pd_phys(),
                       vm_mapped_pages(vmem_current_space()));
        } else {
            print_string("Virtual memory unavailable (paging off)\n",
                         VGA_RED, COLOR_DEFAULT);
            klog_print(KLOG_WARNING,
                       "[vmem] paging unavailable, running without it\n");
        }
    }

    keyboard_init();
    syscall_init(); /* int 0x80 для пользовательских ELF-программ */
    shell_main(); /* не возвращается */

    return 0;
}
