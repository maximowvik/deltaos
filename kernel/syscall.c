/* kernel/syscall.c — int 0x80 system calls for user ELF programs.
 *
 * The kernel is still a single flat ring-0 image without paging, so user
 * programs (the ELF programs in programs/, loaded by kernel/elf.c at 0x400000) run at
 * ring 0 on their own stack and pass raw pointers in registers. The
 * vector works while interrupts are disabled: a software `int` always
 * vectors through the IDT. Only gate 0x80 is installed; every other
 * entry stays empty, so a stray hardware IRQ (IF=0 anyway) cannot end
 * up in uninitialized memory.
 *
 * SYS_EXIT is special: the dispatcher raises syscall_exit_requested and
 * the asm stub (kernel/syscall_asm.S) abandons the interrupt frame and
 * the program stack, resuming the kernel in the ELF loader trampoline.
 */
#include "syscall.h"
#include "vga.h"
#include "input/keyboard/ps2.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/fs.h"
#include "drivers/input/keyboard/keyboard.h"
#include "elf.h"
#include <stdint.h>

extern void syscall_entry(void);

/* Set by the SYS_EXIT case; consumed by the asm stub after popal. */
volatile int syscall_exit_requested;

/* Таблица IDT живёт в kernel/idt.c: idt_init() ставит все векторы,
 * включая 0x80 -> syscall_entry. Здесь приватной таблицы больше нет,
 * чтобы два lidt не перезаписывали друг друга. */

/* COM1 output for SYS_WRITE_SERIAL (the shell's serial helpers are
 * file-static in kernel/shell.c, so programs get their own copy here). */
static inline void ser_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t ser_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static void serial_write(const char *s)
{
    while (*s) {
        while (!(ser_inb(0x3F8 + 5) & 0x20)) { }
        ser_outb(0x3F8, (uint8_t)*s++);
    }
}

/* Gate 0x80 устанавливает idt_init() (kernel/idt.c). Функция оставлена
 * для совместимости вызова из main(): отдельная инициализация не нужна,
 * главное — вызвать idt_init() до запуска пользовательских программ. */
void syscall_init(void)
{
}

void syscall_dispatch(struct syscall_regs *regs)
{
    uint32_t a1 = regs->ebx, a2 = regs->ecx, a3 = regs->edx;
    uint32_t a4 = regs->esi, a5 = regs->edi;
    uint32_t ret = (uint32_t)-1; /* -ENOSYS for unknown numbers */

    switch (regs->eax) {
    case SYS_EXIT:
        syscall_exit_requested = 1;
        ret = 0;
        break;
    case SYS_PUT_CELL:
        vga_put_cell((int)a1, (int)a2, (char)a3,
                     (unsigned short)a4, (unsigned short)a5);
        ret = 0;
        break;
    case SYS_SCREEN_COLS:
        ret = vga_screen_cols();
        break;
    case SYS_SCREEN_ROWS:
        ret = vga_screen_rows();
        break;
    case SYS_POLL_KEY:
        ret = (uint32_t)keyboard_poll_key();
        break;
    case SYS_CLEAR_SCREEN:
        clear_screen();
        ret = 0;
        break;
    case SYS_CURSOR_VISIBILITY:
        vga_cursor_set_visibility((int)a1);
        ret = 0;
        break;
    case SYS_WRITE_STRING:
        print_string((const char *)(uintptr_t)a1, COLOR_DEFAULT, COLOR_DEFAULT);
        ret = 0;
        break;
    case SYS_WRITE_SERIAL:
        serial_write((const char *)(uintptr_t)a1);
        ret = 0;
        break;
    case SYS_BLOCK_READ:
        ret = block_read(a1, a2, (void *)(uintptr_t)a3) ? 1 : 0;
        break;
    case SYS_BLOCK_WRITE:
        ret = block_write(a1, a2, (const void *)(uintptr_t)a3) ? 1 : 0;
        break;
    case SYS_BLOCK_PRESENT:
        ret = block_present(a1) ? 1 : 0;
        break;
    case SYS_BLOCK_SECTOR_COUNT:
        ret = block_sector_count(a1);
        break;
    case SYS_BLOCK_MODEL:
        block_model(a1, (char *)(uintptr_t)a2, a3);
        ret = 0;
        break;
    case SYS_FS_INVALIDATE:
        fs_invalidate_drive(a1);
        ret = 0;
        break;
    case SYS_GET_CUR_DRIVE:
        ret = fs_get_cur_drive();
        break;
    case SYS_DRIVE_FOR_LETTER:
        ret = (uint32_t)block_drive_for_letter((char)a1);
        break;
    case SYS_BLOCK_LETTER:
        ret = (uint32_t)(uint8_t)block_letter(a1);
        break;
    case SYS_FILE_READ: {
        unsigned len = 0;
        if (a5)
            *((unsigned *)(uintptr_t)a5) = 0;
        ret = fs_read_file_full((const char *)(uintptr_t)a1,
                                (void *)(uintptr_t)a2, a3, &len) ? 1 : 0;
        if (a5)
            *((unsigned *)(uintptr_t)a5) = len;
        break;
    }
    case SYS_FILE_WRITE:
        ret = fs_write_file_full((const char *)(uintptr_t)a1,
                                 (const void *)(uintptr_t)a2, a3) ? 1 : 0;
        break;
    case SYS_GET_MODS: {
        uint32_t m = 0;
        if (keyboard_is_ctrl_down()) m |= MOD_CTRL;
        if (keyboard_is_shift_down()) m |= MOD_SHIFT;
        if (keyboard_is_caps_lock()) m |= MOD_CAPS;
        ret = m;
        break;
    }
    case SYS_GET_ARGS: {
        const char *s = elf_get_prog_args();
        char *dst = (char *)(uintptr_t)a1;
        unsigned cap = a2, i = 0;
        if (dst && cap) {
            while (s[i] && i + 1 < cap) {
                dst[i] = s[i];
                ++i;
            }
            dst[i] = '\0';
        }
        ret = i;
        break;
    }
    default:
        break;
    }
    regs->eax = ret;
}
