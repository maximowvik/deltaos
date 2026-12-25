BITS 64
EXTERN main
EXTERN _bss_start
EXTERN _bss_end
EXTERN _bootstrap_stack_end

global _start
section .text

CODE_SEG equ 0x08
DATA_SEG equ 0x10

_start:
    cld

    ; DEBUG: 'K' — дошли до 64-битного входа ядра
    mov dx, 0xE9
    mov al, 'K'
    out dx, al

    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    mov rsp, strict qword _bootstrap_stack_end
    mov rbp, rsp

    ; Обнуляем BSS (в плоском бинарнике он отсутствует)
    mov rdi, _bss_start
    mov rcx, _bss_end
    sub rcx, rdi
    xor eax, eax
    mov r8, rcx
    shr rcx, 3
    rep stosq
    mov rcx, r8
    and rcx, 7
    rep stosb

    ; DEBUG: 'C' — перед вызовом main
    mov dx, 0xE9
    mov al, 'C'
    out dx, al

    call main

    cli
.hang:
    hlt
    jmp .hang
