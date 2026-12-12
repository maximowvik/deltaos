# deltaos Makefile (32-bit protected mode, x86)
# Собирает загрузочный образ BIOS-диска с разделом FAT32 (`make`)
# и загрузочный ISO-образ (`make iso`). Запускать можно из любого каталога:
#   make -f /path/to/deltaos/Makefile iso

# =============================================================================
# Configuration
# =============================================================================
.DEFAULT_GOAL := all
# Каталог с этим Makefile: тогда его можно запускать из любого места,
# например `make -f /path/to/deltaos/Makefile iso` из /tmp. BUILD_DIR при
# этом всё равно можно переопределить: make BUILD_DIR=/tmp/build all.
MAKEFILE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
ifeq ($(MAKEFILE_DIR),)
MAKEFILE_DIR := /
endif
SRC_DIR      := $(MAKEFILE_DIR)
BUILD_DIR    := $(MAKEFILE_DIR)/distr
BOOT_DIR     := $(BUILD_DIR)/boot
KERNEL_DIR   := $(BUILD_DIR)/kernel
# Пользовательские программы лежат в programs/ рядом с Makefile (не в
# CURDIR: `make -f .../Makefile` из другого каталога должен собирать их
# в те же места). cfdisk — отдельная ELF-программа, в ядро не линкуется.
PROGRAMS_DIR := $(MAKEFILE_DIR)/programs
CFDISK_DIR   := $(PROGRAMS_DIR)/cfdisk
CFDISK_ELF   := $(PROGRAMS_DIR)/cfdisk.elf
CFDISK_OBJS  := $(BUILD_DIR)/programs/cfdisk.o $(BUILD_DIR)/programs/libdelta.o \
                $(BUILD_DIR)/programs/crt0.o $(BUILD_DIR)/programs/part.o \
                $(BUILD_DIR)/programs/string.o

# Tools
NASM         := nasm
CC           := gcc
LD           := ld
OBJCOPY      := objcopy
DD           := dd
QEMU         := qemu-system-i386
PYTHON       := python3

# NASM flags
NASM_BIN_FLAGS  := -f bin
NASM_ELF_FLAGS  := -f elf32

# GCC flags for 32-bit freestanding kernel
CFLAGS       := -m32 -ffreestanding -nostdlib -Os \
                -mno-sse -mno-sse2 -mno-mmx -msoft-float \
                -fomit-frame-pointer -fno-stack-protector \
                -fno-asynchronous-unwind-tables -fno-pie -ffunction-sections -fdata-sections \
                -Wall -Wextra \
                -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/kernel

# LD flags for 32-bit kernel (link at 0x10000)
LDFLAGS      := -m elf_i386 --gc-sections -T $(SRC_DIR)/kernel/kernel.ld

# Флаги пользовательских ELF-программ (programs/): тот же freestanding
# набор, но без PIE/PIC — образ линкуется по фиксированному адресу
# 0x400000 (programs/cfdisk/program.ld) и загружается kernel/elf.c.
PROG_CFLAGS  := -m32 -ffreestanding -nostdlib -Os \
                -mno-sse -mno-sse2 -mno-mmx -msoft-float \
                -fomit-frame-pointer -fno-stack-protector \
                -fno-asynchronous-unwind-tables -fno-pie -fno-pic \
                -fcf-protection=none -ffunction-sections -fdata-sections \
                -Wall -Wextra \
                -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/drivers/filesystem \
                -I$(SRC_DIR)/drivers/filesystem/fatfs -I$(CFDISK_DIR)

# Дополнительный образ данных: make run DATA_IMAGE=/path/to/disk.img
# Запятые внутри -drive нельзя помещать непосредственно в функцию $(if ...).
DATA_IMG   := $(SRC_DIR)/data_256mb.img
ifneq ($(strip $(DATA_IMAGE)),)
DATA_IMG   := $(DATA_IMAGE)
DATA_DRIVE := -drive 'file=$(DATA_IMG),format=raw,if=ide,index=2'
else ifneq ($(wildcard $(DATA_IMG)),)
DATA_DRIVE := -drive 'file=$(DATA_IMG),format=raw,if=ide,index=2'
else
DATA_DRIVE :=
endif

# Для headless-проверок используйте make run-headless.
QEMU_FLAGS   := -m 256 -display gtk -vga std $(QEMU_FLAGS_EXTRA)

# Образ диска: MBR, затем FAT32 с BOOT.BIN и KERNEL.BIN в корне.
FAT32_PART_LBA     := 2048
FAT32_PART_SECTORS := 131072
# Зарезервированные сектора FAT32 (относительно VBR): FSInfo в 1, копии в 6–7,
# расширение VBR в 16–19.
FAT32_RESERVED     := 32
FAT32_BACKUP       := 6
FAT32_EXT_SECTOR   := 16
FAT32_EXT_SECTORS  := 4

