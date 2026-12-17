; boot/longmode.asm — переход из 32-битного protected mode в long mode.
;
; Включается в конец bootloader.asm / iso_boot.asm (после boot/gdt.asm).
; Строит временные 4-уровневые таблицы страниц по физическому адресу
; 0x100000 (identity-map первых 4 GiB 2-МиБ страницами), включает PAE,
; EFER.LME и CR0.PG, загружает 64-битную GDT и прыгает в KERNEL_ADDR
; (kernel/entry.asm в BITS 64). 0x100000..0x107FFF выше KERNEL.BIN,
; BSS и стека ядра (стек заканчивается ниже 0x9F000); physmem резервирует
; этот диапазон в elf_reserve_memory() до vmem_init().

BITS 32

enter_long_mode:
    cli

    ; В protected mode после дальнего прыжка CS уже 0x08, но DS/ES/SS
    ; всё ещё имеют real-mode селектор 0 / limit 64 КиБ (VirtualBox и
    ; реальный CPU ловят #GP на записи в 0x100000). Перезагружаем их
    ; flat-дескриптором данных 0x10 и ставим 32-битный стек.
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, BOOT_STACK

    ; Обнулить 6 страниц: PML4, PDPT и 4 PD (0x100000..0x105FFF).
    mov edi, 0x100000
    xor eax, eax
    mov ecx, (6 * 4096) / 4
    rep stosd

    ; PML4[0] -> PDPT (0x101000): present | writable.
    mov dword [0x100000], 0x101003
    mov dword [0x100004], 0

    ; PDPT[0..3] -> PD0..PD3 (0x102000 + i*0x1000).
    mov dword [0x101000], 0x102003
    mov dword [0x101008], 0x103003
    mov dword [0x101010], 0x104003
    mov dword [0x101018], 0x105003

    ; 2048 записей PD (по 512 на 1 GiB): 2-МиБ identity-страницы,
    ; адреса 0..0xFFE00000. Флаги: P|RW|PS = 0x83.
    mov edi, 0x102000
    mov eax, 0x00000083
    mov ecx, 2048
.fill_pd:
    mov [edi], eax
    mov dword [edi + 4], 0
    add eax, 0x00200000
    add edi, 8
    loop .fill_pd

    mov eax, 0x100000
    mov cr3, eax

    mov eax, cr4
    or eax, (1 << 5) | (1 << 9) | (1 << 10) ; CR4.PAE | OSFXSR | OSXMMEXCPT
    mov cr4, eax

    mov ecx, 0xC0000080         ; IA32_EFER
    rdmsr
    or eax, (1 << 8)            ; EFER.LME
    wrmsr

    lgdt [gdt64_descriptor]

    mov eax, cr0
    or eax, 0x80000001          ; CR0.PG | CR0.PE
    mov cr0, eax

    ; 64-битный code descriptor (L=1) -> kernel/entry.asm (BITS 64).
    jmp dword 0x08:KERNEL_ADDR

    align 8
gdt64:
    dq 0x0000000000000000       ; null
    dq 0x00AF9A000000FFFF       ; 0x08: 64-bit code, present, ring0
    dq 0x00CF92000000FFFF       ; 0x10: flat data, present, ring0
gdt64_end:

gdt64_descriptor:
    dw gdt64_end - gdt64 - 1
    dd gdt64
