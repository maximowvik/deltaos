; boot/idt.asm — минимальная IDT для BIOS-загрузчиков (пункт 1.1.2 TODO).
;
; Включаемый файл: ожидает, что в загружающем его .asm уже включён
; boot/gdt.asm (CODE_SEG) или что селектор кода равен 0x08. Все 256
; векторов ведут в idt_hang_stub: в промежутке между переходом в
; protected mode и установкой полноценной IDT ядром (kernel/idt.c)
; любое исключение должно предсказуемо останавливать CPU с меткой
; '!' в debugcon, а не уходить в triple fault по пустому IDTR.
;
; IDT_ENTRIES можно переопределить ДО %include (ISO-образ ограничен
; одним CD-сектором в 2048 байт, туда влезает только IDT на 32 вектора
; исключений; прерывания при этом всё равно выключены через cli).
%ifndef IDT_ENTRIES
  %define IDT_ENTRIES 256
%endif

; Запись IDT (32-битный interrupt gate, 8 байт):
;   offset+0: dw handler & 0xFFFF
;   offset+2: dw CODE_SEG (0x08)
;   offset+4: db 0
;   offset+5: db 0x8E          ; present, ring 0, 32-bit interrupt gate
;   offset+6: dw handler >> 16

BITS 32
idt_hang_stub:
  mov dx, 0xE9
  mov al, '!'
  out dx, al
  cli
.hang:
  hlt
  jmp .hang
BITS 16

idt_boot:
  ; Старшая половина offset всегда 0: оба загрузчика лежат ниже 64 КиБ
  ; (BOOT.BIN на 0x8000, ISO-boot на 0x7C00), idt_hang_stub там же.
  %rep IDT_ENTRIES
    dw idt_hang_stub
    dw CODE_SEG
    db 0, 0x8E
    dw 0
  %endrep

idtr_boot:
  dw IDT_ENTRIES * 8 - 1
  dd idt_boot
