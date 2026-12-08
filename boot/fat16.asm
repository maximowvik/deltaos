; boot/fat16.asm — загрузчик KERNEL.BIN из FAT16 раздела
; Запускается в реальном режиме (16-бит) из bootloader.
; Находит первый FAT16 раздел в MBR, читает BPB, root directory,
; ищет файл KERNEL.BIN (8.3 имя "KERNEL  BIN"), загружает его по 0x10000.
; Использует BIOS int 0x13 для чтения секторов.

%define KERNEL_LOAD_SEG 0x1000
%define KERNEL_LOAD_OFF 0x0000
%define KERNEL_LOAD_ADDR 0x10000

; Структура записи раздела MBR (16 байт)
%define PART_STATUS      0
%define PART_CHS_START   1
%define PART_TYPE        4
%define PART_CHS_END     5
%define PART_LBA_START   8
%define PART_LBA_SIZE    12

; FAT16 типы разделов
%define PART_FAT16_1     0x04   ; FAT16 <32M
%define PART_FAT16_2     0x06   ; FAT16 >=32M
%define PART_FAT16_3     0x0E   ; FAT16 LBA

; BPB offsets (в загрузочном секторе FAT16)
%define BPB_BYTES_PER_SECTOR     11
%define BPB_SECTORS_PER_CLUSTER  13
%define BPB_RESERVED_SECTORS     14
%define BPB_NUM_FATS             16
%define BPB_ROOT_ENTRIES         17
%define BPB_TOTAL_SECTORS_16     19
%define BPB_MEDIA                21
%define BPB_SECTORS_PER_FAT      22
%define BPB_SECTORS_PER_TRACK    24
%define BPB_NUM_HEADS            26
%define BPB_HIDDEN_SECTORS       28
%define BPB_TOTAL_SECTORS_32     32
%define BPB_DRIVE_NUMBER         36
%define BPB_BOOT_SIGNATURE       38
%define BPB_VOLUME_ID            39
%define BPB_VOLUME_LABEL         43
%define BPB_FS_TYPE              54

; FAT16 directory entry offsets (32 байта)
%define DIR_NAME       0
%define DIR_ATTR       11
%define DIR_NTRES      12
%define DIR_CRT_TIME   14
%define DIR_CRT_DATE   16
%define DIR_LST_ACC    18
%define DIR_FST_CLUS_HI 20
%define DIR_WRT_TIME   22
%define DIR_WRT_DATE   24
%define DIR_FST_CLUS_LO 26
%define DIR_FILE_SIZE  28

%define ATTR_READ_ONLY 0x01
%define ATTR_HIDDEN    0x02
%define ATTR_SYSTEM    0x04
%define ATTR_VOLUME    0x08
%define ATTR_DIRECTORY 0x10
%define ATTR_ARCHIVE   0x20
%define ATTR_LONG_NAME (ATTR_READ_ONLY|ATTR_HIDDEN|ATTR_SYSTEM|ATTR_VOLUME)

; Буфер для чтения одного сектора (512 байт)
%define SECTOR_BUF_SEG 0x2000
%define SECTOR_BUF_OFF 0x0000

; Рабочие переменные (в памяти, ниже 0x7C00)
part_lba_start   dw 0
part_lba_size    dw 0
bytes_per_sector dw 0
sectors_per_clust db 0
reserved_sectors dw 0
num_fats         db 0
root_entries     dw 0
sectors_per_fat  dw 0
fat_start_lba    dw 0
root_start_lba   dw 0
data_start_lba   dw 0
kernel_size      dd 0
kernel_first_clus dw 0
kernel_cur_clus  dw 0
dest_seg         dw 0
dest_off         dw 0
current_lba      dw 0

; ---------------------------------------------------------------------------
; boot_drive определяется в data.asm (ниже MBR)
; ---------------------------------------------------------------------------

