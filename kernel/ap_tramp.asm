; kernel/ap_tramp.asm — многоядерный AP startup trampoline (SMP-003).
; Копируется BSP в физический адрес 0x8000 (identity-карта ядра).
; INIT-SIPI запускает AP с CS=0x0800, IP=0 (physical 0x8000). Код сразу
; нормализует CS на 0, включает protected/long mode, загружает kernel CR3
; и передаёт управление C-функции ap_main(cpu_index).
;
; Параметры BSP пишет в фиксированную область 0x8E00 до SIPI.

%define AP_VAR_ENTRY 0x8E00
%define AP_VAR_CPU   0x8E08
%define AP_VAR_STACK 0x8E10
%define AP_VAR_CR3   0x8E18
%define AP_REAL_SP   0x7A00

BITS 16
ORG 0x8000

ap_tramp_start:
    cli
    jmp 0x0000:ap_real_normalized

ap_real_normalized:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov sp, AP_REAL_SP
    lgdt [ap_gdtr32]

    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:ap_pm32

BITS 32
ap_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, AP_REAL_SP

    ; PAE + PG + PE, EFER.LME, загружаем kernel PML4.
    mov eax, cr4
    or eax, (1 << 5)
    mov cr4, eax
    mov eax, AP_VAR_CR3
    mov eax, [eax]
    mov cr3, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8)
    wrmsr

    mov eax, cr0
    or eax, 0x80000001
    mov cr0, eax
    jmp 0x18:ap_lm64

BITS 64
ap_lm64:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rax, AP_VAR_STACK
    mov rsp, [rax]
    and rsp, -16

    mov rcx, AP_VAR_CPU
    mov rdi, [rcx]
    mov rax, AP_VAR_ENTRY
    mov rax, [rax]
    call rax

ap_halt:
    cli
    hlt
    jmp ap_halt

align 8
ap_gdt:
    dq 0
    ; 0x08: 32-bit code, flat 4 GiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xCF, 0x00
    ; 0x10: 32-bit data, flat 4 GiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
    ; 0x18: 64-bit code
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xAF, 0x00
    ; 0x20: data
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
ap_gdt_end:
ap_gdtr32:
    dw ap_gdt_end - ap_gdt - 1
    dd ap_gdt
