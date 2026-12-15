; Начальный сектор El Torito (no-emulation) для ISO-образа.
;
; BIOS (SeaBIOS и др.) загружает этот образ по адресу 0x7C00 и передаёт
; в DL номер CD-привода. В отличие от HDD-цепочки (MBR -> VBR -> FAT32,
; boot/mbr.asm + boot/vbr.asm) CD читается вызовами EDD (INT 13h AH=42h)
; секторами по 2048 байт, а раздел MBR на CD отсутствует, поэтому FAT32
; здесь неприменима: ядро лежит в ISO файлом KERNEL.BIN;1 и загружается
; напрямую в 0x10000. LBA extent'а ядра и число его секторов вписывает
; tools/make_iso.py, заменяя магические константы у kernel_lba/kernel_sectors
; (образ собирается ровно на один CD-сектор — 2048 байт, см. times ниже).

BITS 16
%include "layout.inc"
ORG VBR_ADDR

ISO_SECTOR_SIZE equ 2048

start:
  cli
  xor ax, ax
  mov ds, ax
  mov es, ax
  mov ss, ax
  mov sp, BOOT_STACK
  cld
  sti

  mov [boot_drive], dl

  mov ax, 0x0003
  int 0x10

  mov si, boot_mes
  call print_info

  mov ax, KERNEL_ADDR >> 4
  mov [dest_segment], ax
  mov eax, [kernel_lba]
  mov [cur_lba], eax
  mov eax, [kernel_sectors]
  mov [sectors_left], eax
  call load_kernel
  jc .disk_error

  mov si, entering_to_pm
  call print_info
  call set_vbe_mode    ; текст 80x25; графику включит ядро после init, как в boot/bootloader.asm
  call detect_bios_info ; E820/RSDP в boot_info (паритет с UEFI, boot/biosinfo.asm)
  ; Загрузочный носитель — CD/DVD (bootinfo.h: BOOT_ROOT_CD = 3).
  movzx eax, byte [boot_drive]
  shl eax, 8
  or eax, 3
  mov [BOOTINFO_ADDR + 48], eax ; root_dev
  jmp mov_to_pm

.disk_error:
  mov si, kernel_error
  jmp boot_error

; Читает kernel_sectors CD-секторов начиная с kernel_lba в KERNEL_ADDR.
; Один вызов EDD — один сектор: буфер не пересекает границу 64 КиБ,
; сегмент назначения сдвигается на ISO_SECTOR_SIZE/16 параграфов.
; CF=1, если сектор не прочитался и после повторов со сбросом диска.
load_kernel:
.next_sector:
  cmp dword [sectors_left], 0
  je .done
  mov byte [retries], 5
.retry:
  mov eax, [cur_lba]
  mov es, [dest_segment]
  xor bx, bx
  mov cx, 1
  call edd_read
  jnc .sector_ok
  mov ah, 0x00              ; сброс диска перед повтором
  mov dl, [boot_drive]
  int 0x13
  dec byte [retries]
  jnz .retry
  stc
  ret
.sector_ok:
  inc dword [cur_lba]
  add word [dest_segment], ISO_SECTOR_SIZE / 16
  dec dword [sectors_left]
  jmp .next_sector
.done:
  clc
  ret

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

  ; Far jump to kernel at 0x10000 using flat code segment (selector 8)
  ; Must use dword to get a 32-bit offset (jmp word truncates 0x10000 -> 0x0000)
  jmp dword CODE_SEG:KERNEL_ADDR

; Эти две константы заменяет tools/make_iso.py при сборке ISO.
; Значения должны оставаться уникальными 4-байтными сигнатурами в образе.
kernel_lba:     dd 0xDEADBE01
kernel_sectors: dd 0xDEADBE02

cur_lba      dd 0
sectors_left dd 0
dest_segment dw 0
retries      db 0
boot_drive   db 0
boot_mes       db 'Loading KERNEL.BIN from ISO...', 13, 10, 0
kernel_error   db 'ISO: cannot load KERNEL.BIN', 13, 10, 0
entering_to_pm db 'Switching to protected 32-bit mode', 13, 10, 0
vbe_set        db 'Starting in VGA text mode 80x25...', 13, 10, 0
vbe_fail       db 'VBE graphics unavailable, using VGA text mode', 13, 10, 0

%include "gdt.asm"
%define IDT_ENTRIES 32
%include "idt.asm"
%include "print.asm"
%include "disk.asm"

; El Torito в режиме no-emulation загружает образ целиком одним extent'ом;
; образ обязан уместиться в один CD-сектор (иначе NASM упадёт на times).
times ISO_SECTOR_SIZE - ($ - $$) db 0
