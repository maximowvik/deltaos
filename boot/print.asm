; Строка с нулём на конце в DS:SI, вывод в VGA и QEMU debugcon.
print_info:
  cld
.next:
  lodsb
  test al, al
  jz .done
  out 0xE9, al
  push si
  push ds
  mov ah, 0x0E
  mov bx, 0x0007
  int 0x10
  pop ds
  pop si
  jmp .next
.done:
  ret

boot_error:
  call print_info
  cli
.halt:
  hlt
  jmp .halt
