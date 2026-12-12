; Общий код установки VBE-режима для BIOS-загрузчиков проекта:
; boot/bootloader.asm (FAT32, образ диска) и boot/iso_boot.asm (El Torito, ISO).
; Включающий файл должен определить строки vbe_set/vbe_fail.
; Предполагается DS = ES = 0, print_info уже включён или будет включён следом.

; Физические адреса служебных структур (ниже VBR 0x7C00).
VBE_INFO_ADDR  equ 0x5200   ; VBE Controller Information Block (512 байт)
MODE_INFO_ADDR equ 0x5400   ; VBE Mode Information Block (256 байт)
BOOTINFO_ADDR  equ 0x5000   ; boot_info_t (sizeof = 88, см. boot/bootinfo.h)
MEMMAP_ADDR    equ 0x6000   ; карта памяти mem_region_t (см. boot/bootinfo.h)

; ----------------------------------------------------------------------------
; Устанавливает видеорежим VBE 0x4103 (800x600, 256 цветов, линейный
; framebuffer). При любой ошибке откатывается в текстовый режим 0x03 и
; обнуляет magic в boot_info — ядро тогда работает в текстовой консоли.
; ----------------------------------------------------------------------------
set_vbe_mode:
  ; boot_info: 88 байт нулей (sizeof(boot_info_t), memmap-поля в хвосте)
  xor ax, ax
  mov es, ax
  mov di, BOOTINFO_ADDR
  mov cx, 88
  rep stosb

  mov si, vbe_set
  call print_info

  ; VBE Controller Information (AX=4F00)
  mov ax, 0x4F00
  mov edi, VBE_INFO_ADDR
  int 0x10
  cmp ax, 0x004F
  jne .fallback

  ; подпись "VESA" и версия VBE >= 2.0 (нужен LFB)
  cmp dword [VBE_INFO_ADDR], 'VESA'
  jne .fallback
  cmp word [VBE_INFO_ADDR + 0x04], 0x0200
  jb .fallback

  ; VBE Mode Information для 0x4103 (AX=4F01)
  mov ax, 0x4F01
  mov cx, 0x4103
  mov edi, MODE_INFO_ADDR
  int 0x10
  cmp ax, 0x004F
  jne .fallback

  test byte [MODE_INFO_ADDR], 0x01   ; режим поддерживается?
  jz .fallback
  test byte [MODE_INFO_ADDR], 0x80   ; linear framebuffer?
  jz .fallback
  cmp byte [MODE_INFO_ADDR + 0x19], 8 ; 256 цветов?
  jne .fallback

  ; заполняем boot_info->fb (magic проставим после успешной установки режима)
  mov eax, [MODE_INFO_ADDR + 0x28]        ; PhysBasePtr
  mov [BOOTINFO_ADDR + 24], eax
  movzx eax, word [MODE_INFO_ADDR + 0x12] ; XResolution
  mov [BOOTINFO_ADDR + 28], eax
  movzx eax, word [MODE_INFO_ADDR + 0x14] ; YResolution
  mov [BOOTINFO_ADDR + 32], eax
  movzx eax, byte [MODE_INFO_ADDR + 0x19] ; BitsPerPixel
  mov [BOOTINFO_ADDR + 36], eax
  movzx eax, word [MODE_INFO_ADDR + 0x10] ; BytesPerScanLine
  mov [BOOTINFO_ADDR + 40], eax
  mov dword [BOOTINFO_ADDR + 16], 1       ; num_cpu

  ; установка режима (AX=4F02, BX = режим | флаг LFB)
  mov ax, 0x4F02
  mov bx, 0x4103
  int 0x10
  cmp ax, 0x004F
  jne .fallback

  mov dword [BOOTINFO_ADDR], 0x53724572   ; BOOTINFO_MAGIC — режим включён
  mov al, 'G'                             ; отладочная метка "graphics" в debugcon
  out 0xE9, al
  ret

.fallback:
  mov dword [BOOTINFO_ADDR], 0            ; magic = 0 -> ядро уйдёт в текстовый режим
  mov ax, 0x0003                          ; вернуть 80x25 текст
  int 0x10
  mov si, vbe_fail
  call print_info
  ret
