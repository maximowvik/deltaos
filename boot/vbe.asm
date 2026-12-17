; Общий код установки VBE-режима для BIOS-загрузчиков проекта:
; boot/bootloader.asm (FAT32, образ диска) и boot/iso_boot.asm (El Torito, ISO).
; Включающий файл должен определить строки vbe_set/vbe_fail.
; Предполагается DS = ES = 0, print_info уже включён или будет включён следом.

; Физические адреса служебных структур (ниже VBR 0x7C00).
VBE_INFO_ADDR  equ 0x5200   ; VBE Controller Information Block (512 байт)
MODE_INFO_ADDR equ 0x5400   ; VBE Mode Information Block (256 байт)
BOOTINFO_ADDR  equ 0x5000   ; boot_info_t (sizeof = 112, см. boot/bootinfo.h)
MEMMAP_ADDR    equ 0x6000   ; карта памяти mem_region_t (см. boot/bootinfo.h)

; ----------------------------------------------------------------------------
; Bootloader keeps VGA text mode 80x25 and only publishes a valid boot_info.
; The kernel switches to the graphical VBE mode (1024x768, 32 bpp, fallback
; 8 bpp) after all kernel init and before loading shell/user programs.
; This keeps the early boot log readable in text mode; the real-mode VBE
; switch lives in kernel/vbe_tramp.asm.
; ----------------------------------------------------------------------------
set_vbe_mode:
  ; boot_info: 112 байт нулей (sizeof(boot_info_t), включая firmware
  ; и поля RAM-диска ISO)
  cld
  xor ax, ax
  mov es, ax
  mov di, BOOTINFO_ADDR
  mov cx, 112
  rep stosb

  mov si, vbe_set
  call print_info

  mov ax, 0x0003          ; гарантированно 80x25 VGA text mode
  int 0x10

  mov dword [BOOTINFO_ADDR], 0x53724572   ; BOOTINFO_MAGIC
  mov dword [BOOTINFO_ADDR + 88], 1       ; BOOTINFO_FIRMWARE_BIOS
  mov al, 'G'                             ; сохранённый маркер стадии видео
  out 0xE9, al
  ret
