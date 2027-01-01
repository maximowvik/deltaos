; kernel/vbe_tramp.asm — вызов VBE BIOS из 64-битного ядра.
; Блоб фиксирован по физическому адресу 0x1000 (identity-карта), поэтому
; код и данные доступны и в long mode, и в compatibility/protected/real mode.
; Состояние long mode (GDT/IDT/CR0/стек) сохраняется и восстанавливается.

%define VBE_DATA      0x1A00
%define VBE_REQ_W     0x1A00
%define VBE_REQ_H     0x1A02
%define VBE_STATUS    0x1A04
%define VBE_MODE      0x1A06
%define VBE_WIDTH     0x1A08
%define VBE_HEIGHT    0x1A0A
%define VBE_BPP       0x1A0C
%define VBE_PITCH     0x1A0E
%define VBE_FB        0x1A10
%define VBE_LIST_SEG  0x1A14
%define VBE_LIST_OFF  0x1A16
%define VBE_CUR_MODE  0x1A18
%define VBE_FOUND     0x1A1A
%define VBE_TBPP      0x1A1C
%define VBE_ITER      0x1A1E

%define VBE_INFO_ADDR 0x1600
%define VBE_MODE_ADDR 0x1800
%define BOOT_REAL_SP  0x7A00

BITS 64
ORG 0x1000

vbe_tramp_start:
    pushfq
    cli
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [saved_rsp], rsp
    mov rax, cr0
    mov [saved_cr0], eax
    ; В long mode загрузка селекторов FS/GS сбрасывает их base в 0.
    ; Сохраняем base-адреса MSR, чтобы восстановить per-CPU GS.base
    ; после возврата из real mode.
    mov ecx, 0xC0000100          ; IA32_FS_BASE
    rdmsr
    mov [saved_fs_base], eax
    mov [saved_fs_base + 4], edx
    mov ecx, 0xC0000101          ; IA32_GS_BASE
    rdmsr
    mov [saved_gs_base], eax
    mov [saved_gs_base + 4], edx
    mov ecx, 0xC0000102          ; IA32_KERNEL_GS_BASE
    rdmsr
    mov [saved_kernel_gs_base], eax
    mov [saved_kernel_gs_base + 4], edx
    sgdt [saved_gdtr]
    sidt [saved_idtr]
    lgdt [temp_gdtr64]
    lea rax, [rel pm32_compat]
    push qword 0x18
    push rax
    retfq

BITS 32
pm32_compat:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, BOOT_REAL_SP

    ; Выключить paging и перейти к старому 32->16->real пути.
    mov eax, cr0
    and eax, 0x7FFFFFFF
    mov cr0, eax
    lgdt [temp_gdtr]
    jmp 0x08:pm16_entry

BITS 16
pm16_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov eax, cr0
    and eax, 0xFFFFFFFE
    mov cr0, eax
    jmp 0x0000:real_entry

real_entry:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov sp, BOOT_REAL_SP
    lidt [real_idtr]
    cld
    call vbe_bios_set_mode

