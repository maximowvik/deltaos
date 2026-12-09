#include "interrupts.h"

/* Minimal port I/O */
static inline void outb(u16 port, u8 val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline u8 inb(u16 port) {
    u8 val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* ---------- Scan code to ASCII (QWERTY, make codes only) ---------- */
/* Base (no shift) scan code -> ASCII table. Indexed by scan code. 0 means unprintable / ignored. */
static const char sc_ascii[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,  'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',   0,
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,   '*',   0,
    ' ',  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
};

/* Shifted scan code -> ASCII table. Same layout but with shift applied. */
static const char sc_ascii_shift[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,  'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',   0,
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,   '*',   0,
    ' ',  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
};

/* Текущее состояние модификаторов */
static volatile bool g_shift = false;

/* Scan code -> ASCII conversion (QWERTY, make codes only, with modifiers) */
char scan_code_to_ascii(u8 sc, int shift) {
    if (sc < 128) {
        if (shift)
            return sc_ascii_shift[sc];
        else
            return sc_ascii[sc];
    }
    return 0;
}

/* ---------- Hardware control ---------- */

void hw_reboot(void) {
    vga_print("Rebooting...\n");
    outb(0x64, 0xFE);
    while (1) {
        __asm__ volatile("hlt");
    }
}

void hw_poweroff(void) {
    vga_print("Power off.\n");
    vga_print("CPU halted. Close QEMU window to exit.\n");
    while (1) {
        __asm__ volatile("hlt");
    }
}