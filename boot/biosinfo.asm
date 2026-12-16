; boot/biosinfo.asm — legacy BIOS: заполнение boot_info (паритет с UEFI).
; Включаемый файл. Предполагает DS=ES=0; boot_info обнулён set_vbe_mode
; (boot/vbe.asm задаёт BOOTINFO_ADDR). Вызывать ПОСЛЕ set_vbe_mode,
; ДО перехода в PM: int 15h работает только в реальном режиме.
; Заполняет: num_cpu(=1), ebda_base, total_memory (E820, байты),
; kernel_mem_start/end, rsdp_addr, tables_phys.
; Метки в debugcon: 'M' — E820 дал память, 'A' — RSDP найден.

detect_bios_info:
  cld
  mov dword [BOOTINFO_ADDR + 16], 1            ; num_cpu
  mov dword [BOOTINFO_ADDR + 52], KERNEL_ADDR  ; kernel_mem_start
  mov dword [BOOTINFO_ADDR + 56], KERNEL_LIMIT ; kernel_mem_end

  movzx eax, word [0x040E]                     ; EBDA segment
  mov [ebda_seg], ax
  mov ebx, eax
  shl eax, 4
  mov [BOOTINFO_ADDR + 20], eax                ; ebda_base (физический)

  ; --- total_memory: E820 (int 15h AX=E820), сумма usable (type=1) ---
  xor ebx, ebx                                 ; continuation = 0
  mov dword [total_lo], 0
  mov dword [total_hi], 0
  mov byte [e820_iter], 0
.e820_loop:
  inc byte [e820_iter]
  cmp byte [e820_iter], 128                    ; защита от битого BIOS
  ja .e820_done
  push ds
  mov eax, 0xE820
  mov ecx, 20
  mov edx, 0x534D4150                          ; 'SMAP'
  mov edi, e820_buf
  int 0x15
  pop ds
  jc .e820_done
  cmp eax, 0x534D4150
  jne .e820_done
  cmp ecx, 20
  jb .e820_next
  call store_e820_entry                        ; карта памяти -> MEMMAP_ADDR
  cmp dword [e820_buf + 16], 1                 ; type==1 usable RAM
  jne .e820_next
  mov eax, [e820_buf + 8]                      ; += length low32
  add [total_lo], eax
  mov eax, [e820_buf + 12]                     ; += length high32 + carry
  adc [total_hi], eax
.e820_next:
  test ebx, ebx
  jnz .e820_loop
.e820_done:
  mov eax, [total_lo]
  mov [BOOTINFO_ADDR + 44], eax                ; total_memory low32
  mov eax, [total_hi]
  mov [BOOTINFO_ADDR + 92], eax                ; total_memory_hi
  ; memmap-поля boot_info (TODO 1.2.1): карта по MEMMAP_ADDR, офсеты 76/80/84
  mov dword [BOOTINFO_ADDR + 76], MEMMAP_ADDR
  movzx eax, byte [memmap_count_b]
  mov [BOOTINFO_ADDR + 80], eax
  mov dword [BOOTINFO_ADDR + 84], 1            ; MEMMAP_VERSION
  mov eax, [total_lo]
  or eax, [total_hi]
  jz .no_m
  mov al, 'M'
  out 0xE9, al
.no_m:

  ; --- RSDP: EBDA (1 КБ), затем 0xE0000..0xFFFFF ---
  mov dword [rsdp_found], 0
  mov ax, [ebda_seg]
  mov cx, 64                                   ; 64 шага по 16 байт
  call scan_rsdp
  jc .rsdp_done
  mov ax, 0xE000
  mov cx, 0x1000
  call scan_rsdp
  jc .rsdp_done
  mov ax, 0xF000
  mov cx, 0x1000
  call scan_rsdp
.rsdp_done:
  cmp dword [rsdp_found], 0
  je .done
  mov al, 'A'
  out 0xE9, al
  mov eax, [rsdp_found]
  mov [BOOTINFO_ADDR + 64], eax                ; rsdp_addr
  mov ecx, eax
  and ecx, 0xF                                 ; смещение внутри сегмента
  shr eax, 4
  mov ds, ax                                   ; DS = сегмент RSDP (phys < 1MiB)
  mov di, cx
  movzx bx, byte [di + 15]                     ; revision
  cmp bx, 2
  jb .rev1
  mov eax, [di + 24]                           ; XSDT low32
  jmp .store_tables
.rev1:
  mov eax, [di + 16]                           ; RSDT
.store_tables:
  xor bx, bx
  mov ds, bx                                   ; DS=0 обратно
  mov [BOOTINFO_ADDR + 60], eax                ; tables_phys
.done:
  ret

; scan_rsdp: AX=сегмент, CX=шагов по 16 байт от смещения 0.
; CF=1 и [rsdp_found]=физич. адрес при валидной RSDP (checksum первых
; 20 байт == 0). На выходе DS=0. Портит AX BX CX DX SI DI.
scan_rsdp:
  mov ds, ax
  xor di, di
.scan:
  cmp dword [di], 'RSD '
  jne .next
  cmp dword [di + 4], 'PTR '
  jne .next
  mov bx, di                                   ; [di+si] в 16-бит недопустим
  xor al, al
  xor si, si
.cksum:
  add al, [bx + si]
  inc si
  cmp si, 20
  jb .cksum
  test al, al
  jnz .next
  mov ax, ds
  movzx eax, ax
  shl eax, 4
  movzx edi, di                                ; старшие биты edi от xor di не чистились
  add eax, edi
  xor bx, bx
  mov ds, bx
  mov [rsdp_found], eax
  stc
  ret
.next:
  add di, 16
  loop .scan
  xor ax, ax
  mov ds, ax
  clc
  ret

; store_e820_entry: копирует нормализованную запись
; (base64,len64,type32,reserved32 = 24 байта) из e820_buf в таблицу
; mem_region_t по MEMMAP_ADDR (ES=0x0600) для физического аллокатора
; ядра. Сохраняет все записи, включая память выше 4 GiB, до 128 записей.
; Портит AX/DI, сохраняет BX/EBP/ES/DS.
store_e820_entry:
  cmp byte [memmap_count_b], 128
  jae .ret
  push es
  mov ax, MEMMAP_ADDR >> 4
  mov es, ax
  movzx edi, byte [memmap_count_b]
  imul edi, edi, 24                            ; sizeof(mem_region_t)
  mov eax, [e820_buf]                          ; base low32
  mov [es:di], eax
  mov eax, [e820_buf + 4]                      ; base high32
  mov [es:di + 4], eax
  mov eax, [e820_buf + 8]                      ; length low32
  mov [es:di + 8], eax
  mov eax, [e820_buf + 12]                     ; length high32
  mov [es:di + 12], eax
  mov eax, [e820_buf + 16]                     ; type (1 = usable, иначе резерв)
  mov [es:di + 16], eax
  mov dword [es:di + 20], 0                    ; reserved
  pop es
  inc byte [memmap_count_b]
.ret:
  ret

e820_buf:    times 20 db 0
rsdp_found:  dd 0
ebda_seg:    dw 0
e820_iter:   db 0
memmap_count_b: db 0
total_lo:    dd 0
total_hi:    dd 0
