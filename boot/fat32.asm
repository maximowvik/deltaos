; Расширение VBR: загружает BOOT.BIN из FAT32 и остаётся в памяти, чтобы
; BOOT.BIN мог тем же кодом загрузить KERNEL.BIN.
BITS 16
%include "layout.inc"
ORG FAT32_EXT_ADDR

  jmp near start
  jmp near fat32_load_file       ; публичная точка входа FAT32_LOAD_FILE

start:
  mov [boot_drive], dl
  ; DS:SI всё ещё указывает на запись раздела; BPB остался по 0x7C00.
  call fat32_init
  jc .bad_volume
  mov si, boot_name
  mov dx, BOOT_ADDR >> 4
  mov ecx, KERNEL_ADDR - BOOT_ADDR
  call FAT32_LOAD_FILE
  jc .bad_file
  mov dl, [boot_drive]
  jmp 0:BOOT_ADDR

.bad_volume:
  mov si, volume_error
  jmp boot_error
.bad_file:
  mov si, file_error
  jmp boot_error

fat32_init:
  cmp word [BPB_ROOT_ENTRIES], 0 ; у FAT32 корень — цепочка кластеров
  jne .fail
  cmp word [BPB_FAT16_SIZE], 0
  jne .fail
  cmp word [BPB_VERSION], 0
  jne .fail

  movzx ecx, byte [BPB_CLUSTER_SIZE]
  test ecx, ecx
  jz .fail
  lea eax, [ecx - 1]
  test eax, ecx                 ; секторов на кластер: степень двойки
  jnz .fail
  mov [cluster_size], ecx

  mov eax, [si + 8]             ; начало раздела
  mov edx, [BPB_VOLUME_SIZE]
  cmp edx, [si + 12]
  ja .fail
  add eax, edx                  ; конец тома должен помещаться в 32-битный LBA
  jc .fail

  movzx ebx, word [BPB_RESERVED]
  movzx ecx, byte [BPB_FAT_COUNT]
  test ecx, ecx
  jz .fail
  mov eax, [BPB_FAT_SIZE]
  test eax, eax
  jz .fail
  mul ecx
  test edx, edx
  jnz .fail
  add eax, ebx                  ; первый сектор данных относительно начала раздела
  jc .fail
  mov ecx, [BPB_VOLUME_SIZE]
  sub ecx, eax
  jbe .fail
  add eax, [si + 8]
  mov [data_lba], eax

  mov eax, ecx
  xor edx, edx
  div dword [cluster_size]      ; число полных кластеров в области данных
  cmp eax, 65525
  jb .fail
  cmp eax, 0x0FFFFFEE          ; кластеры 0x0FFFFFF0 и выше зарезервированы
  ja .fail
  inc eax                     ; кластеры данных нумеруются с 2
  mov [last_cluster], eax
  shr eax, 7
  cmp eax, [BPB_FAT_SIZE]       ; в FAT должно хватать места для всех кластеров
  jae .fail

  mov eax, [si + 8]
  add eax, ebx
  movzx ecx, byte [BPB_FLAGS]
  test cl, 0x80                 ; если зеркалирование выключено, выбираем активную FAT
  jz .store_fat
  and ecx, 0x0F
  cmp cl, [BPB_FAT_COUNT]
  jae .fail
  imul ecx, [BPB_FAT_SIZE]
  add eax, ecx
.store_fat:
  mov [fat_lba], eax
  clc
  ret
.fail:
  stc
  ret

; DS=0, SI = адрес 11-байтного имени 8.3, DX = сегмент назначения,
; ECX = ёмкость буфера в байтах (кратна 512). CF=1 при любой ошибке.
; Файл ищется в каталоге /SYSTEM, а если там не найден — в /SYSTEM/BOOT.
fat32_load_file:
  cld
  mov [target_name_ptr], si
  mov [dest_segment], dx
  mov [file_limit], ecx

  mov eax, [BPB_ROOT_CLUSTER]
  and eax, 0x0FFFFFFF
  mov si, system_name
  call fat32_find_entry
  jc .fail
  test byte [di + 11], 0x10     ; SYSTEM должен быть каталогом
  jz .fail
  movzx eax, word [di + 20]
  shl eax, 16
  mov ax, [di + 26]
  and eax, 0x0FFFFFFF
  mov [system_cluster], eax

  mov si, [target_name_ptr]
  call fat32_find_entry
  jnc .found
  mov eax, [system_cluster]
  mov si, boot_dir_name
  call fat32_find_entry
  jc .fail
  test byte [di + 11], 0x10     ; BOOT должен быть каталогом
  jz .fail
  movzx eax, word [di + 20]
  shl eax, 16
  mov ax, [di + 26]
  and eax, 0x0FFFFFFF
  mov si, [target_name_ptr]
  call fat32_find_entry
  jc .fail