# =============================================================================
# Source files
# =============================================================================
BOOT_INC_DIR   := $(SRC_DIR)/boot/
MBR_ASM        := $(BOOT_INC_DIR)mbr.asm
VBR_ASM        := $(BOOT_INC_DIR)vbr.asm
FAT32_ASM      := $(BOOT_INC_DIR)fat32.asm
BOOTLOADER_ASM := $(BOOT_INC_DIR)bootloader.asm
BOOT_COMMON    := $(addprefix $(BOOT_INC_DIR),layout.inc disk.asm print.asm)
FAT32_EXT_FLAGS := -DFAT32_EXT_SECTOR=$(FAT32_EXT_SECTOR) -DFAT32_EXT_SECTORS=$(FAT32_EXT_SECTORS)

ENTRY_ASM      := $(SRC_DIR)/kernel/entry.asm
KERNEL_C       := $(SRC_DIR)/kernel/kernel.c
SHELL_C        := $(SRC_DIR)/kernel/shell.c
VGA_C          := $(SRC_DIR)/drivers/vga.c
INTERRUPTS_C   := $(SRC_DIR)/drivers/interrupts.c
ACPI_C         := $(SRC_DIR)/drivers/acpi.c
RTC_C          := $(SRC_DIR)/drivers/rtc.c
RTC_FORMAT_C   := $(SRC_DIR)/kernel/rtc_format.c
PRINTK_C       := $(SRC_DIR)/kernel/printk.c
STATUS_C       := $(SRC_DIR)/kernel/status.c
PS2_C          := $(SRC_DIR)/drivers/input/keyboard/ps2.c
KB_C           := $(SRC_DIR)/drivers/input/keyboard/keyboard.c

# Object files
MBR_BIN        := $(BUILD_DIR)/mbr.bin
VBR_BIN        := $(BUILD_DIR)/vbr.bin
FAT32_BIN      := $(BUILD_DIR)/fat32.bin
BOOT_BIN       := $(BUILD_DIR)/boot.bin
ENTRY_O        := $(KERNEL_DIR)/entry.o
KERNEL_O       := $(KERNEL_DIR)/kernel.o
SHELL_O        := $(KERNEL_DIR)/shell.o
VGA_O          := $(KERNEL_DIR)/vga.o
INTERRUPTS_O   := $(KERNEL_DIR)/interrupts.o
ACPI_O         := $(KERNEL_DIR)/acpi.o
RTC_O          := $(KERNEL_DIR)/rtc.o
RTC_FORMAT_O   := $(KERNEL_DIR)/rtc_format.o
PRINTK_O       := $(KERNEL_DIR)/printk.o
STATUS_O       := $(KERNEL_DIR)/status.o
PS2_O          := $(KERNEL_DIR)/ps2.o
KB_O           := $(KERNEL_DIR)/keyboard.o

KERNEL_ELF     := $(KERNEL_DIR)/kernel.elf
KERNEL_BIN     := $(KERNEL_DIR)/kernel.bin
DISK_IMG       := $(BUILD_DIR)/simple_disk.img
BOOT_DRIVE     := -drive 'file=$(DISK_IMG),format=raw,if=ide,index=0' -boot order=c

# ISO-образ: ISO9660 + El Torito (BIOS, no-emulation), собирается
# tools/make_iso.py (только python3, xorriso не нужен). Загрузочный образ
# для CD — boot/iso_boot.asm, ядро в ISO лежит файлом KERNEL.BIN;1.
ISO_BOOT_BIN   := $(BUILD_DIR)/iso_boot.bin
ISO_IMG        := $(BUILD_DIR)/deltaos.iso

# UEFI-образ: ESP (FAT32) с \EFI\BOOT\BOOTX64.EFI и \KERNEL.BIN в корне.
# Приложение собирается clang/lld-link под x86_64-windows (PE32+ EFI),
# gnu-efi не требуется. Прошивка: OVMF_CODE/OVMF_VARS или единый
# OVMF*.fd (переопределение: make uefi OVMF_FD=/path/to/OVMF.fd).
CLANG_EFI    := clang
LLD_LINK     := lld-link
QEMU_X64     := qemu-system-x86_64
OVMF_FD      ?= /usr/share/ovmf/x64/OVMF.4m.fd
EFI_DIR      := $(SRC_DIR)/boot/efi
EFI_APP      := $(BUILD_DIR)/BOOTX64.EFI
ESP_IMG      := $(BUILD_DIR)/esp.img
EFI_CFLAGS   := --target=x86_64-windows -ffreestanding -fshort-wchar \
                -mno-red-zone -fno-stack-protector -fno-pic -Wall -Wextra

