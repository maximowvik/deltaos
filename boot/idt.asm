; boot/idt.asm - Minimal IDT for the bootloader (16-bit real mode, 32-bit protected mode)
; IDT at 0x9000, 256 entries (2048 bytes). Each entry 8 bytes: offset_low(2), selector(2), flags(1), always0(1), offset_high(2).
; All vectors point to 0x10000 (kernel load address) for simplicity.

org 0x9000

; IDT descriptor (lidt): limit = 2047 (0x07FF), base = 0x9000
idtr:
    dw 0x07FF       ; limit = 2047 (255*8 - 1)
    dd 0x9000       ; base address

; Fill IDT table with 256 entries (256 * 8 bytes = 2048 bytes)
; Vector 0 (divide error): offset = 0x10000, selector = code segment (0x08), flags = 0x80 (interrupt)
; Other vectors: offset = 0x10000, selector = 0x08, flags = 0x80, always0 = 0

; Fill vector 0 (divide error)
db 0, 0, 0x08, 0x80, 0, 0, 0, 0x10000, 0, 0, 0x10000, 0, 0

; Fill vectors 1-255 (common handler)
repeat 255
    db 0, 0, 0x08, 0x80, 0, 0, 0, 0x10000, 0, 0, 0x10000, 0, 0
endrepeat