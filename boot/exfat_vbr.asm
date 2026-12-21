; Короткий VBR-код exFAT: размещается в boot sector начиная со смещения 120
; (после BPB) и загружает расширение exFAT с абсолютного LBA EXFAT_EXT_LBA.
BITS 16
%include "layout.inc"
ORG VBR_ADDR + 120

start:
  mov [boot_drive], dl
  ; DS:SI = запись раздела из MBR; начало раздела сохраняем для расширения.
  mov eax, [si + 8]
  mov [EXFAT_PART_LBA_ADDR], eax
  mov eax, EXFAT_EXT_LBA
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
error_message db 'exFAT: cannot read boot code', 13, 10, 0
%include "disk.asm"
%include "print.asm"

times 390 - ($ - $$) db 0
