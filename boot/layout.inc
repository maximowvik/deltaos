; Физические адреса ранней загрузки (real mode, сегменты кода/данных = 0).
MBR_ADDR        equ 0x0600        ; MBR переносится сюда перед чтением VBR
FAT32_EXT_ADDR  equ 0x2000        ; резидентный драйвер exFAT (историческое имя)
EXFAT_EXT_LBA   equ 1             ; абсолютный LBA расширения exFAT (вне раздела)
EXFAT_PART_LBA_ADDR equ 0x7E00    ; начало раздела, передаётся VBR -> расширению
FAT32_LOAD_FILE equ FAT32_EXT_ADDR + 3  ; точка входа после первого near jmp
FAT32_BUFFER    equ 0x4000        ; буфер одного сектора
BOOT_STACK      equ 0x7000        ; растёт вниз, выше boot_info и VBE буферов
VBR_ADDR        equ 0x7C00        ; BPB остаётся доступен после загрузки VBR
BOOT_ADDR       equ 0x8000        ; BOOT.BIN
KERNEL_ADDR     equ 0x10000       ; KERNEL.BIN (см. kernel/kernel.ld)
KERNEL_LIMIT    equ 0x80000       ; ниже BSS/стека ядра (стек до 0x9F000)

%define SECTOR_SIZE 512

; Поля BIOS Parameter Block FAT32 в VBR.
%define BPB_SECTOR_SIZE     (VBR_ADDR + 11)
%define BPB_CLUSTER_SIZE    (VBR_ADDR + 13)  ; в секторах
%define BPB_RESERVED        (VBR_ADDR + 14)
%define BPB_FAT_COUNT       (VBR_ADDR + 16)
%define BPB_ROOT_ENTRIES    (VBR_ADDR + 17)
%define BPB_FAT16_SIZE      (VBR_ADDR + 22)
%define BPB_VOLUME_SIZE     (VBR_ADDR + 32)
%define BPB_FAT_SIZE        (VBR_ADDR + 36)
%define BPB_FLAGS           (VBR_ADDR + 40)
%define BPB_VERSION         (VBR_ADDR + 42)
%define BPB_ROOT_CLUSTER    (VBR_ADDR + 44)
