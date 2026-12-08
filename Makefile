# deltaos Makefile (32-bit protected mode, x86)
# Собирает MBR + загрузчик + ядро и создаёт загрузочный образ дискеты

# =============================================================================
# Configuration
# =============================================================================
.DEFAULT_GOAL := all
SRC_DIR      := .
BUILD_DIR    := os
BOOT_DIR     := $(BUILD_DIR)/boot
KERNEL_DIR   := $(BUILD_DIR)/kernel

# Tools
NASM         := nasm
CC           := gcc
LD           := ld
OBJCOPY      := objcopy
DD           := dd
QEMU         := qemu-system-i386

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

# LD flags for 32-bit kernel (link at 0x1000)
LDFLAGS      := -m elf_i386 --gc-sections -T $(SRC_DIR)/kernel/kernel.ld

# Дополнительный образ данных: make run DATA_IMAGE=/path/to/disk.img
# Запятые внутри -drive нельзя помещать непосредственно в функцию $(if ...).
ifneq ($(strip $(DATA_IMAGE)),)
DATA_DRIVE := -drive 'file=$(DATA_IMAGE),format=raw,if=ide,index=2'
endif

# QEMU flags. Для headless-проверок используйте make run-headless.
QEMU_FLAGS   := -drive format=raw,file=$(BUILD_DIR)/simple_disk.img,if=floppy \
                -boot order=a \
                -m 256 -display gtk -vga std \
                $(DATA_DRIVE) \
                $(QEMU_FLAGS_EXTRA)

# Layout образа дискеты (LBA):
#   0        — MBR (512 байт)
#   1..4     — загрузчик (2048 байт)
#   5..      — ядро (см. boot/disk.asm: KERNEL_LBA / KERNEL_SECTORS)
KERNEL_LBA   := 5

# =============================================================================
# Source files
# =============================================================================
MBR_ASM        := $(SRC_DIR)/boot/mbr.asm
BOOTLOADER_ASM := $(SRC_DIR)/boot/bootloader.asm
BOOT_INC_DIR   := $(SRC_DIR)/boot/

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

KERNEL_OBJECTS := $(ENTRY_O) $(KERNEL_O) $(SHELL_O) $(VGA_O) $(INTERRUPTS_O) \
                  $(ACPI_O) $(RTC_O) $(RTC_FORMAT_O) $(STATUS_O) $(PS2_O) $(KB_O) $(KERNEL_DIR)/ata.o \
                  $(KERNEL_DIR)/fs.o $(KERNEL_DIR)/ff.o $(KERNEL_DIR)/ffunicode.o \
                  $(KERNEL_DIR)/diskio.o $(KERNEL_DIR)/fatfs_time.o $(KERNEL_DIR)/string.o

# Compiler flags and object lists live here; rebuild objects when they change.
$(KERNEL_OBJECTS): Makefile

$(KERNEL_DIR)/fs.o: fs/fs.c fs/fs.h fs/fatfs/ff.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/ff.o: fs/fatfs/ff.c fs/fatfs/ff.h fs/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/ffunicode.o: fs/fatfs/ffunicode.c fs/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/diskio.o: fs/fatfs/diskio_delta.c fs/fatfs/diskio.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/fatfs_time.o: fs/fatfs/time_delta.c fs/fatfs/ff.h fs/fatfs/ffconf.h drivers/rtc.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/string.o: fs/fatfs/string.c fs/fatfs/string.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -Ifs/fatfs -c $< -o $@

$(KERNEL_DIR)/ata.o: drivers/ata.c drivers/ata.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# =============================================================================
# Phony targets
# =============================================================================
.PHONY: all clean run run-debug run-headless help dirs test-rtc test-rtc-format test-rtc-format-gnu test-fs test-status

test-rtc-format-gnu: $(BUILD_DIR)/rtc-format-gnu-helper
	python3 tests/rtc_format_gnu.py $<

$(BUILD_DIR)/rtc-format-gnu-helper: tests/rtc_format_gnu_helper.c kernel/rtc_format.c kernel/rtc_format.h drivers/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) tests/rtc_format_gnu_helper.c kernel/rtc_format.c -o $@

test-rtc-format: $(BUILD_DIR)/rtc-format-test
	$<

$(BUILD_DIR)/rtc-format-test: tests/rtc_format_test.c kernel/rtc_format.c kernel/rtc_format.h drivers/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -I$(SRC_DIR) tests/rtc_format_test.c kernel/rtc_format.c -o $@

test-status:
	python3 tests/test_status_qemu.py
	python3 tests/test_status_text_qemu.py

test-fs:
	sh tests/run_fs_paths.sh

test-rtc: $(BUILD_DIR)/rtc-test
	$<

$(BUILD_DIR)/rtc-test: tools/test_rtc.c drivers/rtc.c drivers/rtc.h fs/fatfs/time_delta.c fs/fatfs/ff.h fs/fatfs/ffconf.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -DRTC_TEST_IO -I$(SRC_DIR) tools/test_rtc.c drivers/rtc.c fs/fatfs/time_delta.c -o $@

# Default target: build everything and create disk image
all: $(DISK_IMG)

build: $(DISK_IMG)
image: $(DISK_IMG)

# Run in QEMU (builds first if needed)
run: $(DISK_IMG)
	@echo "▶️  Starting QEMU..."
	@$(QEMU) $(QEMU_FLAGS)

qemu: run