KERNEL_OBJECTS := $(ENTRY_O) $(KERNEL_O) $(SHELL_O) $(VGA_O) $(INTERRUPTS_O) \
                  $(ACPI_O) $(RTC_O) $(RTC_FORMAT_O) $(STATUS_O) $(PS2_O) $(KB_O) $(KERNEL_DIR)/ata.o \
                  $(KERNEL_DIR)/pci.o $(KERNEL_DIR)/ahci.o $(KERNEL_DIR)/floppy.o $(KERNEL_DIR)/raid.o \
                  $(KERNEL_DIR)/block.o \
                  $(KERNEL_DIR)/fs.o $(KERNEL_DIR)/part.o $(KERNEL_DIR)/ff.o $(KERNEL_DIR)/ffunicode.o \
                  $(KERNEL_DIR)/diskio.o $(KERNEL_DIR)/fatfs_time.o $(KERNEL_DIR)/string.o \
                  $(KERNEL_DIR)/ntfs.o $(KERNEL_DIR)/fshelp.o $(KERNEL_DIR)/grub_shim.o \
                  $(KERNEL_DIR)/syscall.o $(KERNEL_DIR)/syscall_asm.o $(KERNEL_DIR)/elf.o \
                  $(KERNEL_DIR)/idt.o $(KERNEL_DIR)/idt_asm.o $(KERNEL_DIR)/panic.o \
                  $(PRINTK_O) \
                  $(KERNEL_DIR)/physmem.o $(KERNEL_DIR)/vmem.o

# Compiler flags and object lists live here; rebuild objects when they change.
$(KERNEL_OBJECTS): $(MAKEFILE_DIR)/Makefile