real_back:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov sp, BOOT_REAL_SP
    lgdt [temp_gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x18:pm32_entry

; ---------------------------------------------------------------------------
; Real-mode VBE mode selection. DS=0, ES=0, stack below 0x7A00.
; Returns with result in VBE_DATA.
; ---------------------------------------------------------------------------
vbe_bios_set_mode:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov word [VBE_STATUS], 0
    mov word [VBE_FOUND], 0
    mov word [VBE_MODE], 0
    mov word [VBE_WIDTH], 0
    mov word [VBE_HEIGHT], 0
    mov word [VBE_BPP], 0
    mov word [VBE_PITCH], 0
    mov dword [VBE_FB], 0

    ; VBE controller information (AX=4F00, ES:DI=buffer, BX=0 for VBE 2.0)
    xor ax, ax
    mov es, ax
    mov di, VBE_INFO_ADDR
    mov ax, 0x4F00
    mov bx, 0
    int 0x10
    cmp ax, 0x004F
    jne .fail

    xor ax, ax
    mov ds, ax
    mov es, ax
    cmp dword [VBE_INFO_ADDR], 'VESA'
    jne .fail
    cmp word [VBE_INFO_ADDR + 4], 0x0200
    jb .fail

    ; Try 32 bpp first (native trim), then 8 bpp (palette modes).
    mov word [VBE_FOUND], 0
    mov word [VBE_TBPP], 32
    call vbe_scan_mode
    cmp word [VBE_FOUND], 0
    jne .found

    mov word [VBE_FOUND], 0
    mov word [VBE_TBPP], 8
    call vbe_scan_mode
    cmp word [VBE_FOUND], 0
    je .fail

.found:
    xor ax, ax
    mov ds, ax
    mov es, ax

    ; Re-query selected mode info (CX=mode without LFB bit).
    mov cx, [VBE_FOUND]
    mov di, VBE_MODE_ADDR
    mov ax, 0x4F01
    int 0x10
    cmp ax, 0x004F
    jne .fail

    ; Set mode with linear framebuffer flag (bit 14).
    mov bx, [VBE_FOUND]
    or bx, 0x4000
    mov ax, 0x4F02
    int 0x10
    cmp ax, 0x004F
    jne .fail

    ; Query actual mode information after the mode switch.
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov cx, [VBE_FOUND]
    mov di, VBE_MODE_ADDR
    mov ax, 0x4F01
    int 0x10
    cmp ax, 0x004F
    jne .fail

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, [VBE_MODE_ADDR + 0x12]
    mov [VBE_WIDTH], ax
    mov ax, [VBE_MODE_ADDR + 0x14]
    mov [VBE_HEIGHT], ax
    xor ax, ax
    mov al, [VBE_MODE_ADDR + 0x19]
    mov [VBE_BPP], ax
    mov ax, [VBE_MODE_ADDR + 0x10]
    mov [VBE_PITCH], ax
    mov ax, [VBE_MODE_ADDR + 0x28]
    mov dx, [VBE_MODE_ADDR + 0x2A]
    mov [VBE_FB], ax
    mov [VBE_FB + 2], dx
    mov ax, [VBE_FOUND]
    mov [VBE_MODE], ax
    mov word [VBE_STATUS], 1
.fail:
    xor ax, ax
    mov ds, ax
    mov es, ax
    ret

; Scan VBE mode list for req_width x req_height with VBE_TBPP bits.
; Sets VBE_FOUND (0 if not found).
vbe_scan_mode:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, [VBE_INFO_ADDR + 0x10]  ; mode list segment
    mov [VBE_LIST_SEG], ax
    mov ax, [VBE_INFO_ADDR + 0x0E]  ; mode list offset
    mov [VBE_LIST_OFF], ax
    mov word [VBE_ITER], 0
.loop:
    xor ax, ax
    mov ds, ax
    mov es, ax
    cmp word [VBE_ITER], 1024
    jae .none
    inc word [VBE_ITER]

    mov ax, [VBE_LIST_SEG]
    mov fs, ax
    mov si, [VBE_LIST_OFF]
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je .none
    add si, 2
    mov [VBE_LIST_OFF], si
    and cx, 0x3FFF
    jz .loop
    mov [VBE_CUR_MODE], cx

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov di, VBE_MODE_ADDR
    mov ax, 0x4F01
    int 0x10
    cmp ax, 0x004F
    jne .loop

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, [VBE_MODE_ADDR]
    and ax, 0x0081                 ; supported + linear framebuffer
    cmp ax, 0x0081
    jne .loop
    mov ax, [VBE_MODE_ADDR + 0x12]
    cmp ax, [VBE_REQ_W]
    jne .loop
    mov ax, [VBE_MODE_ADDR + 0x14]
    cmp ax, [VBE_REQ_H]
    jne .loop
    xor ax, ax
    mov al, [VBE_MODE_ADDR + 0x19]
    cmp ax, [VBE_TBPP]
    jne .loop

    xor ax, ax
    mov ds, ax
    mov ax, [VBE_CUR_MODE]
    mov [VBE_FOUND], ax
    ret
.none:
    xor ax, ax
    mov ds, ax
    mov word [VBE_FOUND], 0
    ret

BITS 32
pm32_entry:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    lgdt [saved_gdtr]          ; kernel GDT (64-bit code @0x08), low 32 base
    ; Восстановить CR0 (PG|PE|WP) и вернуться в long mode.
    mov eax, [saved_cr0]
    mov cr0, eax
    jmp dword 0x08:return64

BITS 64
return64:
    lgdt [saved_gdtr]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    ; Загрузка селекторов 0x10 сбросила base FS/GS — возвращаем MSR.
    mov ecx, 0xC0000100
    mov eax, [saved_fs_base]
    mov edx, [saved_fs_base + 4]
    wrmsr
    mov ecx, 0xC0000101
    mov eax, [saved_gs_base]
    mov edx, [saved_gs_base + 4]
    wrmsr
    mov ecx, 0xC0000102
    mov eax, [saved_kernel_gs_base]
    mov edx, [saved_kernel_gs_base + 4]
    wrmsr
    lidt [saved_idtr]
    mov rsp, [saved_rsp]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    popfq
    ret

align 8
temp_gdt:
    dq 0
    ; 0x08: 16-bit code, flat, limit 64 KiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0x00, 0x00
    ; 0x10: 16-bit data, flat, limit 64 KiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0x00, 0x00
    ; 0x18: 32-bit code, flat, limit 4 GiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xCF, 0x00
    ; 0x20: 32-bit data, flat, limit 4 GiB
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
temp_gdt_end:
temp_gdtr:
    dw temp_gdt_end - temp_gdt - 1
    dd temp_gdt
temp_gdtr64:
    dw temp_gdt_end - temp_gdt - 1
    dq temp_gdt
compat_ptr:
    dq pm32_compat
    dw 0x18

align 8
saved_rsp:  dq 0
saved_cr0:  dd 0
align 8
saved_fs_base:        dq 0
saved_gs_base:        dq 0
saved_kernel_gs_base: dq 0
saved_gdtr: times 10 db 0
saved_idtr: times 10 db 0
real_idtr:
    dw 0x03FF
    dd 0x00000000
vbe_tramp_end:
