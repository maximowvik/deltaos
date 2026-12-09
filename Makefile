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
BUILD_DIR    := $(MAKEFILE_DIR)/os
BOOT_DIR     := $(BUILD_DIR)/boot
KERNEL_DIR   := $(BUILD_DIR)/kernel
PROGRAMS_DIR := $(CURDIR)/programs
CFDISK_SRC   := $(PROGRAMS_DIR)/cfdisk/cfdisk.c
CFDISK_OBJ   := $(PROGRAMS_DIR)/cfdisk/cfdisk.o
CFDISK_ELF   := $(PROGRAMS_DIR)/cfdisk/cfdisk.elf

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

KERNEL_OBJECTS := $(ENTRY_O) $(KERNEL_O) $(SHELL_O) $(VGA_O) $(INTERRUPTS_O) \
                  $(ACPI_O) $(RTC_O) $(RTC_FORMAT_O) $(STATUS_O) $(PS2_O) $(KB_O) $(KERNEL_DIR)/ata.o \
                  $(KERNEL_DIR)/pci.o $(KERNEL_DIR)/ahci.o $(KERNEL_DIR)/floppy.o $(KERNEL_DIR)/raid.o \
                  $(KERNEL_DIR)/block.o \
                  $(KERNEL_DIR)/fs.o $(KERNEL_DIR)/part.o $(KERNEL_DIR)/ff.o $(KERNEL_DIR)/ffunicode.o \
                  $(KERNEL_DIR)/diskio.o $(KERNEL_DIR)/fatfs_time.o $(KERNEL_DIR)/string.o \
                  $(KERNEL_DIR)/ntfs.o $(KERNEL_DIR)/fshelp.o $(KERNEL_DIR)/grub_shim.o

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

$(KERNEL_DIR)/cfdisk.o: $(SRC_DIR)/kernel/cfdisk.c $(SRC_DIR)/kernel/cfdisk.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/vga.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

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
.PHONY: all clean run run-debug run-headless run-iso run-iso-headless iso help dirs test-rtc test-rtc-format test-rtc-format-gnu test-fs test-fs-qemu test-status test-boot test-iso

test-boot:
	$(PYTHON) $(SRC_DIR)/tests/test_boot_fat32_qemu.py

test-iso:
	$(PYTHON) $(SRC_DIR)/tests/test_iso_qemu.py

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
# путь к готовому образу при этом — $(MAKEFILE_DIR)/os/deltaos.iso
# (переопределяется: make iso ISO_IMG=/tmp/deltaos.iso).
iso: $(ISO_IMG)

run-iso: $(ISO_IMG)
	@echo "▶️  Starting QEMU from ISO..."
	@$(QEMU) -cdrom "$(ISO_IMG)" -boot order=d -m 256 -display gtk -vga std $(QEMU_FLAGS_EXTRA)

run-iso-headless: $(ISO_IMG)
	@echo "▶️  Starting QEMU from ISO (headless)..."
	@$(QEMU) -cdrom "$(ISO_IMG)" -boot order=d -m 256 -display none -vga std \
	    -debugcon stdio $(QEMU_FLAGS_EXTRA)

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
$(BOOT_BIN): $(BOOTLOADER_ASM) $(BOOT_INC_DIR)layout.inc $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)print.asm $(BOOT_INC_DIR)vbe.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# Загрузочный образ для CD (El Torito): ровно один CD-сектор, ядро читает
# напрямую с CD по EDD, без MBR/FAT32 — см. boot/iso_boot.asm.
$(ISO_BOOT_BIN): $(SRC_DIR)/boot/iso_boot.asm $(BOOT_COMMON) $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)vbe.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# 3) Kernel entry point (32-bit asm)
$(ENTRY_O): $(ENTRY_ASM) | $(KERNEL_DIR)
	@echo "🔨 Assembling kernel entry..."
	$(NASM) $(NASM_ELF_FLAGS) -i $(KERNEL_DIR)/ $< -o $@

# 4) Kernel C objects
$(KERNEL_O): $(KERNEL_C) $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/status.h | $(KERNEL_DIR)
	@echo "🔨 Compiling kernel.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SHELL_O): $(SHELL_C) $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/rtc.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h | $(KERNEL_DIR)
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
	    mcopy -i "$$volume" "$(CFDISK_ELF)" ::cfdisk.elf; \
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

# Programs: cfdisk
$(CFDISK_ELF): $(CFDISK_OBJ)
	$(CC) $(CFLAGS) -c $< -o $@

$(CFDISK_OBJ): $(CFDISK_SRC) | $(PROGRAMS_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAMS_DIR):
	@mkdir -p $@

# Ensure build directory exists
$(BUILD_DIR):
	@mkdir -p $@ $(BOOT_DIR) $(KERNEL_DIR) $(PROGRAMS_DIR)

# =============================================================================
# Clean targets
# =============================================================================
clean:
	@echo "🧹 Cleaning build artifacts..."
	@rm -rf $(BUILD_DIR)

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
	@echo "  test-rtc, test-rtc-format, test-rtc-format-gnu, test-fs - Тесты"
	@echo "  test-boot         - Проверка загрузки FAT32 в QEMU"
	@echo "  test-iso          - Проверка сборки и загрузки ISO в QEMU"
	@echo "  test-status       - Проверка панели и date в QEMU"
	@echo "  clean             - Удалить артефакты сборки"
	@echo "  help              - Эта справка"
	@echo ""
	@echo "Output:"
	@echo "  $(DISK_IMG) - Загрузочный образ BIOS-диска с разделом FAT32"
	@echo "  $(ISO_IMG) - Загрузочный ISO-образ BIOS/CD (El Torito, KERNEL.BIN внутри)"
	@echo "  $(KERNEL_ELF) - Ядро ELF с символами (для отладки)"
	@echo "  $(KERNEL_BIN) - Плоский бинарник ядра"