$(KERNEL_DIR)/fs.o: $(SRC_DIR)/drivers/filesystem/fs.c $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/filesystem/fatmap.h $(SRC_DIR)/drivers/filesystem/ntfs/ntfs_delta.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/block.o: $(SRC_DIR)/drivers/filesystem/block.c $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/ata.h $(SRC_DIR)/drivers/ahci.h $(SRC_DIR)/drivers/floppy.h $(SRC_DIR)/drivers/filesystem/raid.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/part.o: $(SRC_DIR)/drivers/filesystem/part.c $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/filesystem/block.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# GRUB2 NTFS driver (drivers/filesystem/ntfs/ntfs.c + fshelp.c) built against
# the shim headers in drivers/filesystem/ntfs/shim.
NTFS_CFLAGS := $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/ntfs/shim -Wno-unused-variable -Wno-sign-compare -Wno-unused-local-typedefs -DDELTA_NTFS_KERNEL_DEBUG
NTFS_SHIM_H := $(wildcard $(SRC_DIR)/drivers/filesystem/ntfs/shim/grub/*.h)

$(KERNEL_DIR)/ntfs.o: $(SRC_DIR)/drivers/filesystem/ntfs/ntfs.c $(SRC_DIR)/drivers/filesystem/ntfs/ntfs_delta.h $(NTFS_SHIM_H) | $(KERNEL_DIR)
	$(CC) $(NTFS_CFLAGS) -c $< -o $@

$(KERNEL_DIR)/fshelp.o: $(SRC_DIR)/drivers/filesystem/ntfs/fshelp.c $(NTFS_SHIM_H) | $(KERNEL_DIR)
	$(CC) $(NTFS_CFLAGS) -c $< -o $@

$(KERNEL_DIR)/grub_shim.o: $(SRC_DIR)/drivers/filesystem/ntfs/shim/grub_shim.c $(SRC_DIR)/drivers/filesystem/block.h $(NTFS_SHIM_H) | $(KERNEL_DIR)
	$(CC) $(NTFS_CFLAGS) -c $< -o $@

$(KERNEL_DIR)/syscall.o: $(SRC_DIR)/kernel/syscall.c $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/vga.h $(SRC_DIR)/drivers/input/keyboard/ps2.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/syscall_asm.o: $(SRC_DIR)/kernel/syscall_asm.S | $(KERNEL_DIR)
	$(CC) -m32 -c $< -o $@

$(KERNEL_DIR)/elf.o: $(SRC_DIR)/kernel/elf.c $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/drivers/filesystem/fs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/idt.o: $(SRC_DIR)/kernel/idt.c $(SRC_DIR)/kernel/idt.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/idt_asm.o: $(SRC_DIR)/kernel/idt_asm.S | $(KERNEL_DIR)
	$(CC) -m32 -c $< -o $@

$(KERNEL_DIR)/panic.o: $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/panic.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PRINTK_O): $(PRINTK_C) $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/physmem.o: $(SRC_DIR)/kernel/physmem.c $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/vmem.o: $(SRC_DIR)/kernel/vmem.c $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# NB: cfdisk больше не часть ядра — это отдельная ELF-программа,
# см. правила "Programs: cfdisk" ниже (programs/cfdisk.elf).

$(KERNEL_DIR)/ff.o: $(SRC_DIR)/drivers/filesystem/fatfs/ff.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/ffunicode.o: $(SRC_DIR)/drivers/filesystem/fatfs/ffunicode.c $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/diskio.o: $(SRC_DIR)/drivers/filesystem/diskio_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/diskio.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/fatmap.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/fatfs_time.o: $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h $(SRC_DIR)/drivers/rtc.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/string.o: $(SRC_DIR)/drivers/filesystem/fatfs/string.c $(SRC_DIR)/drivers/filesystem/fatfs/string.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/ata.o: $(SRC_DIR)/drivers/ata.c $(SRC_DIR)/drivers/ata.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/pci.o: $(SRC_DIR)/drivers/pci.c $(SRC_DIR)/drivers/pci.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/ahci.o: $(SRC_DIR)/drivers/ahci.c $(SRC_DIR)/drivers/ahci.h $(SRC_DIR)/drivers/pci.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/floppy.o: $(SRC_DIR)/drivers/floppy.c $(SRC_DIR)/drivers/floppy.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/raid.o: $(SRC_DIR)/drivers/filesystem/raid.c $(SRC_DIR)/drivers/filesystem/raid.h $(SRC_DIR)/drivers/filesystem/block.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# =============================================================================
# Phony targets
# =============================================================================
.PHONY: all clean run run-debug run-headless run-iso run-iso-headless iso uefi run-uefi run-uefi-headless help dirs test-rtc test-rtc-format test-rtc-format-gnu test-fs test-fs-qemu test-status test-boot test-iso test-mkfs test-uefi test-legacy test-panic test-printk test-printk-qemu test-physmem test-physmem-qemu test-vmem test-vmem-qemu

test-boot:
	$(PYTHON) $(SRC_DIR)/tests/test_boot_fat32_qemu.py

test-mkfs:
	$(PYTHON) $(SRC_DIR)/tests/test_mkfs_qemu.py

test-iso:
	$(PYTHON) $(SRC_DIR)/tests/test_iso_qemu.py

test-uefi:
	$(PYTHON) $(SRC_DIR)/tests/test_uefi_qemu.py

test-legacy:
	$(PYTHON) $(SRC_DIR)/tests/test_legacy_qemu.py

test-panic: $(BUILD_DIR)/panic-test
	$<

$(BUILD_DIR)/panic-test: $(SRC_DIR)/tests/test_panic.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/panic.h $(SRC_DIR)/kernel/printk.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/test_panic.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c -o $@

test-printk: $(BUILD_DIR)/printk-test
	$<

$(BUILD_DIR)/printk-test: $(SRC_DIR)/tests/printk_test.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/printk.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/printk_test.c $(SRC_DIR)/kernel/printk.c -o $@

test-printk-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_printk_qemu.py

test-physmem: $(BUILD_DIR)/physmem-test
	$<

$(BUILD_DIR)/physmem-test: $(SRC_DIR)/tests/test_physmem.c $(SRC_DIR)/kernel/physmem.c $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/test_physmem.c $(SRC_DIR)/kernel/physmem.c -o $@

test-physmem-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_physmem_qemu.py

test-vmem: $(BUILD_DIR)/vmem-test
	$<

$(BUILD_DIR)/vmem-test: $(SRC_DIR)/tests/test_vmem.c $(SRC_DIR)/kernel/vmem.c $(SRC_DIR)/kernel/vmem.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/test_vmem.c $(SRC_DIR)/kernel/vmem.c -o $@

test-vmem-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_vmem_qemu.py

test-rtc-format-gnu: $(BUILD_DIR)/rtc-format-gnu-helper
	$(PYTHON) $(SRC_DIR)/tests/rtc_format_gnu.py $<

$(BUILD_DIR)/rtc-format-gnu-helper: $(SRC_DIR)/tests/rtc_format_gnu_helper.c $(SRC_DIR)/kernel/rtc_format.c $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/rtc_format_gnu_helper.c $(SRC_DIR)/kernel/rtc_format.c -o $@

test-rtc-format: $(BUILD_DIR)/rtc-format-test
	$<

$(BUILD_DIR)/rtc-format-test: $(SRC_DIR)/tests/rtc_format_test.c $(SRC_DIR)/kernel/rtc_format.c $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) $(SRC_DIR)/tests/rtc_format_test.c $(SRC_DIR)/kernel/rtc_format.c -o $@

test-status:
	$(PYTHON) $(SRC_DIR)/tests/test_status_qemu.py
	$(PYTHON) $(SRC_DIR)/tests/test_status_text_qemu.py

test-fs:
	sh $(SRC_DIR)/tests/run_fs_paths.sh

test-fs-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_fs_qemu.py

test-rtc: $(BUILD_DIR)/rtc-test
	$<

$(BUILD_DIR)/rtc-test: $(SRC_DIR)/tools/test_rtc.c $(SRC_DIR)/drivers/rtc.c $(SRC_DIR)/drivers/rtc.h $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -DRTC_TEST_IO -I$(SRC_DIR) $(SRC_DIR)/tools/test_rtc.c $(SRC_DIR)/drivers/rtc.c $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c -o $@

# Default target: build everything and create disk image
all: $(DISK_IMG)

build: $(DISK_IMG)
image: $(DISK_IMG)

# Run in QEMU (builds first if needed)
run: $(DISK_IMG)
	@echo "▶️  Starting QEMU..."
	@$(QEMU) $(BOOT_DRIVE) $(DATA_DRIVE) $(QEMU_FLAGS)

qemu: run

# Headless-прогон (для CI / проверки без дисплея)
run-headless: $(DISK_IMG)
	@echo "▶️  Starting QEMU (headless)..."
	@$(QEMU) $(BOOT_DRIVE) $(DATA_DRIVE) -m 256 -display none -vga std \
	    -debugcon stdio $(QEMU_FLAGS_EXTRA)

# ISO-образ и запуск с него (BIOS, CD-ROM). Работает из любого каталога:
#   make -f /path/to/deltaos/Makefile iso
# путь к готовому образу при этом — $(MAKEFILE_DIR)/distr/deltaos.iso
# (переопределяется: make iso ISO_IMG=/tmp/deltaos.iso).
iso: $(ISO_IMG)

run-iso: $(ISO_IMG)
	@echo "▶️  Starting QEMU from ISO..."
	@$(QEMU) -cdrom "$(ISO_IMG)" -boot order=d -m 256 -display gtk -vga std $(QEMU_FLAGS_EXTRA)

run-iso-headless: $(ISO_IMG)
	@echo "▶️  Starting QEMU from ISO (headless)..."
	@$(QEMU) -cdrom "$(ISO_IMG)" -boot order=d -m 256 -display none -vga std \
	    -debugcon stdio $(QEMU_FLAGS_EXTRA)

# UEFI ESP-образ и запуск под OVMF (x86_64). Работает из любого каталога,
# наподобие iso: make -f /path/to/deltaos/Makefile run-uefi
uefi: $(ESP_IMG)

run-uefi: $(ESP_IMG)
	@echo "▶️  Starting QEMU under OVMF (UEFI)..."
	@$(QEMU_X64) -bios "$(OVMF_FD)" \
	    -drive 'file=$(ESP_IMG),format=raw,if=ide,index=0' -boot order=c \
	    -m 256 -display gtk -vga std $(QEMU_FLAGS_EXTRA)

run-uefi-headless: $(ESP_IMG)
	@echo "▶️  Starting QEMU under OVMF (headless)..."
	@$(QEMU_X64) -bios "$(OVMF_FD)" \
	    -drive 'file=$(ESP_IMG),format=raw,if=ide,index=0' -boot order=c \
	    -m 256 -display none -vga std -debugcon stdio $(QEMU_FLAGS_EXTRA)

# =============================================================================
# Build rules
# =============================================================================

# Create build directories
$(BOOT_DIR) $(KERNEL_DIR):
	@mkdir -p $@

# Начальный код BIOS: MBR, VBR и расширение VBR.
$(MBR_BIN): $(MBR_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) -DFAT32_PART_LBA=$(FAT32_PART_LBA) \
	    -DFAT32_PART_SECTORS=$(FAT32_PART_SECTORS) $< -o $@

$(VBR_BIN): $(VBR_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $(FAT32_EXT_FLAGS) $< -o $@

$(FAT32_BIN): $(FAT32_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $(FAT32_EXT_FLAGS) $< -o $@

# Загрузчик хранится в файле BOOT.BIN, а не в фиксированных секторах.
$(BOOT_BIN): $(BOOTLOADER_ASM) $(BOOT_INC_DIR)layout.inc $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)idt.asm $(BOOT_INC_DIR)print.asm $(BOOT_INC_DIR)vbe.asm $(BOOT_INC_DIR)biosinfo.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# Загрузочный образ для CD (El Torito): ровно один CD-сектор, ядро читает
# напрямую с CD по EDD, без MBR/FAT32 — см. boot/iso_boot.asm.
$(ISO_BOOT_BIN): $(SRC_DIR)/boot/iso_boot.asm $(BOOT_COMMON) $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)idt.asm $(BOOT_INC_DIR)vbe.asm $(BOOT_INC_DIR)biosinfo.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# 3) Kernel entry point (32-bit asm)
$(ENTRY_O): $(ENTRY_ASM) | $(KERNEL_DIR)
	@echo "🔨 Assembling kernel entry..."
	$(NASM) $(NASM_ELF_FLAGS) -i $(KERNEL_DIR)/ $< -o $@

# 4) Kernel C objects
$(KERNEL_O): $(KERNEL_C) $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/physmem.h | $(KERNEL_DIR)
	@echo "🔨 Compiling kernel.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SHELL_O): $(SHELL_C) $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/drivers/rtc.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h | $(KERNEL_DIR)
	@echo "🔨 Compiling shell.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(VGA_O): $(VGA_C) $(SRC_DIR)/drivers/video/fbfont.h | $(KERNEL_DIR)
	@echo "🔨 Compiling vga.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(INTERRUPTS_O): $(INTERRUPTS_C) | $(KERNEL_DIR)
	@echo "🔨 Compiling interrupts.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(ACPI_O): $(ACPI_C) | $(KERNEL_DIR)
	@echo "🔨 Compiling acpi.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(RTC_O): $(RTC_C) $(SRC_DIR)/drivers/rtc.h | $(KERNEL_DIR)
	@echo "🔨 Compiling rtc.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(RTC_FORMAT_O): $(RTC_FORMAT_C) $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(STATUS_O): $(STATUS_C) $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc.h $(SRC_DIR)/drivers/vga.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PS2_O): $(PS2_C) | $(KERNEL_DIR)
	@echo "🔨 Compiling ps2.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KB_O): $(KB_C) | $(KERNEL_DIR)
	@echo "🔨 Compiling keyboard.c..."
	$(CC) $(CFLAGS) -c $< -o $@

# Линковка ядра
$(KERNEL_ELF): $(KERNEL_OBJECTS) $(SRC_DIR)/kernel/kernel.ld | $(KERNEL_DIR)
	@echo "🔗 Linking kernel..."
	$(LD) $(LDFLAGS) $(KERNEL_OBJECTS) `$(CC) -m32 -print-libgcc-file-name` -o $@

# Конвертация ELF в бинарный формат
$(KERNEL_BIN): $(KERNEL_ELF)
	@echo "📦 Extracting kernel binary..."
	$(OBJCOPY) -O binary $< $@
	@ls -lh $@

# Сначала форматируем раздел, затем устанавливаем код VBR, не затирая BPB.
$(DISK_IMG): $(MBR_BIN) $(VBR_BIN) $(FAT32_BIN) $(BOOT_BIN) $(KERNEL_BIN) $(CFDISK_ELF) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "📀 Creating FAT32 disk image..."
	@set -eu; img="$@.tmp"; trap 'rm -f "$$img"' EXIT; \
	    : > "$$img"; \
	    truncate -s $$((($(FAT32_PART_LBA) + $(FAT32_PART_SECTORS)) * 512)) "$$img"; \
	    mkfs.fat -F 32 -S 512 -s 1 -R $(FAT32_RESERVED) -b $(FAT32_BACKUP) \
	        -h $(FAT32_PART_LBA) --offset=$(FAT32_PART_LBA) "$$img"; \
	    $(DD) if="$(MBR_BIN)" of="$$img" bs=512 conv=notrunc status=none; \
	    for sector in $(FAT32_PART_LBA) $$(( $(FAT32_PART_LBA) + $(FAT32_BACKUP) )); do \
	        offset=$$((sector * 512)); \
	        $(DD) if="$(VBR_BIN)" of="$$img" bs=1 seek=$$offset count=3 conv=notrunc status=none; \
	        $(DD) if="$(VBR_BIN)" of="$$img" bs=1 skip=90 seek=$$((offset + 90)) conv=notrunc status=none; \
	    done; \
	    $(DD) if="$(FAT32_BIN)" of="$$img" bs=512 seek=$$(( $(FAT32_PART_LBA) + $(FAT32_EXT_SECTOR) )) conv=notrunc status=none; \
	    volume="$$img@@$$(( $(FAT32_PART_LBA) * 512 ))"; \
	    mcopy -i "$$volume" "$(BOOT_BIN)" ::BOOT.BIN; \
	    mcopy -i "$$volume" "$(KERNEL_BIN)" ::KERNEL.BIN; \
	    mmd -i "$$volume" ::programs || true; \
	    mcopy -i "$$volume" "$(CFDISK_ELF)" ::programs/cfdisk.elf; \
	    mv "$$img" "$@"
	@echo "Образ диска создан: $@"

# ISO9660 + El Torito. Собирает tools/make_iso.py только средствами python3:
# xorriso/genisoimage не требуются, поэтому `make iso` работает везде, где
# есть python3. Скрипт сам вписывает в boot-образ LBA ядра внутри ISO.
$(ISO_IMG): $(KERNEL_BIN) $(ISO_BOOT_BIN) $(SRC_DIR)/tools/make_iso.py $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "💿 Creating bootable ISO image..."
	@command -v $(PYTHON) >/dev/null 2>&1 || { echo "Нужен $(PYTHON) (tools/make_iso.py пишет ISO без xorriso)"; exit 1; }
	$(PYTHON) "$(SRC_DIR)/tools/make_iso.py" --kernel "$(KERNEL_BIN)" --boot-image "$(ISO_BOOT_BIN)" --output "$@"
	@ls -lh "$@"

# UEFI-приложение: clang под x86_64-windows + lld-link /SUBSYSTEM:EFI.
$(BUILD_DIR)/efi_main.o: $(EFI_DIR)/main.c $(EFI_DIR)/efi.h $(SRC_DIR)/boot/bootinfo.h | $(BUILD_DIR)
	@command -v $(CLANG_EFI) >/dev/null 2>&1 || { echo "Нужен clang для сборки UEFI-загрузчика"; exit 1; }
	$(CLANG_EFI) $(EFI_CFLAGS) -c $< -o $@

$(BUILD_DIR)/efi_pm32.o: $(EFI_DIR)/pm32.S | $(BUILD_DIR)
	$(CLANG_EFI) --target=x86_64-windows -ffreestanding -c $< -o $@

$(EFI_APP): $(BUILD_DIR)/efi_main.o $(BUILD_DIR)/efi_pm32.o | $(BUILD_DIR)
	@command -v $(LLD_LINK) >/dev/null 2>&1 || { echo "Нужен lld-link для линковки UEFI-приложения"; exit 1; }
	@echo "🔗 Linking BOOTX64.EFI..."
	$(LLD_LINK) -nologo -subsystem:efi_application -entry:efi_main -out:"$@" \
	    $(BUILD_DIR)/efi_main.o $(BUILD_DIR)/efi_pm32.o
	@ls -lh "$@"

# ESP-образ: FAT32 с \EFI\BOOT\BOOTX64.EFI и корневым KERNEL.BIN.
# OVMF находит fallback-приложение на обычном FAT-диске без BootOrder.
$(ESP_IMG): $(EFI_APP) $(KERNEL_BIN) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "📀 Creating UEFI ESP image..."
	@set -eu; img="$@.tmp"; trap 'rm -f "$$img"' EXIT; \
	    : > "$$img"; truncate -s 64M "$$img"; \
	    mkfs.fat -F 32 "$$img" >/dev/null; \
	    mmd -i "$$img" ::EFI; \
	    mmd -i "$$img" ::EFI/BOOT; \
	    mcopy -i "$$img" "$(EFI_APP)" ::EFI/BOOT/BOOTX64.EFI; \
	    mcopy -i "$$img" "$(KERNEL_BIN)" ::KERNEL.BIN; \
	    mv "$$img" "$@"
	@echo "ESP-образ создан: $@"

# =============================================================================
# Programs: separate user-space ELFs in programs/
# =============================================================================
# cfdisk больше не линкуется в ядро. Makefile собирает его отдельным
# ELF32-образом (линковка по 0x400000, programs/cfdisk/program.ld) и
# кладёт результат в programs/cfdisk.elf — в каталог программ рядом с
# Makefile, откуда он копируется на FAT32-диск в /programs/cfdisk.elf
# (см. правило $(DISK_IMG)). Внутри DeltaOS программа запускается
# загрузчиком kernel/elf.c и общается с ядром через int 0x80
# (kernel/syscall.c): VGA-ячейки, клавиатура, block-устройства.
# Запуск: `cfdisk [устройство]` или `./cfdisk.elf` из каталога programs.

$(CFDISK_ELF): $(CFDISK_OBJS) $(CFDISK_DIR)/program.ld
	@echo "🔗 Linking programs/cfdisk.elf..."
	$(LD) -m elf_i386 -T $(CFDISK_DIR)/program.ld --gc-sections $(CFDISK_OBJS) `$(CC) -m32 -print-libgcc-file-name` -o $@
	@ls -lh $@

$(BUILD_DIR)/programs/cfdisk.o: $(CFDISK_DIR)/cfdisk.c $(CFDISK_DIR)/libdelta.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)/programs
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(BUILD_DIR)/programs/libdelta.o: $(CFDISK_DIR)/libdelta.c $(CFDISK_DIR)/libdelta.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)/programs
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(BUILD_DIR)/programs/crt0.o: $(CFDISK_DIR)/crt0.S | $(BUILD_DIR)/programs
	$(CC) -m32 -fno-pie -c $< -o $@

# Парсер таблиц разделов переиспользуется как есть: в программе его
# block_read/block_write обслуживает libdelta (сисколлы ядра).
$(BUILD_DIR)/programs/part.o: $(SRC_DIR)/drivers/filesystem/part.c $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/filesystem/block.h | $(BUILD_DIR)/programs
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(BUILD_DIR)/programs/string.o: $(SRC_DIR)/drivers/filesystem/fatfs/string.c $(SRC_DIR)/drivers/filesystem/fatfs/string.h | $(BUILD_DIR)/programs
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(BUILD_DIR)/programs:
	@mkdir -p $@

# Ensure build directory exists
$(BUILD_DIR):
	@mkdir -p $@ $(BOOT_DIR) $(KERNEL_DIR)

# =============================================================================
# Clean targets
# =============================================================================
clean:
	@echo "🧹 Cleaning build artifacts..."
	@rm -rf $(BUILD_DIR)
	@rm -f $(CFDISK_ELF)

# =============================================================================
# Help
# =============================================================================
help:
	@echo "deltaos - Simple x86 OS (32-bit protected mode)"
	@echo ""
	@echo "Usage: make [target]"
	@echo ""
	@echo "Targets:"
	@echo "  all, build, image - Создать загрузочный образ диска FAT32 (default)"
	@echo "  iso               - Создать загрузочный ISO (BIOS/CD, нужен только python3)"
	@echo "  run, qemu         - Собрать и запустить в QEMU (GTK)"
	@echo "  run-headless      - Запуск без дисплея с debugcon в stdio"
	@echo "  run-iso           - Запустить ISO в QEMU как CD-ROM (GTK)"
	@echo "  run-iso-headless  - Запуск ISO без дисплея с debugcon в stdio"
	@echo "  uefi              - Создать ESP-образ (UEFI, нужен clang/lld-link + mkfs.fat/mcopy)"
	@echo "  run-uefi          - Запустить ESP-образ в QEMU под OVMF (GTK)"
	@echo "  run-uefi-headless - Запуск UEFI без дисплея с debugcon в stdio"
	@echo "  test-rtc, test-rtc-format, test-rtc-format-gnu, test-fs - Тесты"
	@echo "  test-boot         - Проверка загрузки FAT32 в QEMU"
	@echo "  test-iso          - Проверка сборки и загрузки ISO в QEMU"
	@echo "  test-uefi         - Проверка загрузки UEFI/OVMF в QEMU"
	@echo "  test-legacy       - Проверка legacy BIOS-загрузки (FAT32 HDD и ISO, E820/RSDP)"
	@echo "  test-status       - Проверка панели и date в QEMU"
	@echo "  test-printk       - Host-тесты раннего printk/klog (пункт 1.1.4)"
	@echo "  test-printk-qemu  - Проверка printk-баннера в debugcon под QEMU"
	@echo "  test-physmem      - Host-тест физического аллокатора (bitmap)"
	@echo "  test-physmem-qemu - Проверка инициализации физ. памяти в QEMU (маркеры GMAPKCY)"
	@echo "  test-vmem         - Host-тесты виртуальной памяти и CoW (пункт 1.2.2)"
	@echo "  test-vmem-qemu    - Проверка включения paging в QEMU (маркеры GMAPKCYV)"
	@echo "  clean             - Удалить артефакты сборки"
	@echo "  help              - Эта справка"
	@echo ""
	@echo "Output:"
	@echo "  $(DISK_IMG) - Загрузочный образ BIOS-диска с разделом FAT32"
	@echo "  $(ISO_IMG) - Загрузочный ISO-образ BIOS/CD (El Torito, KERNEL.BIN внутри)"
	@echo "  $(KERNEL_ELF) - Ядро ELF с символами (для отладки)"
	@echo "  $(ESP_IMG) - ESP-образ FAT32 (BOOTX64.EFI + KERNEL.BIN)"
	@echo "  $(KERNEL_BIN) - Плоский бинарник ядра"
	@echo "  $(CFDISK_ELF) - Программа cfdisk (ELF; на диск ставится в /programs/cfdisk.elf)"
