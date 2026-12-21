; Расширение exFAT-загрузчика DeltaOS (4 сектора по 512 байт, LBA 1..4).
; Загружает BOOT.BIN и KERNEL.BIN из /system (или /system/boot) на exFAT.
BITS 16
%include "layout.inc"
ORG FAT32_EXT_ADDR

  jmp near start
  jmp near exfat_load_file       ; публичная точка входа (как FAT32_LOAD_FILE)

start:
  mov [boot_drive], dl
  call exfat_init
  jc .bad_volume
  mov si, boot_name
  mov dx, BOOT_ADDR >> 4
  mov ecx, KERNEL_ADDR - BOOT_ADDR
  call exfat_load_file
  jc .bad_file
  mov dl, [boot_drive]
  jmp 0:BOOT_ADDR

.bad_volume:
  mov si, volume_error
  jmp boot_error
.bad_file:
  mov si, file_error
  jmp boot_error

; Инициализация параметров тома exFAT из boot sector в VBR_ADDR.
exfat_init:
  cmp byte [VBR_ADDR + 108], 9    ; BytesPerSectorShift == 9 (512)
  jne .fail
  movzx ecx, byte [VBR_ADDR + 109] ; SectorsPerClusterShift
  cmp cl, 7
  ja .fail
  mov [spc_shift], cl
  mov eax, 1
  shl eax, cl
  mov [cluster_size], eax
  mov eax, [VBR_ADDR + 80]        ; FatOffset
  add eax, [EXFAT_PART_LBA_ADDR]
  jc .fail
  mov [fat_lba], eax
  mov eax, [VBR_ADDR + 88]        ; ClusterHeapOffset
  add eax, [EXFAT_PART_LBA_ADDR]
  jc .fail
  mov [heap_lba], eax
  mov eax, [VBR_ADDR + 96]        ; FirstClusterOfRootDirectory
  mov [root_cluster], eax
  cmp eax, 2
  jb .fail
  clc
  ret
.fail:
  stc
  ret

; EAX = cluster -> EAX = LBA первого сектора кластера.
cluster_lba:
  cmp eax, 2
  jb .fail
  sub eax, 2
  imul eax, dword [cluster_size]
  add eax, [heap_lba]
  clc
  ret
.fail:
  stc
  ret

; EAX = cluster -> EAX = FAT[cluster] (32-bit).
fat_next:
  mov ebx, eax
  shl eax, 2
  mov edx, eax
  shr eax, 9
  and edx, 511
  add eax, [fat_lba]
  push dx
  call read_buffer_lba
  pop dx
  jc .fail
  movzx edx, dx
  mov eax, [FAT32_BUFFER + edx]
  clc
  ret
.fail:
  stc
  ret

; EAX = LBA -> прочитать сектор в FAT32_BUFFER.
read_buffer_lba:
  mov [cur_lba], eax
  xor ax, ax
  mov es, ax
  mov bx, FAT32_BUFFER
  mov cx, 1
  mov eax, [cur_lba]
  jmp edd_read

; Начало обхода каталога: EAX = первый кластер каталога.
dir_begin:
  call cluster_lba
  jc .fail
  mov [dir_sector_lba], eax
  mov eax, [cluster_size]
  mov [dir_secs_left], eax
  mov dword [dir_entry_off], 0
  mov eax, [dir_sector_lba]
  call read_buffer_lba
  ret
.fail:
  stc
  ret

; Следующая 32-байтная запись каталога -> DI; CF=1 конец/ошибка.
dir_next:
  cmp dword [dir_entry_off], 512
  jb .same_sector
  mov eax, [dir_secs_left]
  dec eax
  mov [dir_secs_left], eax
  jz .end
  inc dword [dir_sector_lba]
  mov dword [dir_entry_off], 0
  mov eax, [dir_sector_lba]
  call read_buffer_lba
  jc .end
.same_sector:
  mov eax, [dir_entry_off]
  mov di, ax
  add di, FAT32_BUFFER
  add dword [dir_entry_off], 32
  clc
  ret
.end:
  stc
  ret

; Пропустить ECX записей каталога (CF=1 при ошибке).
skip_entries:
  test ecx, ecx
  jz .done
.loop:
  call dir_next
  jc .done
  dec ecx
  jnz .loop
.done:
  ret

; EAX = cluster каталога, SI = имя ASCII (NUL-терминированное).
; CF=0: found_cluster/found_size/found_attr/found_nofat заполнены.
exfat_find:
  mov [name_target], si
  xor ecx, ecx
  mov bx, si
.len:
  cmp byte [bx], 0
  je .len_done
  inc ecx
  inc bx
  jmp .len
.len_done:
  mov [target_len], cx
  call dir_begin
  jc .fail

.entry_loop:
  call dir_next
  jc .fail
  mov al, [di]
  test al, al
  jz .fail
  cmp al, 0x85
  jne .entry_loop

  ; File Directory Entry (0x85)
  movzx ecx, byte [di + 1]       ; SecondaryCount
  test ecx, ecx
  jz .entry_loop
  mov [sec_left], ecx
  mov ax, [di + 4]
  mov [cur_attr], ax

  call dir_next
  jc .fail
  dec dword [sec_left]
  cmp byte [di], 0xC0
  jne .skip_rest
  mov al, [di + 1]
  mov [cur_flags], al
  movzx eax, byte [di + 3]       ; NameLength (UTF-16 chars)
  mov [cur_namelen], ax
  mov eax, [di + 20]
  mov [cur_cluster], eax
  mov eax, [di + 24]
  mov [cur_size], eax

  mov ax, [cur_namelen]
  cmp ax, [target_len]
  jne .skip_rest
  mov word [name_index], 0