; ---------------------------------------------------------------------------
; read_disk — основная точка входа, вызывается из bootloader
; На входе: DS=0, ES=0
; На выходе: ядро загружено в 0x10000, CF=0 если OK
; ---------------------------------------------------------------------------
read_disk:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push ds
    push es
    
    ; Настроим сегменты
    xor ax, ax
    mov ds, ax
    mov es, ax
    
    ; DEBUG: read_disk started
    mov al, 'R'
    out 0xE9, al
    
    ; 1. Прочитаем MBR (сектор 0) и найдём FAT16 раздел
    call find_fat16_partition
    jc .error
    ; DEBUG: partition found - emit 'A'
    mov al, 'A'
    out 0xE9, al
    
    ; 2. Прочитаем загрузочный сектор FAT16 (BPB)
    call read_fat16_boot_sector
    jc .error
    ; DEBUG: BPB read - emit 'B'
    mov al, 'B'
    out 0xE9, al
    
    ; 3. Вычислим параметры FAT16
    call calc_fat16_params
    
    ; 4. Найдём KERNEL.BIN в root directory
    call find_kernel_in_root
    jc .error
    ; DEBUG: kernel found - emit 'K'
    mov al, 'K'
    out 0xE9, al
    
    ; 5. Загрузим файл по цепочке кластеров
    call load_kernel_clusters
    jc .error
    ; DEBUG: kernel loaded - emit 'L'
    mov al, 'L'
    out 0xE9, al
    
    ; Успех
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret

.error:
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; find_fat16_partition — ищет первый FAT16 раздел в MBR
; На выходе: part_lba_start, part_lba_size заполнены, CF=0 если найден
; ---------------------------------------------------------------------------
find_fat16_partition:
    push ax
    push bx
    push cx
    push si
    push di
    
    ; Читаем MBR (сектор 0) в буфер
    mov ax, SECTOR_BUF_SEG
    mov es, ax
    mov bx, SECTOR_BUF_OFF
    mov ah, 0x02
    mov al, 1
    mov ch, 0
    mov dh, 0
    mov cl, 1
    mov dl, [boot_drive]
    int 0x13
    jc .fail
    
    ; Ищем среди 4 записей раздела
    mov si, 0x1BE           ; начало таблицы разделов в MBR
    mov cx, 4
.find_loop:
    ; Проверяем тип раздела
    mov al, [es:si + PART_TYPE]
    cmp al, PART_FAT16_1
    je .found
    cmp al, PART_FAT16_2
    je .found
    cmp al, PART_FAT16_3
    je .found
    
.next:
    add si, 16
    loop .find_loop
    jmp .fail
    
.found:
    ; Сохраняем LBA start (4 байта) и size (4 байта)
    mov ax, [es:si + PART_LBA_START]
    mov [part_lba_start], ax
    mov ax, [es:si + PART_LBA_START + 2]
    mov [part_lba_start + 2], ax
    mov ax, [es:si + PART_LBA_SIZE]
    mov [part_lba_size], ax
    mov ax, [es:si + PART_LBA_SIZE + 2]
    mov [part_lba_size + 2], ax
    
    pop di
    pop si
    pop cx
    pop bx
    pop ax
    clc
    ret
    
.fail:
    pop di
    pop si
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; read_fat16_boot_sector — читает первый сектор FAT16 раздела (BPB)
; ---------------------------------------------------------------------------
read_fat16_boot_sector:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    
    ; Читаем сектор в part_lba_start (BPB)
    mov ax, [part_lba_start]
    mov [current_lba], ax
    mov ax, [part_lba_start + 2]
    mov [current_lba + 2], ax
    
    mov ax, SECTOR_BUF_SEG
    mov es, ax
    mov bx, SECTOR_BUF_OFF
    
    call read_sector_lba
    jc .fail
    ; DEBUG: BPB sector read OK - emit 'B'
    mov al, 'B'
    out 0xE9, al
    
    ; Извлекаем BPB параметры
    mov ax, [es:SECTOR_BUF_OFF + BPB_BYTES_PER_SECTOR]
    mov [bytes_per_sector], ax
    
    mov al, [es:SECTOR_BUF_OFF + BPB_SECTORS_PER_CLUSTER]
    mov [sectors_per_clust], al
    
    mov ax, [es:SECTOR_BUF_OFF + BPB_RESERVED_SECTORS]
    mov [reserved_sectors], ax
    
    mov al, [es:SECTOR_BUF_OFF + BPB_NUM_FATS]
    mov [num_fats], al
    
    mov ax, [es:SECTOR_BUF_OFF + BPB_ROOT_ENTRIES]
    mov [root_entries], ax
    
    mov ax, [es:SECTOR_BUF_OFF + BPB_SECTORS_PER_FAT]
    mov [sectors_per_fat], ax
    
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret
    