# Headless-прогон (для CI / проверки без дисплея)
run-headless: $(DISK_IMG)
	@echo "▶️  Starting QEMU (headless)..."
	@$(QEMU) -drive format=raw,file=$(DISK_IMG),if=floppy -boot order=a \
	    -m 256 -display none -vga std \
	    $(DATA_DRIVE) \
	    -debugcon stdio; true

# =============================================================================
# Build rules
# =============================================================================

# Create build directories
$(BOOT_DIR) $(KERNEL_DIR):
	@mkdir -p $@

# 1) MBR (sector 0, 512 bytes, raw binary)
$(MBR_BIN): $(MBR_ASM) | $(BUILD_DIR)
	@echo "🔨 Assembling MBR..."
	$(NASM) $(NASM_BIN_FLAGS) $< -o $@

# 2) Bootloader (2 KiB, sectors 1-4)
$(BOOT_BIN): $(BOOTLOADER_ASM) $(BOOT_INC_DIR)/*.asm $(KERNEL_BIN) Makefile | $(BUILD_DIR)
	@echo "🔨 Assembling Bootloader..."
	@set -e; sectors=$$((($$(wc -c < $(KERNEL_BIN)) + 511) / 512)); \
	    if [ $$sectors -lt 1 ] || [ $$sectors -gt 127 ]; then \
	        echo "Ядро не помещается в загрузочный буфер (максимум 127 секторов)" >&2; exit 1; \
	    fi; \
	    $(NASM) $(NASM_BIN_FLAGS) -DKERNEL_SECTORS=$$sectors -i $(BOOT_INC_DIR) $< -o $@

# 3) Kernel entry point (32-bit asm)
$(ENTRY_O): $(ENTRY_ASM) | $(KERNEL_DIR)
	@echo "🔨 Assembling kernel entry..."
	$(NASM) $(NASM_ELF_FLAGS) -i $(KERNEL_DIR)/ $< -o $@

# 4) Kernel C objects
$(KERNEL_O): $(KERNEL_C) $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/status.h | $(KERNEL_DIR)
	@echo "🔨 Compiling kernel.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SHELL_O): $(SHELL_C) $(SRC_DIR)/fs/fs.h $(SRC_DIR)/drivers/rtc.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h | $(KERNEL_DIR)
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
$(KERNEL_ELF): $(KERNEL_OBJECTS) | $(KERNEL_DIR)
	@echo "🔗 Linking kernel..."
	$(LD) $(LDFLAGS) $(KERNEL_OBJECTS) `$(CC) -m32 -print-libgcc-file-name` -o $@

# Конвертация ELF в бинарный формат
$(KERNEL_BIN): $(KERNEL_ELF)
	@echo "📦 Extracting kernel binary..."
	$(OBJCOPY) -O binary $< $@
	@ls -lh $@

# === Создание образа диска (FAT16) ===
$(DISK_IMG): $(MBR_BIN) $(BOOT_BIN) $(KERNEL_BIN) | $(BUILD_DIR)
	@echo "📀 Creating FAT16 disk image..."
	# Create partition area image (16MB, enough for FAT16)
	@$(DD) if=/dev/zero of=$(BUILD_DIR)/fat_part.img bs=512 count=32768 status=none
	@mkfs.fat -F 16 $(BUILD_DIR)/fat_part.img >/dev/null 2>&1 || mkfs.fat -F 16 --offset=5 -S 512 $(BUILD_DIR)/fat_part.img
	@dd if=$(BUILD_DIR)/fat_part.img of=$@ bs=512 seek=5 conv=notrunc status=none
	@mcopy -i $(BUILD_DIR)/fat_part.img $(KERNEL_BIN) ::KERNEL.BIN
	# Build full image: MBR + bootloader + FAT16 partition
	@$(DD) if=/dev/zero of=$@ bs=512 count=65536 status=none
	@$(DD) if=$(MBR_BIN) of=$@ bs=512 count=1 conv=notrunc status=none
	@echo "  -> MBR записан в сектор 0"
	@$(DD) if=$(BOOT_BIN) of=$@ bs=512 seek=1 conv=notrunc status=none
	@echo "  -> Загрузчик записан в сектора 1-4"
	@$(DD) if=$(BUILD_DIR)/fat_part.img of=$@ bs=512 seek=5 conv=notrunc status=none
	@echo "  -> FAT16 partition (KERNEL.BIN) записано начиная с LBA 5"
	@echo "Образ диска создан: $@"

# Ensure build directory exists
$(BUILD_DIR):
	@mkdir -p $@ $(BOOT_DIR) $(KERNEL_DIR)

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
	@echo "  all, build, image - Собрать ядро и создать образ дискеты (default)"
	@echo "  run, qemu         - Собрать и запустить в QEMU (GTK)"
	@echo "  run-headless      - Запуск без дисплея с debugcon в stdio"
	@echo "  test-rtc, test-rtc-format, test-rtc-format-gnu, test-fs - Тесты"
	@echo "  test-status       - Проверка панели и date в QEMU"
	@echo "  clean             - Удалить артефакты сборки"
	@echo "  help              - Эта справка"
	@echo ""
	@echo "Output:"
	@echo "  $(DISK_IMG) - Загрузочный образ дискеты (1.44 МБ)"
	@echo "  $(KERNEL_ELF) - Ядро ELF с символами (для отладки)"
	@echo "  $(KERNEL_BIN) - Плоский бинарник ядра"
