#ifndef INTERRUPTS_H
#define INTERRUPTS_H

#include "vga.h"

/* Minimal fixed-width types (project uses -nostdinc) */
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

/* Hardware control: power off and reboot */
void hw_poweroff(void);
void hw_reboot(void);

/* Scan code -> ASCII conversion (QWERTY, make codes only, with modifiers) */
char scan_code_to_ascii(u8 sc, int shift);

#endif /* INTERRUPTS_H */