.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; calc_fat16_params — вычисляет начальные LBA для FAT, root dir, data
; ---------------------------------------------------------------------------
calc_fat16_params:
    push ax
    push bx
    push cx
    push dx

    ; FAT start = part_start + reserved_sectors
    mov ax, [part_lba_start]
    add ax, [reserved_sectors]
    mov [fat_start_lba], ax
    mov ax, [part_lba_start + 2]
    adc ax, 0
    mov [fat_start_lba + 2], ax

    ; Root dir start = fat_start_lba + num_fats * sectors_per_fat
    mov ax, [fat_start_lba]
    xor cx, cx
    mov cl, [num_fats]
    mul cx
    add ax, [sectors_per_fat]
    adc dx, 0
    mov [root_start_lba], ax
    mov [root_start_lba + 2], dx

    ; Data start = Root start + root_dir_sectors
    ; root_dir_sectors = (root_entries * 32 + bytes_per_sector - 1) / bytes_per_sector
    mov ax, [root_entries]
    mov bx, 32
    mul bx
    add ax, [bytes_per_sector]
    dec ax
    div word [bytes_per_sector]  ; AX = root_dir_sectors
    add ax, [root_start_lba]
    adc dx, [root_start_lba + 2]
    mov [data_start_lba], ax
    mov [data_start_lba + 2], dx

    pop dx
    pop cx
    pop bx
    pop ax
    ret


; ---------------------------------------------------------------------------
; find_kernel_in_root — сканирует root directory на предмет KERNEL.BIN
; Имя в 8.3 формате: "KERNEL  BIN" (8+3, дополнено пробелами)
; ---------------------------------------------------------------------------
find_kernel_in_root:
    ; DEBUG: find_kernel_in_root called
    mov al, 'K'
    out 0xE9, al
    push ax
    push bx
    push cx
    push dx
    push si
    push di

    ; DEBUG: root_start_lba low byte
    mov al, [root_start_lba]
    out 0xE9, al
    ; DEBUG: root_start_lba high byte
    mov al, [root_start_lba + 2]
    out 0xE9, al
    ; DEBUG: root_dir_sectors
    mov al, [root_dir_sectors]
    out 0xE9, al

    ; current_lba = root_start_lba
    mov ax, [root_start_lba]
    mov [current_lba], ax
    mov ax, [root_start_lba + 2]
    mov [current_lba + 2], ax

    ; root_dir_sectors = (root_entries*32 + bps - 1) / bps
    mov ax, [root_entries]
    mov bx, 32
    mul bx
    add ax, [bytes_per_sector]
    adc dx, 0
    dec ax
    div word [bytes_per_sector]
    mov [root_dir_sectors], ax

