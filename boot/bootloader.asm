BITS 16
%include "layout.inc"
ORG BOOT_ADDR

start:
  mov ax, 0x0003
  int 0x10

  mov si, boot_mes
  call print_info
  mov si, kernel_name
  mov dx, KERNEL_ADDR >> 4
  mov ecx, KERNEL_LIMIT - KERNEL_ADDR
  call FAT32_LOAD_FILE
  jc .disk_error

  mov si, entering_to_pm
  call print_info
  call set_vbe_mode    ; текст 80x25; графику включит ядро после init
  call detect_bios_info ; E820/RSDP в boot_info (паритет с UEFI, boot/biosinfo.asm)
  ; Загрузочный носитель — HDD (bootinfo.h: BOOT_ROOT_HDD = 2).
  mov dword [BOOTINFO_ADDR + 48], 2 ; root_dev
  jmp mov_to_pm

.disk_error:
  mov si, kernel_error
  jmp boot_error

; Установка видеорежима вынесена в общий boot/vbe.asm (HDD и ISO).
%include "vbe.asm"
%include "biosinfo.asm"

mov_to_pm:
  ; DEBUG: entering protected mode
  mov al, 'P'
  out 0xE9, al

  in al, 0x92   ; чтение порта и запись значения в AL
  or al, 2      ; устанавливаем бит №1 в AL (A20 gate bit)
  out 0x92, al  ; обратно записываем значение из al в  порт 0x92

  cli ; отключаем аппаратные прерывания до настройки IDT

  lgdt [gdt_descriptor]
  lidt [idtr_boot]     ; временная IDT до kernel/idt.c (boot/idt.asm)

  mov eax, cr0         ; Установить бит PE(Protected Mode)
  or eax, 1
  mov cr0, eax

  ; Сначала в 32-битный код загрузчика: он построит 4-уровневые
  ; страницы, включит long mode и прыгнет в 64-битное ядро.
  jmp dword CODE_SEG:enter_long_mode

kernel_name    db 'KERNEL.BIN', 0
boot_mes       db 'Loading KERNEL.BIN from exFAT...', 13, 10, 0
kernel_error   db 'exFAT: cannot load KERNEL.BIN', 13, 10, 0
entering_to_pm db 'Switching to protected 32-bit mode', 13, 10, 0
vbe_set        db 'Starting in VGA text mode 80x25...', 13, 10, 0
vbe_fail       db 'VBE graphics unavailable, using VGA text mode', 13, 10, 0

%include "gdt.asm"
%include "idt.asm"
%include "print.asm"
%include "longmode.asm"

%if ($ - $$) > (KERNEL_ADDR - BOOT_ADDR)
  %error BOOT.BIN does not fit below the kernel
%endif
