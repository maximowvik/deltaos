BITS 16
%include "layout.inc"
ORG VBR_ADDR

  jmp short start
  nop
  times 90 - ($ - $$) db 0      ; OEM, BPB и EBPB заполняет mkfs.fat

; Вход из MBR: DL = BIOS drive, DS:SI = запись раздела, DS = ES = SS = 0.
start:
  mov [boot_drive], dl
  ; Расширение VBR лежит в зарезервированной области, вне BPB/FSInfo и копий.
  cmp word [BPB_SECTOR_SIZE], SECTOR_SIZE
  jne .fail
  cmp word [BPB_RESERVED], FAT32_EXT_SECTOR + FAT32_EXT_SECTORS
  jb .fail
  cmp dword [si + 12], FAT32_EXT_SECTOR + FAT32_EXT_SECTORS
  jb .fail
  mov eax, [si + 8]
  add eax, FAT32_EXT_SECTOR
  jc .fail
  mov bx, FAT32_EXT_ADDR
  mov cx, FAT32_EXT_SECTORS
  call edd_read
  jc .fail
  mov dl, [boot_drive]
  jmp 0:FAT32_EXT_ADDR

.fail:
  mov si, error_message
  jmp boot_error

boot_drive db 0
error_message db 'VBR: cannot read FAT32 boot code', 13, 10, 0
%include "disk.asm"
%include "print.asm"

times 510 - ($ - $$) db 0
dw 0xAA55
