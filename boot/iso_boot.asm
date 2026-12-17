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
  ; Загрузить весь ISO в RAM: при загрузке через Ventoy/GRUB (memdisk)
  ; ядро не видит виртуальный CD как ATAPI, но читает ISO9660 из RAM.
  call load_iso_to_ram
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

; Читает весь образ ISO в RAM по адресу RAMDISK_ADDR и кладёт адрес/размер
; в boot_info. Нужно при цепочке Ventoy/GRUB (memdisk): BIOS подменяет
; загрузочный привод, ATAPI CD может отсутствовать, но ISO доступен через
; INT13h как CD-сектора по 2048 байт.
ISO_BOUNCE_SEG equ 0x0900          ; 0x9000: буфер одного CD-сектора
RAMDISK_ADDR   equ 0x02000000      ; 32 МиБ (выше ELF_FILE_BUF 16 МиБ)
load_iso_to_ram:
  pushad
  in al, 0x92                  ; A20: копирование в RAM выше 1 МиБ
  or al, 2
  out 0x92, al
  mov eax, [iso_sectors]
  test eax, eax
  jz .out
  lgdt [gdt_descriptor]
  mov dword [iso_lba], 0
  mov dword [ram_dest], RAMDISK_ADDR
  mov dword [iso_left], eax
  mov dword [iso_done], 0
.loop:
  cmp dword [iso_left], 0
  je .done
  mov ax, ISO_BOUNCE_SEG
  mov es, ax
  mov eax, [iso_lba]
  xor bx, bx
  mov cx, 1
  call edd_read
  jc .out                        ; неполный образ не публикуем
  call copy_sector_pm
  inc dword [iso_lba]
  add dword [ram_dest], ISO_SECTOR_SIZE
  add dword [iso_done], ISO_SECTOR_SIZE
  dec dword [iso_left]
  jmp .loop
.done:
  mov dword [BOOTINFO_ADDR + 100], RAMDISK_ADDR
  mov dword [BOOTINFO_ADDR + 104], 0
  mov eax, [iso_done]
  mov [BOOTINFO_ADDR + 108], eax
.out:
  popad
  ret

; Копирует 2048 байт из физического 0x9000 в [ram_dest] через временный
; protected mode (плоские сегменты 4 ГБ), затем возвращается в real mode.
copy_sector_pm:
  cli
  mov eax, cr0
  or al, 1
  mov cr0, eax
  jmp dword CODE_SEG:.pm
BITS 32
.pm:
  mov ax, DATA_SEG
  mov ds, ax
  mov es, ax
  mov fs, ax
  mov gs, ax
  mov ss, ax
  mov esi, ISO_BOUNCE_SEG << 4
  mov edi, dword [ram_dest]
  mov ecx, ISO_SECTOR_SIZE / 4
  rep movsd
  ; Переходим на 16-битный сегмент кода перед сбросом PE, иначе после
  ; сброса PE CS.D=1 и дальний переход декодируется как 32-битный.
  jmp dword CODE16_SEG:.pm16
BITS 16
.pm16:
  mov eax, cr0
  and al, 0xFE
  mov cr0, eax
  db 0xEA
  dw .rm
  dw 0
.rm:
  xor ax, ax
  mov ds, ax
  mov es, ax
  mov ss, ax
  sti
  ret

iso_lba   dd 0
iso_left  dd 0
iso_done  dd 0
ram_dest  dd 0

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

  ; Переход в long mode через 32-битный код загрузчика (см. longmode.asm).
  jmp dword CODE_SEG:enter_long_mode

; Эти две константы заменяет tools/make_iso.py при сборке ISO.
; Значения должны оставаться уникальными 4-байтными сигнатурами в образе.
kernel_lba:     dd 0xDEADBE01
kernel_sectors: dd 0xDEADBE02
iso_sectors:    dd 0xDEADBE03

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
%include "longmode.asm"

; El Torito в режиме no-emulation загружает образ целиком одним extent'ом;
; образ обязан уместиться в один CD-сектор (иначе NASM упадёт на times).
times ISO_SECTOR_SIZE - ($ - $$) db 0