.name_loop:
  cmp dword [sec_left], 0
  je .entry_loop
  call dir_next
  jc .fail
  dec dword [sec_left]
  cmp byte [di], 0xC1
  jne .skip_rest
  mov cx, 15
  mov bx, 2                       ; offset UTF-16 char in entry
.char_loop:
  mov ax, [name_index]
  cmp ax, [target_len]
  jae .name_done
  mov dx, [di + bx]
  test dh, dh
  jnz .name_mismatch
  mov al, dl
  cmp al, 'a'
  jb .no_upper1
  cmp al, 'z'
  ja .no_upper1
  sub al, 32
.no_upper1:
  push di
  mov di, [name_target]
  add di, [name_index]
  mov dl, [di]
  pop di
  cmp dl, 'a'
  jb .no_upper2
  cmp dl, 'z'
  ja .no_upper2
  sub dl, 32
.no_upper2:
  cmp al, dl
  jne .name_mismatch
  inc word [name_index]
  add bx, 2
  dec cx
  jnz .char_loop
  jmp .name_loop

.name_done:
  mov eax, [cur_cluster]
  mov [found_cluster], eax
  mov eax, [cur_size]
  mov [found_size], eax
  mov ax, [cur_attr]
  mov [found_attr], ax
  mov al, [cur_flags]
  shr al, 1
  and al, 1
  mov [found_nofat], al
  clc
  ret

.name_mismatch:
.skip_rest:
  mov ecx, [sec_left]
  call skip_entries
  jmp .entry_loop
.fail:
  stc
  ret

; Загрузка файла: SI = имя, DX = сегмент назначения, ECX = ёмкость.
exfat_load_file:
  mov [file_limit], ecx
  mov [saved_name], si
  push dx
  ; Сначала ищем SYSTEM в корне.
  mov eax, [root_cluster]
  mov si, system_name
  call exfat_find
  pop dx
  jc .fail
  test word [found_attr], 0x10
  jz .fail
  mov eax, [found_cluster]
  mov [system_cluster], eax

  ; Ищем целевой файл в /SYSTEM.
  push dx
  mov si, [saved_name]
  call exfat_find
  pop dx
  jnc .load_it

  ; Не найден — ищем /SYSTEM/BOOT/<name>.
  mov eax, [system_cluster]
  mov si, boot_dir_name
  push dx
  call exfat_find
  pop dx
  jc .fail
  test word [found_attr], 0x10
  jz .fail
  mov eax, [found_cluster]
  push dx
  mov si, [saved_name]
  call exfat_find
  pop dx
  jc .fail

.load_it:
  test word [found_attr], 0x10
  jnz .fail
  mov eax, [found_size]
  test eax, eax
  jz .fail
  cmp eax, [file_limit]
  ja .fail
  add eax, 511
  shr eax, 9
  mov [sectors_left], eax
  mov eax, [found_cluster]
  mov [file_cluster], eax
  mov al, [found_nofat]
  mov [file_nofat], al
  mov [dest_segment], dx

.cluster_loop:
  mov eax, [file_cluster]
  call cluster_lba
  jc .fail
  mov [cur_lba], eax
  mov eax, [cluster_size]
  mov [sector_budget], eax

.sector_loop:
  mov eax, [cur_lba]
  mov es, [dest_segment]
  xor bx, bx
  mov cx, 1
  call edd_read
  jc .fail
  add word [dest_segment], 32
  inc dword [cur_lba]
  dec dword [sectors_left]
  jz .done
  dec dword [sector_budget]
  jnz .sector_loop
  cmp byte [file_nofat], 0
  je .via_fat
  inc dword [file_cluster]
  jmp .cluster_loop
.via_fat:
  mov eax, [file_cluster]
  call fat_next
  jc .fail
  cmp eax, 2
  jb .fail
  cmp eax, 0xFFFFFFF8
  jae .fail
  mov [file_cluster], eax
  jmp .cluster_loop
.done:
  xor ax, ax
  mov es, ax
  clc
  ret
.fail:
  stc
  ret

boot_name      db 'BOOT.BIN', 0
system_name    db 'SYSTEM', 0
boot_dir_name  db 'BOOT', 0
volume_error   db 'exFAT: invalid boot volume', 13, 10, 0
file_error     db 'exFAT: cannot load BOOT.BIN', 13, 10, 0

boot_drive       db 0
spc_shift        db 0
cluster_size     dd 0
fat_lba          dd 0
heap_lba         dd 0
root_cluster     dd 0
cur_lba          dd 0
dir_sector_lba   dd 0
dir_secs_left    dd 0
dir_entry_off    dd 0
name_target      dw 0
target_len       dw 0
sec_left         dd 0
cur_attr         dw 0
cur_flags        db 0
cur_namelen      dw 0
cur_cluster      dd 0
cur_size         dd 0
name_index       dw 0
found_cluster    dd 0
found_size       dd 0
found_attr       dw 0
found_nofat      db 0
system_cluster   dd 0
file_limit       dd 0
file_cluster     dd 0
file_nofat       db 0
dest_segment     dw 0
sectors_left     dd 0
sector_budget    dd 0
saved_name       dw 0

%include "disk.asm"
%include "print.asm"

times FAT32_EXT_SECTORS * SECTOR_SIZE - ($ - $$) db 0