.read_sector_loop:
    ; Читаем очередной сектор root directory в SECTOR_BUF
    mov ax, SECTOR_BUF_SEG
    mov es, ax
    mov bx, SECTOR_BUF_OFF
    call read_sector_lba
    jc .fail

    .find_sector_loop:
    ; DEBUG: read_sector_lba result
    ; (we'll see if jc .fail happens)
    mov al, 'R'  ; DEBUG: read_sector_lba called
    out 0xE9, al

    ; Читаем очередной сектор root directory в SECTOR_BUF
    mov ax, SECTOR_BUF_SEG
    mov es, ax
    mov bx, SECTOR_BUF_OFF
    call read_sector_lba
    jc .fail

    ; 16 записей в секторе (512/32)
    xor si, si
    mov cx, 16
.scan_loop:
    mov al, [es:SECTOR_BUF_OFF + si + DIR_NAME]
    cmp al, 0x00          ; конец каталога
    je .fail
    cmp al, 0xE5          ; удалённая запись
    je .next_entry
    mov al, [es:SECTOR_BUF_OFF + si + DIR_ATTR]
    cmp al, ATTR_LONG_NAME
    je .next_entry
    test al, ATTR_VOLUME
    jnz .next_entry

    ; Сравниваем 11 байт имени: [es:SECTOR_BUF+si] с kernel_name
    push cx
    push si
    mov bx, si
    mov di, kernel_name
    mov cx, 11
.cmp_loop:
    mov al, [es:SECTOR_BUF_OFF + bx]
    cmp al, [di]
    jne .cmp_mismatch
    inc bx
    inc di
    loop .cmp_loop
    ; полное совпадение
    pop si
    pop cx
    jmp .found_kernel

.cmp_mismatch:
    pop si
    pop cx

.next_entry:
    add si, 32
    loop .scan_loop

    ; Следующий сектор корневого каталога
    inc word [current_lba]
    adc word [current_lba + 2], 0
    dec word [root_dir_sectors]
    jnz .read_sector_loop
    jmp .fail

.found_kernel:
    mov ax, [es:SECTOR_BUF_OFF + si + DIR_FST_CLUS_LO]
    mov [kernel_first_clus], ax
    mov [kernel_cur_clus], ax
    mov ax, [es:SECTOR_BUF_OFF + si + DIR_FILE_SIZE]
    mov [kernel_size], ax
    mov ax, [es:SECTOR_BUF_OFF + si + DIR_FILE_SIZE + 2]
    mov [kernel_size + 2], ax
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret

.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; load_kernel_clusters — загружает файл по цепочке кластеров FAT16
; ---------------------------------------------------------------------------
load_kernel_clusters:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    
    ; Настройка назначения: 0x1000:0x0000 = 0x10000
    mov ax, KERNEL_LOAD_SEG
    mov [dest_seg], ax
    mov [dest_off], 0
    
    mov ax, [kernel_first_clus]
    mov [kernel_cur_clus], ax
    
.load_loop:
    ; Вычисляем LBA кластера: data_start + (cluster - 2) * sectors_per_cluster
    mov ax, [kernel_cur_clus]
    sub ax, 2
    jl .done
    
    mov bl, [sectors_per_clust]
    xor bh, bh
    mul bx              ; AX = (cluster-2) * sectors_per_cluster
    add ax, [data_start_lba]
    adc dx, [data_start_lba + 2]
    mov [current_lba], ax
    mov [current_lba + 2], dx
    
    ; Читаем sectors_per_cluster секторов
    mov cx, 0
    mov cl, [sectors_per_clust]
.read_cluster_sectors:
    push cx
    mov ax, [dest_seg]
    mov es, ax
    mov bx, [dest_off]
    call read_sector_lba
    jc .fail_pop
    
    add word [dest_off], 512
    adc word [dest_seg], 0
    inc word [current_lba]
    adc word [current_lba + 2], 0
    pop cx
    loop .read_cluster_sectors
    
    ; Получаем следующий кластер из FAT
    call get_next_cluster
    jc .fail_pop
    jmp .load_loop
    
.done:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret
    
.fail_pop:
    pop cx
.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; get_next_cluster — читает FAT entry для текущего кластера
; kernel_cur_clus содержит текущий номер кластера
; Возвращает: kernel_cur_clus обновлён, CF=0 если есть следующий, CF=1 если конец цепочки (>=0xFFF8)
; ---------------------------------------------------------------------------
get_next_cluster:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    
    ; FAT entry offset = kernel_cur_clus * 2 байта
    mov ax, [kernel_cur_clus]
    shl ax, 1           ; *2
    mov bx, ax          ; BX = offset в FAT
    
    ; FAT sector = fat_start_lba + (BX / bytes_per_sector)
    mov ax, [fat_start_lba]
    mov dx, [fat_start_lba + 2]
    mov cx, [bytes_per_sector]
    div cx              ; AX = sector offset, DX = byte offset within sector
    add ax, [fat_start_lba]
    adc dx, [fat_start_lba + 2]
    mov [current_lba], ax
    mov [current_lba + 2], dx
    
    ; Читаем этот сектор FAT
    mov ax, SECTOR_BUF_SEG
    mov es, ax
    mov bx, SECTOR_BUF_OFF
    call read_sector_lba
    jc .fail_pop
    
    ; Чтение 16-битного значения по смещению DX
    mov si, dx
    mov ax, [es:SECTOR_BUF_OFF + si]
    mov [kernel_cur_clus], ax
    
    ; Проверка на конец цепочки (>= 0xFFF8)
    cmp ax, 0xFFF8
    jae .end_of_chain
    
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret
    
.end_of_chain:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret
    
.fail_pop:
    pop cx
.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; read_sector_lba — читает один сектор по LBA в ES:BX
; current_lba (dword) содержит LBA
; Использует int 0x13 AH=0x42 (LBA extensions) если поддерживается,
; иначе CHS fallback.
; ---------------------------------------------------------------------------
read_sector_lba:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    
    ; Сохраняем параметры буфера
    mov si, bx        ; сохраняем offset
    mov di, es        ; сохраняем segment
    
    ; Проверяем поддержку LBA (int 0x13 AH=0x41)
    mov ah, 0x41
    mov bx, 0x55AA
    mov dl, [boot_drive]
    int 0x13
    jc .lba_not_supported
    
    cmp bx, 0x55AA
    jne .lba_not_supported
    
    ; LBA поддерживается, используем Disk Address Packet
    mov ah, 0x42
    mov dl, [boot_drive]
    mov bx, disk_packet
    
    mov word [bx + 0], 0x10    ; size = 16
    mov word [bx + 1], 0        ; reserved
    mov word [bx + 2], 1        ; sectors = 1
    mov word [bx + 4], si       ; buffer offset
    mov word [bx + 6], di       ; buffer segment
    mov eax, [current_lba]      ; LBA low
    mov dword [bx + 8], eax     ; LBA low
    mov dword [bx + 12], 0      ; LBA high = 0
    
    int 0x13
    jc .fail
    
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret

.lba_not_supported:
    ; CHS fallback для флопи: heads=2, sectors_per_track=18
    ; LBA = cyl * (heads*sectors_per_track) + head * sectors_per_track + (sector-1)
    ; sector(1-based) = (LBA % (heads*sectors_per_track)) / sectors_per_track + 1
    ; head = (LBA / sectors_per_track) % heads
    ; cyl = LBA / (heads*sectors_per_track)
    
    ; Задаём CHS из текущего LBA
    mov ax, [current_lba]      ; LBA
    ; sector (1-based) = LBA % (2*18) / 18 + 1
    xor dx, dx
    mov bx, 36                ; heads * sectors_per_track
    div bx                    ; AX = LBA / 36, DX = LBA % 36
    mov cx, dx                ; CX = LBA % 36
    ; sector = (LBA % 36) / 18 + 1
    mov bx, cx
    div word 18                ; AX = quotient, BX = remainder... (упрощение ниже)
    ; Проще: sector = ((LBA % 36) / 18) + 1
    mov ax, cx
    xor dx, dx
    mov bx, 18
    div bx                    ; AX = (LBA%36)/18, DX = rem
    inc ax                    ; sector = AX + 1
    mov cl, al                ; cl = sector
    
    ; head = (LBA / 18) % 2
    mov ax, [current_lba]
    xor dx, dx
    mov bx, 18
    div bx                    ; AX = LBA / 18, DX = rem
    mov al, ah                ; al = head
    mov dh, al
    
    ; cyl = LBA / 36
    mov ax, [current_lba]
    xor dx, dx
    mov bx, 36
    div bx                    ; AX = LBA / 36
    mov ch, al                ; ch = cyl
    
    ; int 0x13 AH=0x02, AL=1 сектор
    mov ah, 0x02
    mov al, 1
    int 0x13
    jc .fail_chs
    
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret

.fail_chs:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret.ok:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    clc
    ret


.fail:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    stc
    ret

; ---------------------------------------------------------------------------
; Константы и данные
; ---------------------------------------------------------------------------
kernel_name: db 'KERNEL  BIN'  ; 8.3 имя: "KERNEL" + "BIN" (пробелы)

chs_sectors_per_track: dd 18
chs_heads: dd 2

disk_packet:
    db 0x10, 0x00, 0x00, 0x00   ; size(16), reserved, sectors=1
    dw 0x0000, 0x0000           ; offset, segment (заполняем динамически)
    dd 0x00000000, 0x00000000   ; LBA (64-bit, используем 32-bit)