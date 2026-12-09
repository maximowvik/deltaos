; Чтение через BIOS EDD. Поддержка проверяется в MBR, номер диска — в boot_drive.
; Вход: EAX = LBA, CX = число секторов, ES:BX = буфер (без перехода через 64 КиБ).
; Выход: CF = ошибка; регистры сохраняются.
edd_read:
  mov [dap_count], cx
  mov [dap_offset], bx
  mov [dap_segment], es
  mov [dap_lba], eax
  pushad
  push ds
  push es
  mov dl, [boot_drive]
  mov si, dap
  mov ah, 0x42
  stc
  int 0x13
  pop es
  pop ds
  popad
  ret

align 4, db 0
dap:
  db 0x10, 0
dap_count   dw 0
dap_offset  dw 0
dap_segment dw 0
dap_lba     dq 0                 ; старшие 32 бита всегда нулевые