.found:
  test byte [di + 11], 0x10     ; искомый файл не должен быть каталогом
  jnz .fail

  mov eax, [di + 28]            ; размер файла в байтах
  test eax, eax
  jz .fail
  cmp eax, [file_limit]
  ja .fail
  add eax, SECTOR_SIZE - 1
  shr eax, 9
  mov [sectors_left], ax
  movzx eax, word [di + 20]     ; старшее слово номера первого кластера
  shl eax, 16
  mov ax, [di + 26]
  and eax, 0x0FFFFFFF

.file_cluster:
  mov [cluster], eax
  call cluster_lba
  jc .fail
  mov bp, [cluster_size]
.file_sector:
  mov es, [dest_segment]
  xor bx, bx
  mov cx, 1
  call edd_read
  jc .fail
  add word [dest_segment], SECTOR_SIZE / 16  ; не переполняем 16-битное смещение
  dec word [sectors_left]
  jz .last
  inc eax
  dec bp
  jnz .file_sector
  call fat_next
  jc .fail
  jmp .file_cluster

.last:
  call fat_next
  jc .fail
  cmp eax, 0x0FFFFFF8           ; повреждённая/циклическая цепочка — не успех
  jb .fail
  clc
  ret
.fail:
  stc
  ret

; EAX = первый кластер каталога, SI = адрес 11-байтного имени 8.3.
; CF=0: DI указывает на найденную запись каталога в FAT32_BUFFER.
; CF=1: не найдено или ошибка чтения/цепочки.
fat32_find_entry:
  cld
  mov [name_ptr], si
  mov [cluster], eax
  mov eax, [last_cluster]
  dec eax
  mov [root_left], eax          ; ограничение обхода повреждённой цепочки каталога
.find_cluster:
  mov eax, [cluster]
  call cluster_lba
  jc .fail
  mov bp, [cluster_size]
.find_sector:
  call read_buffer
  jc .fail
  mov di, FAT32_BUFFER
.scan_entry:
  cmp byte [di], 0              ; конец каталога
  je .fail
  cmp byte [di], 0xE5           ; удалённая запись
  je .next_entry
  test byte [di + 11], 0x0F     ; пропускаем LFN и метки тома
  jnz .next_entry
  push di
  mov si, [name_ptr]
  mov cx, 11
  repe cmpsb
  pop di
  je .found
.next_entry:
  add di, 32
  cmp di, FAT32_BUFFER + SECTOR_SIZE
  jb .scan_entry
  inc eax
  dec bp
  jnz .find_sector
  dec dword [root_left]
  jz .fail
  call fat_next
  jc .fail
  mov [cluster], eax
  jmp .find_cluster
.found:
  clc
  ret
.fail:
  stc
  ret

; EAX: номер кластера -> LBA его первого сектора (CF=1 для недопустимого номера).
cluster_lba:
  cmp eax, 2
  jb .fail
  cmp eax, [last_cluster]
  ja .fail
  sub eax, 2
  imul eax, [cluster_size]
  add eax, [data_lba]
  clc
  ret
.fail:
  stc
  ret

; Считывает FAT[cluster] и возвращает 28-битный номер следующего кластера в EAX.
fat_next:
  mov eax, [cluster]
  mov di, ax
  and di, 127
  shl di, 2
  shr eax, 7                   ; 128 четырёхбайтных записей на сектор
  add eax, [fat_lba]
  call read_buffer
  jc .done
  mov eax, [FAT32_BUFFER + di]
  and eax, 0x0FFFFFFF
.done:
  ret

read_buffer:
  xor bx, bx
  mov es, bx
  mov bx, FAT32_BUFFER
  mov cx, 1
  jmp edd_read

boot_drive   db 0
boot_name    db 'BOOT    BIN'
system_name  db 'SYSTEM     '
boot_dir_name db 'BOOT       '
volume_error db 'FAT32: invalid boot volume', 13, 10, 0
file_error   db 'FAT32: cannot load BOOT.BIN', 13, 10, 0

cluster_size dd 0
fat_lba      dd 0
data_lba     dd 0
last_cluster dd 0
cluster      dd 0
root_left    dd 0
file_limit   dd 0
name_ptr     dw 0
target_name_ptr dw 0
dest_segment dw 0
sectors_left dw 0
system_cluster dd 0

%include "disk.asm"
%include "print.asm"

times FAT32_EXT_SECTORS * SECTOR_SIZE - ($ - $$) db 0
