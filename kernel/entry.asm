[BITS 32]
EXTERN main
EXTERN _bss_start
EXTERN _bss_end
EXTERN _stack_end

global _start
section .text

; константы для gdt, высчитаны в ручную
; Null descriptor (0) + Code descriptor (8) + Data descriptor (16)
CODE_SEG equ 0x08
DATA_SEG equ 0x10

_start:
    cld

    ; DEBUG: 'K' — дошли до входа ядра в 32-битном режиме
    mov dx, 0xE9
    mov al, 'K'
    out dx, al

    ; инициализируем сегментные регистры
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov ss, ax

    ; инициализируем стек (верх стека = _stack_end, растёт вниз)
    mov esp, _stack_end
    mov ebp, esp

    ; Обнуляем BSS (в плоском бинарнике он отсутствует)
    mov edi, _bss_start
    mov ecx, _bss_end
    sub ecx, edi
    xor eax, eax
    mov edx, ecx
    shr ecx, 2             ; dword'ами
    rep stosd
    mov ecx, edx
    and ecx, 3             ; остаток в байтах
    rep stosb

    ; Прерывания остаются выключенными (bootloader заходит сюда с cli;
    ; мы не делаем sti до установки IDT), чтобы аппаратный IRQ из
    ; виртуальной машины не привёл к triple fault на пустом IDTR.
    ; Shell опрашивает клавиатуру напрямую, поэтому IRQ не требуются.

    ; DEBUG: 'C' — перед вызовом main
    mov dx, 0xE9
    mov al, 'C'
    out dx, al

    call main

    ; при выходе из ядра зависаем
    cli

.hang:
    hlt
    jmp .hang
