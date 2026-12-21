BITS 16
%include "layout.inc"
ORG MBR_ADDR

  cli
  xor ax, ax
  mov ds, ax
  mov es, ax
  mov ss, ax
  mov sp, BOOT_STACK
  cld
  ; Освобождаем 0x7C00 для загрузочного сектора раздела, сохраняя таблицу MBR.
  mov si, VBR_ADDR
  mov di, MBR_ADDR
  mov cx, SECTOR_SIZE / 2
  rep movsw
  jmp 0:relocated

relocated:
  mov [boot_drive], dl
  sti

  mov bx, 0x55AA
  mov ah, 0x41
  stc
  int 0x13
  jc .fail
  cmp bx, 0xAA55
  jne .fail
  test cx, 1
  jz .fail

  mov si, partition_table
  mov cx, 4
.scan:
  cmp byte [si], 0x80
  jne .next
  mov al, [si + 4]
  cmp al, 0x07
  je .found
  cmp al, 0x0C
  je .found
  cmp al, 0x0B
  je .found
.next:
  add si, 16
  loop .scan
  jmp .fail

.found:
  mov eax, [si + 8]
  test eax, eax
  jz .fail
  mov bx, VBR_ADDR
  mov cx, 1
  call edd_read
  jc .fail
  cmp word [VBR_ADDR + 510], 0xAA55
  jne .fail
  ; Передаём VBR номер диска в DL и адрес выбранной записи MBR в DS:SI.
  mov dl, [boot_drive]
  jmp 0:VBR_ADDR

.fail:
  mov si, error_message
  jmp boot_error

boot_drive db 0
error_message db 'MBR: cannot boot exFAT partition (BIOS EDD required)', 13, 10, 0
%include "disk.asm"
%include "print.asm"

times 446 - ($ - $$) db 0
partition_table:
  db 0x80, 0xFE, 0xFF, 0xFF       ; активный раздел, используются LBA
  db 0x07, 0xFE, 0xFF, 0xFF       ; exFAT/NTFS LBA
  dd FAT32_PART_LBA, FAT32_PART_SECTORS
  times 3 * 16 db 0
  dw 0xAA55
