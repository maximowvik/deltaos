# deltaos Makefile (x86_64 long mode)
# Собирает загрузочный образ BIOS-диска с разделом exFAT (`make`)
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
# в те же места). Программы — отдельные ELF, в ядро не линкуются.
# Унифицированный контракт (подробно — Documents/PROGRAMS.md):
#   programs/common/      общие crt0.S, program.ld, libdelta.* (не программа)
#   programs/<name>/      исходники программы: все *.c/*.S/*.s в корне каталога
#                         + необязательно extra_sources.txt (доп. исходники
#                         от корня репозитория), program.ld, crt0.S, libdelta.c
#   programs/<name>.elf   собранная программа ИЛИ готовый ELF, положенный
#                         вручную; в любом случае копируется на диск в
#                         /programs/<name>.elf (см. $(DISK_IMG) и $(ALL_PROGRAM_ELFS)).
PROGRAMS_DIR    := $(MAKEFILE_DIR)/programs
PROG_COMMON_DIR := $(PROGRAMS_DIR)/common
PROG_BUILD_DIR  := $(BUILD_DIR)/programs
CFDISK_ELF      := $(PROGRAMS_DIR)/cfdisk.elf

# --- musl (порт libc для DeltaOS) --------------------------------------------
MUSL_DIR        := $(BUILD_DIR)/musl
MUSL_INC        := $(MUSL_DIR)/install/include
MUSL_LIB_DIR    := $(MUSL_DIR)/install/lib
MUSL_LIBC       := $(MUSL_LIB_DIR)/libc.a
MUSL_CRT1       := $(MUSL_LIB_DIR)/crt1.o
MUSL_STAMP      := $(MUSL_DIR)/.built
MUSL_PORT_FILES := $(shell find $(SRC_DIR)/system/musl/port -type f 2>/dev/null)

# --- Автопоиск программ и общие объекты -------------------------------------
# extra_sources.txt: по одному пути от корня репозитория на строку,
# строки-комментарии (#...) и пустые строки игнорируются.
program_extra_raw = $(if $(wildcard $(PROGRAMS_DIR)/$(1)/extra_sources.txt),$(shell sed -e 's/\#.*//' -e '/^[[:space:]]*$$/d' $(PROGRAMS_DIR)/$(1)/extra_sources.txt | tr -d '\r'))
program_extra_srcs = $(addprefix $(SRC_DIR)/,$(call program_extra_raw,$(1)))
program_srcs = $(sort $(wildcard $(PROGRAMS_DIR)/$(1)/*.c) $(wildcard $(PROGRAMS_DIR)/$(1)/*.S) $(wildcard $(PROGRAMS_DIR)/$(1)/*.s) $(call program_extra_srcs,$(1)))
program_objs = $(foreach s,$(call program_srcs,$(1)),$(PROG_BUILD_DIR)/$(1)/$(basename $(notdir $(s))).o)
program_ldscript = $(if $(wildcard $(PROGRAMS_DIR)/$(1)/program.ld),$(PROGRAMS_DIR)/$(1)/program.ld,$(PROG_COMMON_DIR)/program.ld)
# Общие объекты: crt0 + libdelta + deltaipc + string.c (memcpy/memset/strlen/...),
# если программа не заменяет их своими crt0.S/libdelta.c/deltaipc.c/string.c.
program_common_objs = $(if $(wildcard $(PROGRAMS_DIR)/$(1)/crt0.S),,$(if $(filter $(1),$(MUSL_PROGRAMS)),,$(PROG_BUILD_DIR)/common/crt0.o)) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/libdelta.c),,$(PROG_BUILD_DIR)/common/libdelta.o) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/deltaipc.c),,$(PROG_BUILD_DIR)/common/deltaipc.o) $(PROG_BUILD_DIR)/common/delta_media_decoder_client.o $(PROG_BUILD_DIR)/common/deltagfx.o $(PROG_BUILD_DIR)/common/deltagfx_render.o $(if $(wildcard $(PROGRAMS_DIR)/$(1)/deltaway.c),,$(PROG_BUILD_DIR)/common/deltaway.o) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/deltaway_drm.c),,$(PROG_BUILD_DIR)/common/deltaway_drm.o) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/dinput.c),,$(PROG_BUILD_DIR)/common/dinput.o) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/dsys.c),,$(PROG_BUILD_DIR)/common/dsys.o) $(if $(wildcard $(PROGRAMS_DIR)/$(1)/meteorit_bus.c),,$(PROG_BUILD_DIR)/common/meteorit_bus.o) $(if $(filter $(1),$(MUSL_PROGRAMS)),,$(if $(filter string.o,$(notdir $(call program_objs,$(1)))),,$(PROG_BUILD_DIR)/common/string.o))
PROG_ALL_DIRS    := $(filter-out $(PROG_COMMON_DIR)/,$(sort $(dir $(wildcard $(PROGRAMS_DIR)/*/))))
PROGRAM_NAMES    := $(filter-out meteorit-files,$(sort $(foreach d,$(PROG_ALL_DIRS),$(if $(wildcard $(d)*.c $(d)*.S $(d)*.s),$(notdir $(patsubst %/,%,$(d)))))))
# Все пользовательские программы (включая meteorit/deltaInit/decoders-*)
# собираются с musl CRT и libc.a.
MUSL_PROGRAMS    := $(PROGRAM_NAMES)
# Системные артефакты живут в system/: bin/ (ELF), services/ (сервисы),
# lib/ (библиотеки *.dlib). Пользовательские программы остаются в programs/.
SYSTEM_OUT_DIR := $(SRC_DIR)/system
SYSTEM_BIN_OUT := $(SYSTEM_OUT_DIR)/bin
SYSTEM_SHELL_OUT := $(SYSTEM_BIN_OUT)/shell
SYSTEM_SERVICES_OUT := $(SYSTEM_OUT_DIR)/services
SYSTEM_LIB_OUT := $(SYSTEM_OUT_DIR)/lib
SYSTEM_METEORIT_BIN_OUT := $(SYSTEM_BIN_OUT)/meteorit
SYSTEM_DECODERS_BIN_OUT := $(SYSTEM_BIN_OUT)/decoders
SYSTEM_APPS_BIN_OUT := $(SYSTEM_BIN_OUT)/apps
METEORIT_BIN_NAMES := meteorit-wm meteorit-shell meteorit-shell-sound meteorit-widgets meteoritGL meteoritVulkan meteorit-power-dialog meteorit-wm-dialogs meteorit_bench meteorit-audio meteorit-audio-decoder meteorit-palette meteorit-sound meteorit-player meteorit-viewer
DECODER_PROGRAM_NAMES := decoders-ico decoders-jpg decoders-png decoders-svg
APP_PROGRAM_NAMES := notepad filemanager
RELOCATED_PROGRAM_NAMES := $(METEORIT_BIN_NAMES) $(DECODER_PROGRAM_NAMES) $(APP_PROGRAM_NAMES)
define program_bin_rel
$(if $(filter $(METEORIT_BIN_NAMES),$(1)),meteorit/$(1).elf,$(if $(filter $(DECODER_PROGRAM_NAMES),$(1)),decoders/$(1).elf,apps/$(1).elf))
endef
SHELL_PROGRAM_NAMES := delta_removable_devices
define program_elf_path
$(if $(filter meteorit-compositor,$(1)),$(SYSTEM_SERVICES_OUT)/meteorit-compositor/$(1).elf,$(if $(filter meteoritd,$(1)),$(SYSTEM_SERVICES_OUT)/meteoritd/$(1).elf,$(if $(filter compositor,$(1)),$(SYSTEM_SERVICES_OUT)/compositor/$(1).elf,$(if $(filter $(RELOCATED_PROGRAM_NAMES),$(1)),$(SYSTEM_BIN_OUT)/$(call program_bin_rel,$(1)),$(if $(filter $(SHELL_PROGRAM_NAMES),$(1)),$(SYSTEM_SHELL_OUT)/$(1).elf,$(if $(filter deltaos_comand_line_interpretator cmd env-desktop deltainit delta-driver log_system delta-debug,$(1)),$(SYSTEM_BIN_OUT)/$(1).elf,$(PROGRAMS_DIR)/$(1).elf))))))
endef
BUILT_PROGRAM_ELFS    := $(foreach p,$(PROGRAM_NAMES),$(call program_elf_path,$(p)))
PREBUILT_PROGRAM_ELFS := $(filter-out $(PROGRAMS_DIR)/deltaos_comand_line_interpretator.elf $(PROGRAMS_DIR)/cmd.elf $(PROGRAMS_DIR)/env-desktop.elf $(PROGRAMS_DIR)/meteorit-wm.elf $(PROGRAMS_DIR)/meteorit-shell.elf $(PROGRAMS_DIR)/meteorit-widgets.elf $(PROGRAMS_DIR)/meteoritGL.elf $(PROGRAMS_DIR)/meteoritVulkan.elf $(PROGRAMS_DIR)/delta_removable_devices.elf $(PROGRAMS_DIR)/deltainit.elf $(PROGRAMS_DIR)/delta-driver.elf $(PROGRAMS_DIR)/compositor.elf $(PROGRAMS_DIR)/meteorit-compositor.elf $(PROGRAMS_DIR)/meteoritd.elf $(PROGRAMS_DIR)/meteorit-files.elf $(PROGRAMS_DIR)/notepad.elf $(PROGRAMS_DIR)/decoders-ico.elf $(PROGRAMS_DIR)/decoders-jpg.elf $(PROGRAMS_DIR)/decoders-png.elf $(PROGRAMS_DIR)/decoders-svg.elf $(PROGRAMS_DIR)/meteorit-power-dialog.elf $(PROGRAMS_DIR)/meteorit-wm-dialogs.elf $(PROGRAMS_DIR)/meteorit_bench.elf,$(sort $(wildcard $(PROGRAMS_DIR)/*.elf)))
ALL_PROGRAM_ELFS      := $(sort $(BUILT_PROGRAM_ELFS) $(PREBUILT_PROGRAM_ELFS))
SYSTEM_INTERPRETER_ELF := $(call program_elf_path,deltaos_comand_line_interpretator)
SYSTEM_CMD_ELF := $(call program_elf_path,cmd)
SYSTEM_METEORIT_WM_ELF := $(call program_elf_path,meteorit-wm)
SYSTEM_METEORIT_SHELL_ELF := $(call program_elf_path,meteorit-shell)
SYSTEM_METEORIT_WIDGETS_ELF := $(call program_elf_path,meteorit-widgets)
SYSTEM_METEORIT_GL_ELF := $(call program_elf_path,meteoritGL)
SYSTEM_METEORIT_VULKAN_ELF := $(call program_elf_path,meteoritVulkan)
SYSTEM_REMOVABLE_DEVICES_ELF := $(call program_elf_path,delta_removable_devices)
SYSTEM_ENV_DESKTOP_ELF := $(call program_elf_path,env-desktop)
SYSTEM_INIT_ELF := $(call program_elf_path,deltainit)
SYSTEM_DRIVER_ELF := $(call program_elf_path,delta-driver)
SYSTEM_LOG_SYSTEM_ELF := $(call program_elf_path,log_system)
SYSTEM_DEBUG_ELF := $(call program_elf_path,delta-debug)
SYSTEM_COMPOSITOR_ELF := $(call program_elf_path,compositor)
SYSTEM_COMPOSITOR_SRC_DIR := $(SRC_DIR)/drivers/system/compositor
SYSTEM_COMPOSITOR_BUILD_DIR := $(BUILD_DIR)/system/services/compositor
SYSTEM_COMPOSITOR_DRV := $(SYSTEM_COMPOSITOR_BUILD_DIR)/compositor.drv
SYSTEM_COMPOSITOR_DSYS := $(SYSTEM_COMPOSITOR_BUILD_DIR)/compositor.dsys
SYSTEM_COMPOSITOR_STAMP := $(SYSTEM_COMPOSITOR_BUILD_DIR)/package.stamp
ETC_DRIVERS_CONF := $(SRC_DIR)/etc/drivers.conf
ETC_DTTY_CONF := $(SRC_DIR)/etc/dtty.conf
ETC_WM_CSS := $(SRC_DIR)/etc/wm.css
ETC_THEME_CONF := $(SRC_DIR)/etc/theme.conf
ETC_SERVICES_DIR := $(SRC_DIR)/etc/services
ETC_SERVICES := $(sort $(wildcard $(ETC_SERVICES_DIR)/*.link))
ETC_START_MENU_DIR := $(SRC_DIR)/etc/start_menu
ETC_START_MENU := $(sort $(wildcard $(ETC_START_MENU_DIR)/*.link))
SYSTEM_FONTS_DIR := $(SRC_DIR)/assets/fonts
SYSTEM_FONTS := $(SYSTEM_FONTS_DIR)/latin.dfnt $(SYSTEM_FONTS_DIR)/cyrillic.dfnt $(SYSTEM_FONTS_DIR)/symbols.dfnt $(SYSTEM_FONTS_DIR)/emoji.dfnt
SYSTEM_AUDIO_DIR := $(SRC_DIR)/system/resources/audio
SYSTEM_AUDIO_FILES := $(sort $(shell find $(SYSTEM_AUDIO_DIR) -type f 2>/dev/null))
SYSTEM_ICONS_DIR := $(SRC_DIR)/system/resources/icons
# Имена с пробелами/двоеточиями нельзя безопасно передавать в prerequisites make
# и циклы for без дополнительного экранирования — исключаем их из списка образа.
SYSTEM_ICONS_FILES := $(shell find $(SYSTEM_ICONS_DIR) -maxdepth 1 -type f ! -name '* *' ! -name '*:*' -print 2>/dev/null | sort)
SYSTEM_CURSOR_DIR := $(SRC_DIR)/system/resources/cursors
SYSTEM_CURSOR_FILES := $(sort $(shell find $(SYSTEM_CURSOR_DIR) -type f 2>/dev/null))
SYSTEM_RES_FONTS_DIR := $(SRC_DIR)/system/resources/fonts
SYSTEM_RES_FONTS := $(sort $(wildcard $(SYSTEM_RES_FONTS_DIR)/*))
SYSTEM_LANGUAGE_DIR := $(SRC_DIR)/system/resources/language
SYSTEM_LANGUAGE_FILES := $(sort $(wildcard $(SYSTEM_LANGUAGE_DIR)/*))
SYSTEM_METEORIT_SRC := $(SRC_DIR)/system/meteorit
SYSTEM_METEORIT_GL_SRC := $(SRC_DIR)/system/meteorit-gl
SYSTEM_METEORIT_VULKAN_SRC := $(SRC_DIR)/system/meteorit-vulkan
SYSTEM_METEORIT_DIR := $(BUILD_DIR)/system
SYSTEM_METEORIT_BUILD := $(BUILD_DIR)/meteorit
SYSTEM_METEORIT_LIB := $(SYSTEM_LIB_OUT)/libmeteorit.dlib
SYSTEM_GRAPHICS_LIB := $(SYSTEM_LIB_OUT)/libGL.dlib
SYSTEM_METEORIT_GL_LIB := $(SYSTEM_LIB_OUT)/libmeteorit-gl.dlib
SYSTEM_METEORIT_VULKAN_LIB := $(SYSTEM_LIB_OUT)/libmeteorit-vulkan.dlib
SYSTEM_METEORIT_STAMP := $(SYSTEM_METEORIT_DIR)/.meteorit.stamp
SYSTEM_METEORIT_OBJS := $(SYSTEM_METEORIT_BUILD)/dgl.o $(SYSTEM_METEORIT_BUILD)/llvmpipe.o $(SYSTEM_METEORIT_BUILD)/glu.o $(SYSTEM_METEORIT_BUILD)/res_font.o $(SYSTEM_METEORIT_BUILD)/virgl.o $(SYSTEM_METEORIT_BUILD)/meteorit.o $(SYSTEM_METEORIT_BUILD)/meteorit_client.o $(SYSTEM_METEORIT_BUILD)/mgl.o $(SYSTEM_METEORIT_BUILD)/delta_mem.o $(SYSTEM_METEORIT_BUILD)/delta_mem_os.o $(SYSTEM_METEORIT_BUILD)/compute.o $(SYSTEM_METEORIT_BUILD)/backend.o
SYSTEM_METEORIT_COMPOSITOR_ELF := $(call program_elf_path,meteorit-compositor)
SYSTEM_METEORITD_ELF := $(SYSTEM_METEORIT_COMPOSITOR_ELF)
SYSTEM_METEORITD_DIR := $(BUILD_DIR)/system/services/meteoritd
SYSTEM_METEORITD_STAMP := $(SYSTEM_METEORITD_DIR)/package.stamp
USER_PROGRAM_ELFS := $(filter-out $(SYSTEM_INTERPRETER_ELF) $(SYSTEM_CMD_ELF) $(SYSTEM_METEORIT_WM_ELF) $(SYSTEM_METEORIT_SHELL_ELF) $(SYSTEM_METEORIT_WIDGETS_ELF) $(SYSTEM_METEORIT_GL_ELF) $(SYSTEM_METEORIT_VULKAN_ELF) $(SYSTEM_REMOVABLE_DEVICES_ELF) $(SYSTEM_ENV_DESKTOP_ELF) $(SYSTEM_INIT_ELF) $(SYSTEM_DRIVER_ELF) $(SYSTEM_LOG_SYSTEM_ELF) $(SYSTEM_DEBUG_ELF) $(SYSTEM_COMPOSITOR_ELF) $(SYSTEM_METEORIT_COMPOSITOR_ELF),$(ALL_PROGRAM_ELFS))

# Внешние пакеты драйверов (2.3.2): исходники в drivers/<class>/<name>/ с
# driver_manifest.json, либо тестовые в tests/drivers/<name>/. Каждый собирается в
# <name>.drv и укладывается в /system/drivers/<name>/ на системном диске.
DRIVERS_SRC_DIR := $(SRC_DIR)/drivers
DRIVER_BUILD_DIR := $(BUILD_DIR)/drivers
DRIVER_SDK_DIR := $(SRC_DIR)/drivers/common
DRIVER_ENTRY_O := $(DRIVER_BUILD_DIR)/common/driver_entry.o
SYSTEM_DRIVER_MANIFESTS := $(sort $(wildcard $(DRIVERS_SRC_DIR)/*/*/driver_manifest.json))
SYSTEM_DRIVER_TARGETS := $(foreach m,$(SYSTEM_DRIVER_MANIFESTS),$(BUILD_DIR)/system/drivers/$(notdir $(patsubst %/,%,$(dir $(m))))/package.stamp)
TEST_DRIVER_MANIFESTS := $(sort $(wildcard $(SRC_DIR)/tests/drivers/*/driver_manifest.json))
TEST_DRIVER_TARGETS := $(foreach m,$(TEST_DRIVER_MANIFESTS),$(BUILD_DIR)/test-drivers/$(notdir $(patsubst %/,%,$(dir $(m))))/package.stamp)

# Tools
NASM         := nasm
HOSTCC       ?= gcc
CC           := gcc
LD           := ld
OBJCOPY      := objcopy
AR           := ar
DD           := dd
QEMU         := qemu-system-x86_64
QEMU_MEM     ?= 4096
PYTHON       := python3
GDB          := gdb

# NASM flags
NASM_BIN_FLAGS  := -f bin
NASM_ELF_FLAGS  := -f elf64

# Доп. флаги для тестовых сборок (например, инъекция отказа AP).
EXTRA_CFLAGS ?=

# Доп. флаги для host-тестов (например, санитайзеры в CI: -fsanitize=address,undefined).
HOST_CFLAGS ?=

# GCC flags for 64-bit freestanding kernel (long mode, link at 0x10000)
CFLAGS       := -m64 -ffreestanding -nostdlib -Os \
                -mno-sse -mno-sse2 -mno-mmx -msoft-float -mno-red-zone \
                -fomit-frame-pointer -fno-stack-protector \
                -fno-asynchronous-unwind-tables -fno-pie -fno-pic -ffunction-sections -fdata-sections \
                -Wall -Wextra $(EXTRA_CFLAGS) \
                -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/kernel

# LD flags for 64-bit kernel (link at 0x10000)
LDFLAGS      := -m elf_x86_64 --gc-sections -T $(SRC_DIR)/kernel/kernel.ld

# Флаги пользовательских ELF-программ (programs/): тот же freestanding
# набор, но без PIE/PIC — образ линкуется по фиксированному адресу
# 0x400000 (programs/common/program.ld, или свой program.ld программы)
# и загружается kernel/elf.c. Каталог самой программы добавляется
# через -I в правилах объектов ниже (см. OBJECT_RULE).
PROG_CFLAGS  := -m64 -ffreestanding -nostdlib -Os \
                -msse -msse2 -mno-mmx -mno-red-zone -msoft-float \
                -fomit-frame-pointer -fno-stack-protector \
                -fno-asynchronous-unwind-tables -fno-pie -fno-pic \
                -fcf-protection=none -ffunction-sections -fdata-sections \
                -Wall -Wextra \
                -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/drivers/filesystem \
                -I$(SRC_DIR)/drivers/filesystem/fatfs -I$(SRC_DIR)/drivers/filesystem/ntfs/shim \
                -I$(SRC_DIR)/drivers/common -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit -I$(SRC_DIR)/system/meteorit-gl/include -I$(SRC_DIR)/system/meteorit-vulkan/include -I$(SRC_DIR)/system/meteorit2d/include -I$(SRC_DIR)/system/meteorit-gui/include -I$(SRC_DIR)/system/meteorit-tui/include -I$(SRC_DIR)/system/meterorit-widgets/include -I$(SRC_DIR)/system/deltaMediaDecoder/include -I$(SRC_DIR)/system/meteorit-audio/include -I$(SRC_DIR)/system/meteorit-palette/include -I$(MUSL_INC) -I$(PROG_COMMON_DIR) -DDELTA_NTFS_DRIVER -DDELTAOS_USE_MUSL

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
QEMU_FLAGS   := -m $(QEMU_MEM) -display gtk -vga std $(QEMU_FLAGS_EXTRA)

# Образ диска: MBR, затем exFAT; загрузчик и ядро лежат в /system.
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
VBR_ASM        := $(BOOT_INC_DIR)exfat_vbr.asm
FAT32_ASM      := $(BOOT_INC_DIR)exfat.asm
BOOTLOADER_ASM := $(BOOT_INC_DIR)bootloader.asm
BOOT_COMMON    := $(addprefix $(BOOT_INC_DIR),layout.inc disk.asm print.asm)
FAT32_EXT_FLAGS := -DFAT32_EXT_SECTOR=$(FAT32_EXT_SECTOR) -DFAT32_EXT_SECTORS=$(FAT32_EXT_SECTORS)

ENTRY_ASM      := $(SRC_DIR)/kernel/entry.asm
KERNEL_C       := $(SRC_DIR)/kernel/kernel.c
SHELL_C        := $(SRC_DIR)/kernel/shell.c
SELFTEST_C     := $(SRC_DIR)/kernel/selftest.c
VGA_C          := $(SRC_DIR)/drivers/video/vga.c
POWER_C        := $(SRC_DIR)/drivers/system/power.c
ACPI_C         := $(SRC_DIR)/drivers/acpi/acpi.c
VBE_C          ?= $(SRC_DIR)/kernel/vbe.c
VBE_TRAMP_ASM  ?= $(SRC_DIR)/kernel/vbe_tramp.asm
RTC_C          := $(SRC_DIR)/drivers/rtc/rtc.c
RTC_FORMAT_C   := $(SRC_DIR)/kernel/rtc_format.c
PRINTK_C       := $(SRC_DIR)/kernel/printk.c
BSOD_C         := $(SRC_DIR)/kernel/bsod.c
CPU_C          := $(SRC_DIR)/kernel/cpu.c
STATUS_C       := $(SRC_DIR)/kernel/status.c
SCHED_C        := $(SRC_DIR)/kernel/sched.c
SCHED_ASM      := $(SRC_DIR)/kernel/sched_asm.S
RUNTIME_STACK_SRC := $(SRC_DIR)/kernel/runtime_stack.c
RUNTIME_STACK_ASM := $(SRC_DIR)/kernel/runtime_stack_asm.S
SMP_C          := $(SRC_DIR)/kernel/smp.c
PERCPU_C       := $(SRC_DIR)/kernel/percpu.c
LAPIC_C        := $(SRC_DIR)/kernel/lapic.c
IOAPIC_C       := $(SRC_DIR)/kernel/ioapic.c
AP_C           := $(SRC_DIR)/kernel/ap.c
AP_TRAMP_ASM   := $(SRC_DIR)/kernel/ap_tramp.asm
PROCESS_C      := $(SRC_DIR)/kernel/process.c
THREAD_C       := $(SRC_DIR)/kernel/thread.c
IPC_C          := $(SRC_DIR)/kernel/ipc.c
VFS_C          := $(SRC_DIR)/drivers/filesystem/vfs.c
PS2_C          := $(SRC_DIR)/drivers/input/keyboard/ps2.c
KB_C           := $(SRC_DIR)/drivers/input/keyboard/keyboard.c
USB_UHCI_C     := $(SRC_DIR)/drivers/usb/uhci.c
USB_KBD_C      := $(SRC_DIR)/drivers/usb/usb_keyboard.c
MOUSE_C        := $(SRC_DIR)/drivers/input/mouse/ps2_mouse.c

# Object files
MBR_BIN        := $(BUILD_DIR)/mbr.bin
VBR_BIN        := $(BUILD_DIR)/exfat_vbr.bin
FAT32_BIN      := $(BUILD_DIR)/exfat.bin
EXFATFS_BIN    := $(BUILD_DIR)/exfatfs
BOOT_BIN       := $(BUILD_DIR)/boot.bin
ENTRY_O        := $(KERNEL_DIR)/entry.o
KERNEL_O       := $(KERNEL_DIR)/kernel.o
SHELL_O        := $(KERNEL_DIR)/shell.o
SELFTEST_O     := $(KERNEL_DIR)/selftest.o
VGA_O          := $(KERNEL_DIR)/vga.o
BOOTCONSOLE_O := $(KERNEL_DIR)/bootconsole.o
VT_O           := $(KERNEL_DIR)/vt.o
FONT_O         := $(KERNEL_DIR)/font.o
POWER_O        := $(KERNEL_DIR)/power.o
SHUTDOWN_O     := $(KERNEL_DIR)/shutdown.o
ACPI_O         := $(KERNEL_DIR)/acpi.o
RTC_O          := $(KERNEL_DIR)/rtc.o
RTC_FORMAT_O   := $(KERNEL_DIR)/rtc_format.o
PRINTK_O       := $(KERNEL_DIR)/printk.o
BSOD_O         := $(KERNEL_DIR)/bsod.o
VBE_O          := $(KERNEL_DIR)/vbe.o
VBE_TRAMP_BIN  := $(KERNEL_DIR)/vbe_tramp.bin
VBE_TRAMP_O    := $(KERNEL_DIR)/vbe_tramp.o
CPU_O          := $(KERNEL_DIR)/cpu.o
CACHE_O        := $(KERNEL_DIR)/cache.o
GDT_O          := $(KERNEL_DIR)/gdt.o
TSS_O          := $(KERNEL_DIR)/tss.o
KSTACK_O       := $(KERNEL_DIR)/kstack.o
STATUS_O       := $(KERNEL_DIR)/status.o
SCHED_O        := $(KERNEL_DIR)/sched.o
SCHED_ASM_O    := $(KERNEL_DIR)/sched_asm.o
RUNTIME_STACK_O := $(KERNEL_DIR)/runtime_stack.o
RUNTIME_STACK_ASM_O := $(KERNEL_DIR)/runtime_stack_asm.o
RINGPOLICY_O   := $(KERNEL_DIR)/ringpolicy.o
SMP_O          := $(KERNEL_DIR)/smp.o
PERCPU_O       := $(KERNEL_DIR)/percpu.o
LAPIC_O        := $(KERNEL_DIR)/lapic.o
IOAPIC_O       := $(KERNEL_DIR)/ioapic.o
AP_O           := $(KERNEL_DIR)/ap.o
AP_TRAMP_BIN   := $(KERNEL_DIR)/ap_tramp.bin
AP_TRAMP_O     := $(KERNEL_DIR)/ap_tramp.o
PROCESS_O      := $(KERNEL_DIR)/process.o
THREAD_O       := $(KERNEL_DIR)/thread.o
IPC_O          := $(KERNEL_DIR)/ipc.o
DRIVER_O       := $(KERNEL_DIR)/driver.o
HAL_O          := $(KERNEL_DIR)/hal.o
USRDRV_O       := $(KERNEL_DIR)/usrdrv.o
LCOMPAT_O      := $(KERNEL_DIR)/lcompat.o
LCOMPAT_TYPES_O := $(KERNEL_DIR)/lcompat_types.o
DRM_O          := $(KERNEL_DIR)/drm.o
DRM_WM_O       := $(KERNEL_DIR)/drm_wm.o
DRM_GFX_O      := $(KERNEL_DIR)/drm_gfx.o
DELTAGFX_O     := $(KERNEL_DIR)/deltagfx.o
DRM_LEASE_O    := $(KERNEL_DIR)/drm_lease.o
DRM_FENCE_O    := $(KERNEL_DIR)/drm_fence.o
DRIVER_EVENT_O := $(KERNEL_DIR)/driver_event.o
PERF_O         := $(KERNEL_DIR)/meteorit_perf.o
INPUT_O        := $(KERNEL_DIR)/input.o
DRIVERPKG_PARSE_O := $(KERNEL_DIR)/driverpkg_parse.o
DRIVERPKG_O     := $(KERNEL_DIR)/driverpkg.o
VFS_O          := $(KERNEL_DIR)/vfs.o
DEVFS_O        := $(KERNEL_DIR)/devfs.o
PS2_O          := $(KERNEL_DIR)/ps2.o
KB_O           := $(KERNEL_DIR)/keyboard.o
USB_UHCI_O     := $(KERNEL_DIR)/uhci.o
USB_KBD_O      := $(KERNEL_DIR)/usb_keyboard.o
MOUSE_O        := $(KERNEL_DIR)/ps2_mouse.o

KERNEL_ELF     := $(KERNEL_DIR)/kernel.elf
KERNEL_BIN     := $(KERNEL_DIR)/kernel.bin
DISK_IMG       := $(BUILD_DIR)/simple_disk.img
BOOT_DRIVE     := -drive 'file=$(DISK_IMG),format=raw,if=ide,index=0' -boot order=c

# ISO-образ: ISO9660 + El Torito (BIOS, no-emulation), собирается
# tools/make_iso.py (только python3, xorriso не нужен). Загрузочный образ
# для CD — boot/iso_boot.asm, ядро в ISO лежит файлом KERNEL.BIN;1.
ISO_BOOT_BIN   := $(BUILD_DIR)/iso_boot.bin
ISO_IMG        := $(BUILD_DIR)/deltaos.iso
# EFI-секция гибридного ISO: маленький ESP-образ (16 МиБ FAT16) для
# загрузки с CD из UEFI; собирается только при наличии clang/lld-link.
ISO_EFI_IMG    := $(BUILD_DIR)/efi_boot.img

# UEFI-образ: ESP (FAT32) с \EFI\BOOT\BOOTX64.EFI и \system\KERNEL.BIN.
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

# Гибридный ISO с EFI-секцией El Torito собирается лишь когда есть
# clang/lld-link (иначе BOOTX64.EFI не собрать): без них `make iso`
# остаётся чисто BIOS-образом, как раньше.
HAVE_EFI_TOOLS := $(shell command -v $(CLANG_EFI) >/dev/null 2>&1 && command -v $(LLD_LINK) >/dev/null 2>&1 && echo yes)
ifeq ($(HAVE_EFI_TOOLS),yes)
ISO_EFI_PREREQ   := $(ISO_EFI_IMG)
ISO_EFI_OPT      := --efi-image "$(ISO_EFI_IMG)"
ISO_EFI_BOOT_OPT := --system-boot-file "BOOTX64.EFI=$(EFI_APP)"
else
ISO_EFI_PREREQ   :=
ISO_EFI_OPT      :=
ISO_EFI_BOOT_OPT :=
endif

# Freestanding string helpers for the kernel are taken from musl instead of
# the private fatfs/string.c implementation.  These sources only use compiler
# primitives and local musl headers; no libc runtime/TLS is linked into kernel.
KERNEL_MUSL_STRING_SRCS := \
                  $(SRC_DIR)/third_party/musl/src/string/memcpy.c \
                  $(SRC_DIR)/third_party/musl/src/string/memmove.c \
                  $(SRC_DIR)/third_party/musl/src/string/memset.c \
                  $(SRC_DIR)/third_party/musl/src/string/memcmp.c \
                  $(SRC_DIR)/third_party/musl/src/string/strlen.c \
                  $(SRC_DIR)/third_party/musl/src/string/strchr.c \
                  $(SRC_DIR)/third_party/musl/src/string/strchrnul.c
KERNEL_MUSL_STRING_OBJS := $(patsubst $(SRC_DIR)/third_party/musl/src/string/%.c,$(KERNEL_DIR)/musl_string_%.o,$(KERNEL_MUSL_STRING_SRCS))

KERNEL_OBJECTS := $(ENTRY_O) $(KERNEL_O) $(SHELL_O) $(SELFTEST_O) $(VGA_O) $(BOOTCONSOLE_O) $(VT_O) $(FONT_O) $(POWER_O) $(SHUTDOWN_O) $(KERNEL_DIR)/irq.o $(KERNEL_DIR)/timer.o $(KERNEL_DIR)/pic.o \
                  $(ACPI_O) $(RTC_O) $(RTC_FORMAT_O) $(STATUS_O) $(PS2_O) $(KB_O) $(MOUSE_O) \
                  $(USB_UHCI_O) $(USB_KBD_O) $(KERNEL_DIR)/ata.o \
                  $(KERNEL_DIR)/pci.o $(KERNEL_DIR)/ahci.o $(KERNEL_DIR)/floppy.o $(KERNEL_DIR)/raid.o \
                  $(KERNEL_DIR)/block.o \
                  $(KERNEL_DIR)/fs.o $(KERNEL_DIR)/fs_ext.o $(KERNEL_DIR)/part.o $(KERNEL_DIR)/ff.o $(KERNEL_DIR)/ffunicode.o \
                  $(KERNEL_DIR)/diskio.o $(KERNEL_DIR)/fatfs_time.o $(KERNEL_MUSL_STRING_OBJS) \
                  $(KERNEL_DIR)/ntfs.o $(KERNEL_DIR)/fshelp.o $(KERNEL_DIR)/grub_shim.o \
                  $(VFS_O) $(DEVFS_O) $(HAL_O) $(USRDRV_O) $(LCOMPAT_O) $(LCOMPAT_TYPES_O) $(DRM_O) $(DRM_WM_O) $(DRM_GFX_O) $(DELTAGFX_O) $(DRM_LEASE_O) $(DRM_FENCE_O) $(DRIVER_EVENT_O) $(PERF_O) $(INPUT_O) $(DRIVERPKG_PARSE_O) $(DRIVERPKG_O) $(KERNEL_DIR)/syscall.o $(KERNEL_DIR)/syscall_common.o $(KERNEL_DIR)/syscall_fs.o $(KERNEL_DIR)/syscall_proc.o \
                  $(KERNEL_DIR)/syscall_thread.o $(KERNEL_DIR)/syscall_ipc.o $(KERNEL_DIR)/syscall_mem.o \
                  $(KERNEL_DIR)/syscall_drv.o $(KERNEL_DIR)/syscall_drm.o $(KERNEL_DIR)/syscall_dmem.o $(KERNEL_DIR)/syscall_asm.o $(KERNEL_DIR)/meteorit_abi.o $(KERNEL_DIR)/delta_mem.o $(KERNEL_DIR)/elf.o $(KERNEL_DIR)/elf_validate.o $(KERNEL_DIR)/elf_load_image.o \
                  $(KERNEL_DIR)/iso9660.o $(KERNEL_DIR)/deltafs.o $(KERNEL_DIR)/deltafs_crypt.o \
                  $(KERNEL_DIR)/idt.o $(KERNEL_DIR)/idt_asm.o $(GDT_O) $(TSS_O) $(KSTACK_O) $(KERNEL_DIR)/panic.o $(KERNEL_DIR)/exceptions.o \
                  $(PRINTK_O) $(BSOD_O) $(VBE_O) $(VBE_TRAMP_O) $(CPU_O) $(CACHE_O) $(SCHED_O) $(SCHED_ASM_O) $(RUNTIME_STACK_O) $(RUNTIME_STACK_ASM_O) $(RINGPOLICY_O) $(SMP_O) $(PERCPU_O) $(LAPIC_O) $(IOAPIC_O) $(AP_O) $(AP_TRAMP_O) $(PROCESS_O) $(THREAD_O) $(IPC_O) $(DRIVER_O) \
                  $(KERNEL_DIR)/physmem.o $(KERNEL_DIR)/vmem.o $(KERNEL_DIR)/heap.o $(KERNEL_DIR)/keyinput.o $(KERNEL_DIR)/rescue.o

# Compiler flags and object lists live here; rebuild objects when they change.
$(KERNEL_OBJECTS): $(MAKEFILE_DIR)/Makefile
$(KERNEL_OBJECTS): $(SRC_DIR)/kernel/smp.h $(SRC_DIR)/kernel/ap.h

$(KERNEL_DIR)/fs.o: $(SRC_DIR)/drivers/filesystem/fs.c $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/filesystem/fatmap.h $(SRC_DIR)/drivers/filesystem/ntfs/ntfs_delta.h $(SRC_DIR)/drivers/filesystem/iso9660.h $(SRC_DIR)/drivers/filesystem/deltafs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -DDELTAFS_KERNEL -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/block.o: $(SRC_DIR)/drivers/filesystem/block.c $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/storage/ata.h $(SRC_DIR)/drivers/storage/ahci.h $(SRC_DIR)/drivers/storage/floppy.h $(SRC_DIR)/drivers/filesystem/raid.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/part.o: $(SRC_DIR)/drivers/filesystem/part.c $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/drivers/filesystem/block.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/fs_ext.o: $(SRC_DIR)/drivers/filesystem/fs_ext.c $(SRC_DIR)/drivers/filesystem/fs_ext.h $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/kernel/fs_rpc.h | $(KERNEL_DIR)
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

$(KERNEL_DIR)/syscall.o: $(SRC_DIR)/kernel/syscall.c $(SRC_DIR)/kernel/syscall_internal.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/ringpolicy.h $(SRC_DIR)/kernel/lcompat.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/devfs.h $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/filesystem/vfs.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/drivers/input/keyboard/ps2.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/syscall_%.o: $(SRC_DIR)/kernel/syscall_%.c $(SRC_DIR)/kernel/syscall_internal.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/sys_fd.h $(SRC_DIR)/kernel/gdt.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(VFS_O): $(VFS_C) $(SRC_DIR)/drivers/filesystem/vfs.h $(SRC_DIR)/drivers/filesystem/fs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(DEVFS_O): $(SRC_DIR)/drivers/filesystem/devfs.c $(SRC_DIR)/drivers/filesystem/devfs.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/vfs.h $(SRC_DIR)/kernel/input.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/syscall_asm.o: $(SRC_DIR)/kernel/syscall_asm.S | $(KERNEL_DIR)
	$(CC) -m64 -c $< -o $@

$(KERNEL_DIR)/elf.o: $(SRC_DIR)/kernel/elf.c $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/elf_validate.h $(SRC_DIR)/drivers/filesystem/fs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/elf_validate.o: $(SRC_DIR)/kernel/elf_validate.c $(SRC_DIR)/kernel/elf_validate.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/elf_load_image.o: $(SRC_DIR)/kernel/elf_load_image.c $(SRC_DIR)/kernel/elf_load_image.h $(SRC_DIR)/kernel/elf_validate.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/vmem.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/idt.o: $(SRC_DIR)/kernel/idt.c $(SRC_DIR)/kernel/idt.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/kernel/irq.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/gdt.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/idt_asm.o: $(SRC_DIR)/kernel/idt_asm.S | $(KERNEL_DIR)
	$(CC) -m64 -c $< -o $@

$(GDT_O): $(SRC_DIR)/kernel/gdt.c $(SRC_DIR)/kernel/gdt.h | $(KERNEL_DIR)
	@echo "🔨 Compiling gdt.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(TSS_O): $(SRC_DIR)/kernel/tss.c $(SRC_DIR)/kernel/tss.h $(SRC_DIR)/kernel/gdt.h | $(KERNEL_DIR)
	@echo "🔨 Compiling tss.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KSTACK_O): $(SRC_DIR)/kernel/kstack.c $(SRC_DIR)/kernel/kstack.h $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	@echo "🔨 Compiling kstack.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/panic.o: $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/panic.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/exceptions.o: $(SRC_DIR)/kernel/exceptions.c $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PRINTK_O): $(PRINTK_C) $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BSOD_O): $(BSOD_C) $(SRC_DIR)/kernel/bsod.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/drivers/rtc/rtc.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/drivers/acpi/acpi.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(VBE_TRAMP_BIN): $(VBE_TRAMP_ASM) | $(KERNEL_DIR)
	$(NASM) -f bin $< -o $@

$(VBE_TRAMP_O): $(VBE_TRAMP_BIN)
	cd $(KERNEL_DIR) && $(LD) -m elf_x86_64 -r -b binary vbe_tramp.bin -o vbe_tramp.o

$(VBE_O): $(VBE_C) $(SRC_DIR)/kernel/vbe.h $(SRC_DIR)/boot/bootinfo.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	@echo "🔨 Compiling vbe.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/physmem.o: $(SRC_DIR)/kernel/physmem.c $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/vmem.o: $(SRC_DIR)/kernel/vmem.c $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/cpu.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/heap.o: $(SRC_DIR)/kernel/heap.c $(SRC_DIR)/kernel/heap.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/rescue.o: $(SRC_DIR)/kernel/rescue.c $(SRC_DIR)/kernel/rescue.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/keyinput.o: $(SRC_DIR)/kernel/keyinput.c $(SRC_DIR)/kernel/keyinput.h $(SRC_DIR)/drivers/input/keyboard/ps2.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/iso9660.o: $(SRC_DIR)/drivers/filesystem/iso9660.c $(SRC_DIR)/drivers/filesystem/iso9660.h $(SRC_DIR)/drivers/filesystem/block.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/deltafs.o: $(SRC_DIR)/drivers/filesystem/deltafs.c $(SRC_DIR)/drivers/filesystem/deltafs.h $(SRC_DIR)/drivers/filesystem/deltafs_crypt.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/deltafs_crypt.o: $(SRC_DIR)/drivers/filesystem/deltafs_crypt.c $(SRC_DIR)/drivers/filesystem/deltafs_crypt.h $(SRC_DIR)/drivers/filesystem/deltafs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(CPU_O): $(CPU_C) $(SRC_DIR)/kernel/cpu.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(CACHE_O): $(SRC_DIR)/kernel/cache.c $(SRC_DIR)/kernel/cache.h $(SRC_DIR)/kernel/cpu.h $(SRC_DIR)/boot/bootinfo.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(SHUTDOWN_O): $(SRC_DIR)/kernel/shutdown.c $(SRC_DIR)/kernel/shutdown.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/driver.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/drivers/acpi/acpi.h $(SRC_DIR)/drivers/system/power.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(SCHED_O): $(SCHED_C) $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/heap.h $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/kernel/kstack.h $(SRC_DIR)/kernel/tss.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(SCHED_ASM_O): $(SCHED_ASM) | $(KERNEL_DIR)
	$(CC) -m64 -c $< -o $@

$(RUNTIME_STACK_O): $(RUNTIME_STACK_SRC) $(SRC_DIR)/kernel/runtime_stack.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(RUNTIME_STACK_ASM_O): $(RUNTIME_STACK_ASM) | $(KERNEL_DIR)
	$(CC) -m64 -c $< -o $@

$(RINGPOLICY_O): $(SRC_DIR)/kernel/ringpolicy.c $(SRC_DIR)/kernel/ringpolicy.h $(SRC_DIR)/kernel/syscall.h | $(KERNEL_DIR)
	@echo "🔨 Compiling ringpolicy.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SMP_O): $(SMP_C) $(SRC_DIR)/kernel/smp.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PERCPU_O): $(PERCPU_C) $(SRC_DIR)/kernel/percpu.h $(SRC_DIR)/kernel/smp.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(LAPIC_O): $(LAPIC_C) $(SRC_DIR)/kernel/lapic.h $(SRC_DIR)/kernel/smp.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(IOAPIC_O): $(IOAPIC_C) $(SRC_DIR)/kernel/ioapic.h $(SRC_DIR)/kernel/smp.h $(SRC_DIR)/kernel/lapic.h $(SRC_DIR)/kernel/irq.h $(SRC_DIR)/kernel/pic.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(AP_O): $(AP_C) $(SRC_DIR)/kernel/ap.h $(SRC_DIR)/kernel/lapic.h $(SRC_DIR)/kernel/percpu.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/physmem.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(AP_TRAMP_BIN): $(AP_TRAMP_ASM) | $(KERNEL_DIR)
	$(NASM) -f bin $< -o $@

$(AP_TRAMP_O): $(AP_TRAMP_BIN)
	cd $(KERNEL_DIR) && $(LD) -m elf_x86_64 -r -b binary ap_tramp.bin -o ap_tramp.o

$(PROCESS_O): $(PROCESS_C) $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/sys_fd.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/thread.h $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/ringpolicy.h $(SRC_DIR)/kernel/gdt.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(THREAD_O): $(THREAD_C) $(SRC_DIR)/kernel/thread.h $(SRC_DIR)/kernel/sched.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(IPC_O): $(IPC_C) $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/physmem.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(DRIVER_O): $(SRC_DIR)/kernel/driver.c $(SRC_DIR)/kernel/driver.h $(SRC_DIR)/drivers/filesystem/devfs.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(HAL_O): $(SRC_DIR)/kernel/hal.c $(SRC_DIR)/kernel/hal.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/drivers/filesystem/devfs.h | $(KERNEL_DIR)
	@echo "🔨 Compiling hal.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(USRDRV_O): $(SRC_DIR)/kernel/usrdrv.c $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/ringpolicy.h $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/bsod.h | $(KERNEL_DIR)
	@echo "🔨 Compiling usrdrv.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(LCOMPAT_O): $(SRC_DIR)/kernel/lcompat.c $(SRC_DIR)/kernel/lcompat.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/hal.h $(SRC_DIR)/kernel/usrdrv.h | $(KERNEL_DIR)
	@echo "🔨 Compiling lcompat.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(LCOMPAT_TYPES_O): $(SRC_DIR)/kernel/lcompat_types.c $(SRC_DIR)/kernel/lcompat_types.h $(SRC_DIR)/kernel/syscall.h | $(KERNEL_DIR)
	@echo "🔨 Compiling lcompat_types.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRM_O): $(SRC_DIR)/kernel/drm.c $(SRC_DIR)/kernel/drm.h $(SRC_DIR)/kernel/drm_wm.h $(SRC_DIR)/kernel/drm_rpc.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	@echo "🔨 Compiling drm.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(INPUT_O): $(SRC_DIR)/kernel/input.c $(SRC_DIR)/kernel/input.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/drivers/input/keyboard/keyboard.h $(SRC_DIR)/drivers/input/keyboard/ps2.h $(SRC_DIR)/drivers/input/mouse/mouse.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(DRM_WM_O): $(SRC_DIR)/kernel/drm_wm.c $(SRC_DIR)/kernel/drm_wm.h $(SRC_DIR)/kernel/drm.h $(SRC_DIR)/kernel/drm_gfx.h $(SRC_DIR)/programs/common/deltagfx.h $(SRC_DIR)/kernel/drm_rpc.h $(SRC_DIR)/kernel/syscall.h | $(KERNEL_DIR)
	@echo "🔨 Compiling drm_wm.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRM_GFX_O): $(SRC_DIR)/kernel/drm_gfx.c $(SRC_DIR)/kernel/drm_gfx.h $(SRC_DIR)/programs/common/deltagfx.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	@echo "🔨 Compiling drm_gfx.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DELTAGFX_O): $(SRC_DIR)/programs/common/deltagfx.c $(SRC_DIR)/programs/common/deltagfx.h | $(KERNEL_DIR)
	@echo "🔨 Compiling deltagfx.c (kernel)..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/meteorit_abi.o: $(SRC_DIR)/kernel/meteorit_abi.c $(SRC_DIR)/kernel/meteorit_abi.h $(SRC_DIR)/system/meteorit/include/meteorit/abi.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/delta_mem.o: $(SRC_DIR)/kernel/delta_mem.c $(SRC_DIR)/kernel/delta_mem.h $(SRC_DIR)/system/meteorit/include/meteorit/memobj.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/syscall_dmem.o: $(SRC_DIR)/kernel/syscall_dmem.c $(SRC_DIR)/kernel/delta_mem.h $(SRC_DIR)/kernel/syscall_internal.h $(SRC_DIR)/system/meteorit/include/meteorit/memobj.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PERF_O): $(SRC_DIR)/kernel/meteorit_perf.c $(SRC_DIR)/kernel/meteorit_perf.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	@echo "🔨 Compiling meteorit_perf.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRM_LEASE_O): $(SRC_DIR)/kernel/drm_lease.c $(SRC_DIR)/kernel/drm_lease.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/meteorit_perf.h $(SRC_DIR)/kernel/process.h | $(KERNEL_DIR)
	@echo "🔨 Compiling drm_lease.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRM_FENCE_O): $(SRC_DIR)/kernel/drm_fence.c $(SRC_DIR)/kernel/drm_fence.h $(SRC_DIR)/kernel/drm_lease.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	@echo "🔨 Compiling drm_fence.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRIVER_EVENT_O): $(SRC_DIR)/kernel/driver_event.c $(SRC_DIR)/kernel/driver_event.h $(SRC_DIR)/kernel/drm_lease.h $(SRC_DIR)/kernel/meteorit_perf.h $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	@echo "🔨 Compiling driver_event.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRIVERPKG_PARSE_O): $(SRC_DIR)/kernel/driverpkg_parse.c $(SRC_DIR)/kernel/driverpkg_parse.h $(SRC_DIR)/kernel/syscall.h | $(KERNEL_DIR)
	@echo "🔨 Compiling driverpkg_parse.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(DRIVERPKG_O): $(SRC_DIR)/kernel/driverpkg.c $(SRC_DIR)/kernel/driverpkg.h $(SRC_DIR)/kernel/driverpkg_parse.h $(SRC_DIR)/kernel/lcompat.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/bsod.h $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/kernel/heap.h | $(KERNEL_DIR)
	@echo "🔨 Compiling driverpkg.c..."
	$(CC) $(CFLAGS) -c $< -o $@

# NB: программы из programs/ не часть ядра — это отдельные ELF,
# см. унифицированные правила "Programs" ниже и Documents/PROGRAMS.md.

$(KERNEL_DIR)/ff.o: $(SRC_DIR)/drivers/filesystem/fatfs/ff.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/ffunicode.o: $(SRC_DIR)/drivers/filesystem/fatfs/ffunicode.c $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/diskio.o: $(SRC_DIR)/drivers/filesystem/diskio_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/diskio.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/fatmap.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/fatfs_time.o: $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h $(SRC_DIR)/drivers/rtc/rtc.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/drivers/filesystem/fatfs -c $< -o $@

$(KERNEL_DIR)/musl_string_%.o: $(SRC_DIR)/third_party/musl/src/string/%.c $(MUSL_STAMP) $(MAKEFILE_DIR)/Makefile | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR)/third_party/musl/src/include -I$(MUSL_INC) -c $< -o $@

$(KERNEL_DIR)/ata.o: $(SRC_DIR)/drivers/storage/ata.c $(SRC_DIR)/drivers/storage/ata.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/pci.o: $(SRC_DIR)/drivers/bus/pci.c $(SRC_DIR)/drivers/bus/pci.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/ahci.o: $(SRC_DIR)/drivers/storage/ahci.c $(SRC_DIR)/drivers/storage/ahci.h $(SRC_DIR)/drivers/bus/pci.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/floppy.o: $(SRC_DIR)/drivers/storage/floppy.c $(SRC_DIR)/drivers/storage/floppy.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/raid.o: $(SRC_DIR)/drivers/filesystem/raid.c $(SRC_DIR)/drivers/filesystem/raid.h $(SRC_DIR)/drivers/filesystem/block.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/irq.o: $(SRC_DIR)/kernel/irq.c $(SRC_DIR)/kernel/irq.h $(SRC_DIR)/kernel/sched.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/timer.o: $(SRC_DIR)/kernel/timer.c $(SRC_DIR)/kernel/timer.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_DIR)/pic.o: $(SRC_DIR)/kernel/pic.c $(SRC_DIR)/kernel/pic.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# =============================================================================
# Phony targets
# =============================================================================
.PHONY: all clean run run-debug run-headless run-iso run-iso-headless iso uefi run-uefi run-uefi-headless help \
	test test-host test-qemu test-matrix test-matrix-check test-report static-check docs-check \
	test-dinput test-dsys test-rtc test-rtc-format test-rtc-format-gnu test-fs test-fs-qemu \
	test-vfs test-deltafs test-devfs test-hal test-lcompat test-lcompat-types \
	test-driver-dirs test-driver-pkg test-amd-drivers test-gdt-tss test-driver-entry test-driver-packages \
	test-vbox-drivers test-chipset-qemu test-status test-boot test-iso test-iso-qemu test-mkfs test-uefi test-legacy \
	test-panic test-bsod test-printk test-printk-qemu test-physmem test-physmem-qemu test-vmem test-vmem-qemu test-elf test-syscall \
	test-syscall-qemu \
	test-heap test-heap-qemu test-exceptions test-keyinput test-nano test-iso9660 test-cdrom \
	test-mouse-cursor test-shell-qemu test-shell-commands-qemu test-dtty-qemu test-mc-qemu test-btop-qemu \
	test-page-protection-qemu \
	test-scrollback-qemu test-shell-gl-qemu test-sched test-smp test-percpu test-smp-qemu test-process test-threads test-ipc \
	test-deltaipc test-meteorit-ipc test-meteorit-ipc-fuzz test-wayland test-deltagfx test-deltagfx-golden test-drm-contract test-ringpolicy meteoritd-test test-meteorit-memory \
	test-meteorit-compute test-gpu-contract test-svga3 test-blitter test-meteorit2d test-meteorit-gui \
	test-meterorit-widgets test-meteorit-gl test-meteorit-vulkan test-dgl-host test-drm-render test-client-damage \
	test-meteorit-registry test-delta-fmt test-llvmpipe test-meteorit-sdk test-abi test-meteoritd-qemu \
	test-meteorit-baseline

# Aggregate test targets. Host tests need only GCC/Python; QEMU tests use the
# remaining guest applications and boot/ISO checks.
test: test-host test-qemu

test-host: \
	test-dinput test-dsys test-rtc test-rtc-format test-rtc-format-gnu test-fs \
	test-vfs test-deltafs test-devfs test-hal test-lcompat test-lcompat-types \
	test-driver-dirs test-driver-pkg test-amd-drivers test-gdt-tss test-driver-entry test-driver-packages \
	test-panic test-bsod test-printk test-physmem test-vmem test-elf test-syscall test-heap test-ringpolicy test-sched \
	test-smp test-percpu test-process test-threads test-ipc test-deltaipc test-meteorit-ipc test-meteorit-ipc-fuzz test-wayland test-deltagfx test-deltagfx-golden test-drm-contract \
	test-keyinput test-exceptions test-iso9660 test-mouse-cursor \
	meteoritd-test test-meteorit-memory test-meteorit-compute test-gpu-contract test-svga3 test-meteorit-sdk \
	test-abi test-blitter test-meteorit2d test-meteorit-gui test-meterorit-widgets test-meteorit-gl test-meteorit-vulkan test-dgl-host test-llvmpipe test-drm-render test-client-damage test-meteorit-registry test-delta-fmt

test-qemu: \
	test-boot test-mkfs test-iso test-uefi test-legacy test-printk-qemu \
	test-physmem-qemu test-vmem-qemu test-heap-qemu test-shell-qemu \
	test-shell-commands-qemu test-page-protection-qemu test-syscall-qemu test-dtty-qemu test-scrollback-qemu test-shell-gl-qemu \
	test-cdrom test-status test-fs-qemu test-nano test-mc-qemu test-btop-qemu test-meteoritd-qemu \
	test-chipset-qemu test-smp-qemu

# Единая матрица тестов и раннер (TEST-001; см. Documents/TESTING.md).
# test-report запускает раннер с логами/exit code; TEST_ARGS можно переопределить,
# например: make test-report TEST_ARGS="--type qemu --timeout 1800"
test-matrix:
	$(PYTHON) $(SRC_DIR)/tests/run_tests.py --list

test-matrix-check:
	$(PYTHON) $(SRC_DIR)/tests/run_tests.py --check

test-report:
	$(PYTHON) $(SRC_DIR)/tests/run_tests.py $(TEST_ARGS)

# Статическая проверка синтаксиса Python/shell-скриптов (CI, TEST-002).
static-check:
	$(PYTHON) -m compileall -q tests tools
	@for f in tests/run_*.sh; do sh -n "$$f" || exit 1; done
	@echo "static-check: OK"

# Проверка документации: ссылки, код-блоки, оглавление книги, гомоглифы.
docs-check:
	$(PYTHON) tests/check_docs.py

test-boot:
	$(PYTHON) $(SRC_DIR)/tests/test_boot_fat32_qemu.py

test-mkfs:
	$(PYTHON) $(SRC_DIR)/tests/test_mkfs_qemu.py

test-iso:
	$(PYTHON) $(SRC_DIR)/tests/test_iso_qemu.py

test-iso-qemu: test-iso

test-uefi:
	$(PYTHON) $(SRC_DIR)/tests/test_uefi_qemu.py

test-legacy:
	$(PYTHON) $(SRC_DIR)/tests/test_legacy_qemu.py

test-panic: $(BUILD_DIR)/panic-test
	$<

$(BUILD_DIR)/panic-test: $(SRC_DIR)/tests/test_panic.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/panic.h $(SRC_DIR)/kernel/printk.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_panic.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c -o $@

test-bsod: $(BUILD_DIR)/bsod-test
	$<

$(BUILD_DIR)/bsod-test: $(SRC_DIR)/tests/test_bsod.c $(SRC_DIR)/kernel/bsod.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/bsod.h $(SRC_DIR)/kernel/panic.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/drivers/rtc/rtc.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/acpi/acpi.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DBSOD_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/kernel $(SRC_DIR)/tests/test_bsod.c $(SRC_DIR)/kernel/bsod.c $(SRC_DIR)/kernel/panic.c $(SRC_DIR)/kernel/printk.c -o $@

test-printk: $(BUILD_DIR)/printk-test
	$<

$(BUILD_DIR)/printk-test: $(SRC_DIR)/tests/printk_test.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/printk.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/printk_test.c $(SRC_DIR)/kernel/printk.c -o $@

test-printk-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_printk_qemu.py

test-physmem: $(BUILD_DIR)/physmem-test
	$<

$(BUILD_DIR)/physmem-test: $(SRC_DIR)/tests/test_physmem.c $(SRC_DIR)/kernel/physmem.c $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/boot/bootinfo.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_physmem.c $(SRC_DIR)/kernel/physmem.c -o $@

test-physmem-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_physmem_qemu.py

test-vmem: $(BUILD_DIR)/vmem-test
	$<

$(BUILD_DIR)/vmem-test: $(SRC_DIR)/tests/test_vmem.c $(SRC_DIR)/kernel/vmem.c $(SRC_DIR)/kernel/vmem.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DVM_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_vmem.c $(SRC_DIR)/kernel/vmem.c -o $@

test-vmem-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_vmem_qemu.py

test-elf: $(BUILD_DIR)/elf-test $(BUILD_DIR)/elf-load-test
	$<
	$(BUILD_DIR)/elf-load-test

$(BUILD_DIR)/elf-test: $(SRC_DIR)/tests/test_elf.c $(SRC_DIR)/kernel/elf_validate.c $(SRC_DIR)/kernel/elf_validate.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_elf.c $(SRC_DIR)/kernel/elf_validate.c -o $@

$(BUILD_DIR)/elf-load-test: $(SRC_DIR)/tests/test_elf_load.c $(SRC_DIR)/kernel/elf_load_image.c $(SRC_DIR)/kernel/elf_load_image.h $(SRC_DIR)/kernel/elf_validate.c $(SRC_DIR)/kernel/elf_validate.h $(SRC_DIR)/kernel/vmem.c $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/elf.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DVM_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_elf_load.c $(SRC_DIR)/kernel/elf_load_image.c $(SRC_DIR)/kernel/elf_validate.c $(SRC_DIR)/kernel/vmem.c -o $@

test-syscall: $(BUILD_DIR)/syscall-safe-copy-test
	$(BUILD_DIR)/syscall-safe-copy-test

$(BUILD_DIR)/syscall-safe-copy-test: $(SRC_DIR)/tests/test_syscall_safe_copy.c $(SRC_DIR)/kernel/syscall_common.c $(SRC_DIR)/kernel/ipc.c $(SRC_DIR)/kernel/syscall_internal.h $(SRC_DIR)/kernel/ipc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -Wno-comment -ffunction-sections -fdata-sections -DIPC_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/drivers -I$(SRC_DIR)/kernel $(SRC_DIR)/tests/test_syscall_safe_copy.c $(SRC_DIR)/kernel/syscall_common.c $(SRC_DIR)/kernel/ipc.c -Wl,--gc-sections -o $@

test-page-protection-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_page_protection_qemu.py

test-syscall-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_syscall_abi_qemu.py

test-heap: $(BUILD_DIR)/heap-test
	$<

$(BUILD_DIR)/heap-test: $(SRC_DIR)/tests/test_heap.c $(SRC_DIR)/kernel/heap.c $(SRC_DIR)/kernel/heap.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_heap.c $(SRC_DIR)/kernel/heap.c -o $@

test-heap-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_heap_qemu.py

test-shell-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_shell_qemu.py

test-mouse-cursor:
	$(PYTHON) $(SRC_DIR)/tests/test_mouse_cursor.py

test-shell-commands-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_shell_commands_qemu.py

test-dtty-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_dtty_qemu.py

.PHONY: test-ringpolicy

test-ringpolicy: $(BUILD_DIR)/ringpolicy-test
	$<

$(BUILD_DIR)/ringpolicy-test: $(SRC_DIR)/tests/ringpolicy_test.c $(SRC_DIR)/kernel/ringpolicy.c $(SRC_DIR)/kernel/ringpolicy.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/ringpolicy_test.c $(SRC_DIR)/kernel/ringpolicy.c -o $@

test-sched: $(BUILD_DIR)/sched-test
	$<

$(BUILD_DIR)/sched-test: $(SRC_DIR)/tests/test_sched.c $(SRC_DIR)/kernel/sched.c $(SRC_DIR)/kernel/sched.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DSCHED_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_sched.c $(SRC_DIR)/kernel/sched.c -o $@

test-smp: $(BUILD_DIR)/smp-test
	$<

$(BUILD_DIR)/smp-test: $(SRC_DIR)/tests/test_smp.c $(SRC_DIR)/kernel/smp.c $(SRC_DIR)/kernel/smp.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DSMP_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_smp.c $(SRC_DIR)/kernel/smp.c -o $@

test-percpu: $(BUILD_DIR)/percpu-test
	$<

$(BUILD_DIR)/percpu-test: $(SRC_DIR)/tests/test_percpu.c $(SRC_DIR)/kernel/percpu.c $(SRC_DIR)/kernel/percpu.h $(SRC_DIR)/kernel/smp.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DSMP_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_percpu.c $(SRC_DIR)/kernel/percpu.c -o $@

test-smp-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_smp_qemu.py

test-process: $(BUILD_DIR)/process-test
	$<

$(BUILD_DIR)/process-test: $(SRC_DIR)/tests/test_process.c $(SRC_DIR)/kernel/process.c $(SRC_DIR)/kernel/process.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DPROC_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_process.c $(SRC_DIR)/kernel/process.c -o $@

test-threads: $(BUILD_DIR)/threads-test
	$<

$(BUILD_DIR)/threads-test: $(SRC_DIR)/tests/test_threads.c $(SRC_DIR)/kernel/thread.c $(SRC_DIR)/kernel/thread.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DTHREAD_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_threads.c $(SRC_DIR)/kernel/thread.c -o $@

test-ipc: $(BUILD_DIR)/ipc-test
	$<

$(BUILD_DIR)/ipc-test: $(SRC_DIR)/tests/test_ipc.c $(SRC_DIR)/kernel/ipc.c $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/ipc_ring.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DIPC_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_ipc.c $(SRC_DIR)/kernel/ipc.c -o $@

test-deltaipc: $(BUILD_DIR)/deltaipc-test
	$<

test-meteorit-ipc: $(BUILD_DIR)/meteorit-ipc-test
	$<

test-meteorit-ipc-fuzz: $(BUILD_DIR)/meteorit-ipc-fuzz-test
	$<

$(BUILD_DIR)/meteorit-ipc-fuzz-test: $(SRC_DIR)/tests/test_meteorit_ipc_fuzz.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.h $(SRC_DIR)/system/meteoritd/meteoritd_policy.c $(SRC_DIR)/system/meteoritd/meteoritd_policy.h $(SRC_DIR)/system/meteoritd/meteoritd_core.c $(SRC_DIR)/system/meteoritd/meteoritd.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d_region.h $(SRC_DIR)/system/meteorit2d/src/region.c | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DMETEORITD_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit2d/include $(SRC_DIR)/tests/test_meteorit_ipc_fuzz.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c $(SRC_DIR)/system/meteoritd/meteoritd_policy.c $(SRC_DIR)/system/meteoritd/meteoritd_core.c $(SRC_DIR)/system/meteorit2d/src/region.c -o $@

$(BUILD_DIR)/meteorit-ipc-test: $(SRC_DIR)/tests/test_meteorit_ipc.c $(PROG_COMMON_DIR)/meteorit_bus.c $(PROG_COMMON_DIR)/meteorit_bus.h $(PROG_COMMON_DIR)/deltaipc.c $(PROG_COMMON_DIR)/deltaipc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTAIPC_HOST_TEST -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_meteorit_ipc.c $(PROG_COMMON_DIR)/meteorit_bus.c $(PROG_COMMON_DIR)/deltaipc.c -o $@

$(BUILD_DIR)/deltaipc-test: $(SRC_DIR)/tests/test_deltaipc.c $(PROG_COMMON_DIR)/deltaipc.c $(PROG_COMMON_DIR)/deltaipc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTAIPC_HOST_TEST -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_deltaipc.c $(PROG_COMMON_DIR)/deltaipc.c -o $@

test-wayland: $(BUILD_DIR)/wayland-test
	$<

$(BUILD_DIR)/wayland-test: $(SRC_DIR)/tests/test_wayland.c $(PROG_COMMON_DIR)/deltaway.c $(PROG_COMMON_DIR)/deltaway.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTAWAY_HOST_TEST -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_wayland.c $(PROG_COMMON_DIR)/deltaway.c -o $@

test-deltagfx: $(BUILD_DIR)/deltagfx-test
	$<

$(BUILD_DIR)/deltagfx-test: $(SRC_DIR)/tests/test_deltagfx.c $(PROG_COMMON_DIR)/deltagfx.c $(PROG_COMMON_DIR)/deltagfx.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_deltagfx.c $(PROG_COMMON_DIR)/deltagfx.c -o $@

test-deltagfx-golden: $(BUILD_DIR)/deltagfx-golden-test
	$<

$(BUILD_DIR)/deltagfx-golden-test: $(SRC_DIR)/tests/test_deltagfx_golden.c $(PROG_COMMON_DIR)/deltagfx.c $(PROG_COMMON_DIR)/deltagfx.h $(PROG_COMMON_DIR)/deltagfx_render.c $(PROG_COMMON_DIR)/deltagfx_render.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_deltagfx_golden.c $(PROG_COMMON_DIR)/deltagfx.c $(PROG_COMMON_DIR)/deltagfx_render.c -o $@

test-drm-contract: $(BUILD_DIR)/drm-contract-test
	$<

$(BUILD_DIR)/drm-contract-test: $(SRC_DIR)/tests/test_drm_contract.c $(PROG_COMMON_DIR)/drm_contract.c $(PROG_COMMON_DIR)/drm_contract.h $(SRC_DIR)/drivers/gpu/delta_fmt.h $(SRC_DIR)/drivers/gpu/drm-kms/vram_alloc.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_drm_contract.c $(PROG_COMMON_DIR)/drm_contract.c -o $@

test-dinput: $(BUILD_DIR)/dinput-test
	$<

$(BUILD_DIR)/dinput-test: $(SRC_DIR)/tests/test_dinput.c $(PROG_COMMON_DIR)/dinput.c $(PROG_COMMON_DIR)/dinput.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_dinput.c $(PROG_COMMON_DIR)/dinput.c -o $@

test-dsys: $(BUILD_DIR)/dsys-test
	$<

$(BUILD_DIR)/dsys-test: $(SRC_DIR)/tests/test_dsys.c $(PROG_COMMON_DIR)/dsys.c $(PROG_COMMON_DIR)/dsys.h $(SRC_DIR)/drivers/system/compositor/compositor.dsys | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(PROG_COMMON_DIR) -DDSYS_TEST_FILE='"$(SRC_DIR)/drivers/system/compositor/compositor.dsys"' $(SRC_DIR)/tests/test_dsys.c $(PROG_COMMON_DIR)/dsys.c -o $@

test-scrollback-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_scrollback_qemu.py

test-shell-gl-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_shell_gl_qemu.py

test-keyinput: $(BUILD_DIR)/keyinput-test
	$<

$(BUILD_DIR)/keyinput-test: $(SRC_DIR)/tests/test_keyinput.c $(SRC_DIR)/kernel/keyinput.c $(SRC_DIR)/kernel/keyinput.h $(SRC_DIR)/drivers/input/keyboard/ps2.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_keyinput.c $(SRC_DIR)/kernel/keyinput.c -o $@

test-exceptions: $(BUILD_DIR)/exceptions-test
	$<

$(BUILD_DIR)/exceptions-test: $(SRC_DIR)/tests/test_exceptions.c $(SRC_DIR)/kernel/exceptions.c $(SRC_DIR)/kernel/printk.c $(SRC_DIR)/kernel/exceptions.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DEXC_HOST_TEST -I$(SRC_DIR) $(SRC_DIR)/tests/test_exceptions.c $(SRC_DIR)/kernel/exceptions.c $(SRC_DIR)/kernel/printk.c -o $@

test-iso9660: $(BUILD_DIR)/iso9660-test
	$<

$(BUILD_DIR)/iso9660-test: $(SRC_DIR)/tests/test_iso9660.c $(SRC_DIR)/drivers/filesystem/iso9660.c $(SRC_DIR)/drivers/filesystem/iso9660.h $(SRC_DIR)/drivers/filesystem/block.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_iso9660.c $(SRC_DIR)/drivers/filesystem/iso9660.c -o $@

test-cdrom:
	$(PYTHON) $(SRC_DIR)/tests/test_cdrom_qemu.py

test-rtc-format-gnu: $(BUILD_DIR)/rtc-format-gnu-helper
	$(PYTHON) $(SRC_DIR)/tests/rtc_format_gnu.py $<

$(BUILD_DIR)/rtc-format-gnu-helper: $(SRC_DIR)/tests/rtc_format_gnu_helper.c $(SRC_DIR)/kernel/rtc_format.c $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/rtc_format_gnu_helper.c $(SRC_DIR)/kernel/rtc_format.c -o $@

test-rtc-format: $(BUILD_DIR)/rtc-format-test
	$<

$(BUILD_DIR)/rtc-format-test: $(SRC_DIR)/tests/rtc_format_test.c $(SRC_DIR)/kernel/rtc_format.c $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc/rtc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/rtc_format_test.c $(SRC_DIR)/kernel/rtc_format.c -o $@

test-status:
	$(PYTHON) $(SRC_DIR)/tests/test_status_qemu.py
	$(PYTHON) $(SRC_DIR)/tests/test_status_text_qemu.py

test-fs:
	sh $(SRC_DIR)/tests/run_fs_paths.sh

test-fs-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_fs_qemu.py

test-vfs:
	sh $(SRC_DIR)/tests/run_vfs_test.sh

test-deltafs:
	sh $(SRC_DIR)/tests/run_deltafs_test.sh

test-devfs:
	sh $(SRC_DIR)/tests/run_devfs_test.sh

test-hal:
	sh $(SRC_DIR)/tests/run_hal_test.sh

test-driver-pkg:
	sh $(SRC_DIR)/tests/run_driverpkg_parse_test.sh

test-gdt-tss:
	sh $(SRC_DIR)/tests/run_gdt_tss_test.sh

test-driver-entry:
	sh $(SRC_DIR)/tests/run_driver_entry_test.sh

test-vbox-drivers:
	$(PYTHON) $(SRC_DIR)/tests/test_vbox_drivers.py

test-chipset-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_chipset_qemu.py

test-lcompat:
	sh $(SRC_DIR)/tests/run_lcompat_test.sh

test-lcompat-types:
	sh $(SRC_DIR)/tests/run_lcompat_types_test.sh

test-driver-dirs:
	$(PYTHON) $(SRC_DIR)/tests/test_driver_dirs.py

test-amd-drivers: $(BUILD_DIR)/amd-gpu-test
	$(PYTHON) $(SRC_DIR)/tests/test_amd_drivers.py
	$<

$(BUILD_DIR)/amd-gpu-test: $(SRC_DIR)/tests/test_amd_gpu.c $(SRC_DIR)/drivers/gpu/amd-gpu/amd_gpu_ids.h $(SRC_DIR)/drivers/gpu/gpu_driver.h $(SRC_DIR)/kernel/syscall.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/drivers $(SRC_DIR)/tests/test_amd_gpu.c -o $@

test-nano:
	$(PYTHON) $(SRC_DIR)/tests/test_nano_qemu.py

test-mc-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_mc_qemu.py

test-btop-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_btop_qemu.py

test-rtc: $(BUILD_DIR)/rtc-test
	$<

$(BUILD_DIR)/rtc-test: $(SRC_DIR)/tools/test_rtc.c $(SRC_DIR)/drivers/rtc/rtc.c $(SRC_DIR)/drivers/rtc/rtc.h $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DRTC_TEST_IO -I$(SRC_DIR) $(SRC_DIR)/tools/test_rtc.c $(SRC_DIR)/drivers/rtc/rtc.c $(SRC_DIR)/drivers/filesystem/fatfs/time_delta.c -o $@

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
	@$(QEMU) $(BOOT_DRIVE) $(DATA_DRIVE) -m $(QEMU_MEM) -display none -vga std \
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

# Отладка ядра под GDB (пункт 1.1.1 TODO): QEMU с gdbstub (-s -S),
# символы и подключение к :1234 — в .gdbinit; точка входа — _start.
run-debug: $(KERNEL_ELF) $(DISK_IMG)
	@echo "▶️  Starting QEMU with gdbstub (остановлен до 'continue' в GDB)..."
	@$(QEMU) $(BOOT_DRIVE) $(DATA_DRIVE) -m 256 -display gtk -vga std -s -S &
	@sleep 1
	@$(GDB) -q -x $(SRC_DIR)/.gdbinit

# =============================================================================
# Build rules
# =============================================================================

# Create build directories
$(BOOT_DIR) $(KERNEL_DIR):
	@mkdir -p $@

# Начальный код BIOS: MBR, exFAT VBR и расширение exFAT.
$(MBR_BIN): $(MBR_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) -DFAT32_PART_LBA=$(FAT32_PART_LBA) \
	    -DFAT32_PART_SECTORS=$(FAT32_PART_SECTORS) $< -o $@

$(VBR_BIN): $(VBR_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) -DFAT32_EXT_SECTORS=$(FAT32_EXT_SECTORS) $< -o $@

$(FAT32_BIN): $(FAT32_ASM) $(BOOT_COMMON) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) -DFAT32_EXT_SECTORS=$(FAT32_EXT_SECTORS) $< -o $@

$(EXFATFS_BIN): $(SRC_DIR)/tools/exfatfs/exfatfs.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.c $(SRC_DIR)/drivers/filesystem/fatfs/ffunicode.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.h $(SRC_DIR)/drivers/filesystem/fatfs/ffconf.h $(SRC_DIR)/drivers/filesystem/fatfs/diskio.h $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(HOSTCC) -std=c99 -O2 -iquote $(SRC_DIR)/drivers/filesystem/fatfs \
	    $(SRC_DIR)/tools/exfatfs/exfatfs.c $(SRC_DIR)/drivers/filesystem/fatfs/ff.c \
	    $(SRC_DIR)/drivers/filesystem/fatfs/ffunicode.c -o $@

# Загрузчик хранится в файле BOOT.BIN, а не в фиксированных секторах.
$(BOOT_BIN): $(BOOTLOADER_ASM) $(BOOT_INC_DIR)layout.inc $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)idt.asm $(BOOT_INC_DIR)print.asm $(BOOT_INC_DIR)vbe.asm $(BOOT_INC_DIR)biosinfo.asm $(BOOT_INC_DIR)longmode.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# Загрузочный образ для CD (El Torito): ровно один CD-сектор, ядро читает
# напрямую с CD по EDD, без MBR/FAT32 — см. boot/iso_boot.asm.
$(ISO_BOOT_BIN): $(SRC_DIR)/boot/iso_boot.asm $(BOOT_COMMON) $(BOOT_INC_DIR)gdt.asm $(BOOT_INC_DIR)idt.asm $(BOOT_INC_DIR)vbe.asm $(BOOT_INC_DIR)biosinfo.asm $(BOOT_INC_DIR)longmode.asm $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(NASM) $(NASM_BIN_FLAGS) -i $(BOOT_INC_DIR) $< -o $@

# 3) Kernel entry point (64-bit asm)
$(ENTRY_O): $(ENTRY_ASM) | $(KERNEL_DIR)
	@echo "🔨 Assembling kernel entry..."
	$(NASM) $(NASM_ELF_FLAGS) -i $(KERNEL_DIR)/ $< -o $@

# 4) Kernel C objects
$(KERNEL_O): $(KERNEL_C) $(SRC_DIR)/kernel/cache.h $(SRC_DIR)/kernel/input.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/kstack.h $(SRC_DIR)/kernel/driverpkg.h $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/ipc.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/kernel/heap.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/hal.h $(SRC_DIR)/kernel/usrdrv.h $(SRC_DIR)/kernel/lcompat.h $(SRC_DIR)/kernel/lcompat_types.h $(SRC_DIR)/kernel/drm.h $(SRC_DIR)/kernel/gdt.h $(SRC_DIR)/kernel/tss.h $(SRC_DIR)/drivers/filesystem/vfs.h $(SRC_DIR)/drivers/filesystem/devfs.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/boot/bootinfo.h | $(KERNEL_DIR)
	@echo "🔨 Compiling kernel.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SHELL_O): $(SHELL_C) $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/kernel/driverpkg.h $(SRC_DIR)/kernel/drm.h $(SRC_DIR)/drivers/filesystem/fs.h $(SRC_DIR)/drivers/filesystem/block.h $(SRC_DIR)/drivers/filesystem/part.h $(SRC_DIR)/kernel/elf.h $(SRC_DIR)/drivers/rtc/rtc.h $(SRC_DIR)/drivers/acpi/acpi.h $(SRC_DIR)/drivers/system/power.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/kernel/vmem.h $(SRC_DIR)/kernel/heap.h $(SRC_DIR)/kernel/cpu.h $(SRC_DIR)/kernel/physmem.h $(SRC_DIR)/kernel/sched.h | $(KERNEL_DIR)
	@echo "🔨 Compiling shell.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(SELFTEST_O): $(SELFTEST_C) $(SRC_DIR)/kernel/selftest.h $(SRC_DIR)/kernel/sched.h $(SRC_DIR)/kernel/smp.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/thread.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/drivers/video/vga.h | $(KERNEL_DIR)
	@echo "🔨 Compiling selftest.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(VGA_O): $(VGA_C) $(SRC_DIR)/drivers/video/fbfont.h $(SRC_DIR)/drivers/video/font.h $(SRC_DIR)/drivers/video/mouse_cursor.h $(SRC_DIR)/kernel/vt.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/kernel/bootconsole.h | $(KERNEL_DIR)
	@echo "🔨 Compiling vga.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(BOOTCONSOLE_O): $(SRC_DIR)/kernel/bootconsole.c $(SRC_DIR)/kernel/bootconsole.h | $(KERNEL_DIR)
	@echo "🔨 Compiling bootconsole.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(VT_O): $(SRC_DIR)/kernel/vt.c $(SRC_DIR)/kernel/vt.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/heap.h $(SRC_DIR)/kernel/process.h $(SRC_DIR)/drivers/video/vga.h | $(KERNEL_DIR)
	@echo "🔨 Compiling vt.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(FONT_O): $(SRC_DIR)/drivers/video/font.c $(SRC_DIR)/drivers/video/font.h $(SRC_DIR)/drivers/video/fbfont.h $(SRC_DIR)/kernel/heap.h $(SRC_DIR)/kernel/printk.h $(SRC_DIR)/drivers/filesystem/fs.h | $(KERNEL_DIR)
	@echo "🔨 Compiling font.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(POWER_O): $(POWER_C) $(SRC_DIR)/drivers/system/power.h $(SRC_DIR)/drivers/video/vga.h | $(KERNEL_DIR)
	@echo "🔨 Compiling power.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(ACPI_O): $(ACPI_C) $(SRC_DIR)/drivers/acpi/acpi.h $(SRC_DIR)/drivers/video/vga.h $(SRC_DIR)/kernel/irq.h $(SRC_DIR)/kernel/pic.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	@echo "🔨 Compiling acpi.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(RTC_O): $(RTC_C) $(SRC_DIR)/drivers/rtc/rtc.h | $(KERNEL_DIR)
	@echo "🔨 Compiling rtc.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(RTC_FORMAT_O): $(RTC_FORMAT_C) $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc/rtc.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(STATUS_O): $(STATUS_C) $(SRC_DIR)/kernel/status.h $(SRC_DIR)/kernel/version.h $(SRC_DIR)/kernel/rtc_format.h $(SRC_DIR)/drivers/rtc/rtc.h $(SRC_DIR)/drivers/video/vga.h | $(KERNEL_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PS2_O): $(PS2_C) $(SRC_DIR)/drivers/input/keyboard/ps2.h $(SRC_DIR)/drivers/input/keyboard/keyboard.h $(SRC_DIR)/drivers/input/mouse/mouse.h | $(KERNEL_DIR)
	@echo "🔨 Compiling ps2.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(MOUSE_O): $(MOUSE_C) $(SRC_DIR)/drivers/input/mouse/mouse.h $(SRC_DIR)/drivers/video/vga.h | $(KERNEL_DIR)
	@echo "🔨 Compiling ps2_mouse.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(KB_O): $(KB_C) $(SRC_DIR)/drivers/input/keyboard/keyboard.h $(SRC_DIR)/drivers/input/keyboard/ps2.h $(SRC_DIR)/drivers/usb/usb.h | $(KERNEL_DIR)
	@echo "🔨 Compiling keyboard.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(USB_UHCI_O): $(USB_UHCI_C) $(SRC_DIR)/drivers/usb/usb.h $(SRC_DIR)/drivers/usb/usb_keyboard.h $(SRC_DIR)/drivers/bus/pci.h $(SRC_DIR)/kernel/timer.h $(SRC_DIR)/kernel/printk.h | $(KERNEL_DIR)
	@echo "🔨 Compiling uhci.c..."
	$(CC) $(CFLAGS) -c $< -o $@

$(USB_KBD_O): $(USB_KBD_C) $(SRC_DIR)/drivers/usb/usb_keyboard.h $(SRC_DIR)/drivers/input/keyboard/ps2.h | $(KERNEL_DIR)
	@echo "🔨 Compiling usb_keyboard.c..."
	$(CC) $(CFLAGS) -c $< -o $@

# Линковка ядра
$(KERNEL_ELF): $(KERNEL_OBJECTS) $(SRC_DIR)/kernel/kernel.ld | $(KERNEL_DIR)
	@echo "🔗 Linking kernel..."
	$(LD) $(LDFLAGS) $(KERNEL_OBJECTS) `$(CC) -m64 -print-libgcc-file-name` -o $@

# Конвертация ELF в бинарный формат
$(KERNEL_BIN): $(KERNEL_ELF)
	@echo "📦 Extracting kernel binary..."
	$(OBJCOPY) -O binary $< $@
	@ls -lh $@

# Сначала форматируем раздел, затем устанавливаем код VBR, не затирая BPB.
$(DISK_IMG): $(MBR_BIN) $(VBR_BIN) $(FAT32_BIN) $(EXFATFS_BIN) $(BOOT_BIN) $(KERNEL_BIN) $(SYSTEM_INTERPRETER_ELF) $(SYSTEM_CMD_ELF) $(SYSTEM_METEORIT_WM_ELF) $(SYSTEM_ENV_DESKTOP_ELF) $(SYSTEM_INIT_ELF) $(SYSTEM_DRIVER_ELF) $(SYSTEM_LOG_SYSTEM_ELF) $(SYSTEM_DEBUG_ELF) $(SYSTEM_COMPOSITOR_STAMP) $(SYSTEM_METEORIT_STAMP) $(SYSTEM_METEORITD_STAMP) $(ETC_DRIVERS_CONF) $(ETC_DTTY_CONF) $(ETC_WM_CSS) $(ETC_THEME_CONF) $(ETC_SERVICES) $(ETC_START_MENU) $(SYSTEM_FONTS) $(SYSTEM_AUDIO_FILES) $(SYSTEM_ICONS_FILES) $(SYSTEM_CURSOR_FILES) $(SYSTEM_RES_FONTS) $(SYSTEM_LANGUAGE_FILES) $(ALL_PROGRAM_ELFS) $(SYSTEM_DRIVER_TARGETS) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "📀 Creating exFAT disk image..."
	@set -eu; img="$@.tmp"; trap 'rm -f "$$img"' EXIT; \
	    : > "$$img"; \
	    truncate -s $$((($(FAT32_PART_LBA) + $(FAT32_PART_SECTORS)) * 512)) "$$img"; \
	    $(DD) if="$(MBR_BIN)" of="$$img" bs=512 conv=notrunc status=none; \
	    off=$$(( $(FAT32_PART_LBA) * 512 )); \
	    sz=$$(( $(FAT32_PART_SECTORS) * 512 )); \
	    "$(EXFATFS_BIN)" mkfs "$$img" $$off $$sz "$(VBR_BIN)"; \
	    $(DD) if="$(FAT32_BIN)" of="$$img" bs=512 seek=1 conv=notrunc status=none; \
	    put() { "$(EXFATFS_BIN)" put "$$img" $$off "$$1" "$$2" </dev/null; }; \
	    put "$(BOOT_BIN)" /system/boot/BOOT.BIN; \
	    put "$(KERNEL_BIN)" /system/KERNEL.BIN; \
	    put "$(SYSTEM_INTERPRETER_ELF)" /system/bin/deltaos_comand_line_interpretator.elf; \
	    put "$(SYSTEM_CMD_ELF)" /system/bin/cmd.elf; \
	    put "$(SYSTEM_METEORIT_WM_ELF)" /system/bin/meteorit/meteorit-wm.elf; \
	    put "$(SYSTEM_METEORIT_SHELL_ELF)" /system/bin/meteorit/meteorit-shell.elf; \
	    put "$(SYSTEM_METEORIT_WIDGETS_ELF)" /system/bin/meteorit/meteorit-widgets.elf; \
	    put "$(SYSTEM_METEORIT_GL_ELF)" /system/bin/meteorit/meteoritGL.elf; \
	    put "$(SYSTEM_METEORIT_VULKAN_ELF)" /system/bin/meteorit/meteoritVulkan.elf; \
	    put "$(SYSTEM_REMOVABLE_DEVICES_ELF)" /system/bin/shell/delta_removable_devices.elf; \
	    put "$(SYSTEM_ENV_DESKTOP_ELF)" /system/bin/env-desktop.elf; \
	    put "$(SYSTEM_INIT_ELF)" /system/bin/deltainit.elf; \
	    put "$(SYSTEM_DRIVER_ELF)" /system/bin/delta-driver.elf; \
	    put "$(SYSTEM_LOG_SYSTEM_ELF)" /system/bin/log_system.elf; \
	    put "$(SYSTEM_DEBUG_ELF)" /system/bin/delta-debug.elf; \
	    put "$(SYSTEM_FONTS_DIR)/latin.dfnt" /system/fonts/latin.dfnt; \
	    put "$(SYSTEM_FONTS_DIR)/cyrillic.dfnt" /system/fonts/cyrillic.dfnt; \
	    put "$(SYSTEM_FONTS_DIR)/symbols.dfnt" /system/fonts/symbols.dfnt; \
	    put "$(SYSTEM_FONTS_DIR)/emoji.dfnt" /system/fonts/emoji.dfnt; \
	    for audio in $(SYSTEM_AUDIO_FILES); do rel=$${audio#$(SYSTEM_AUDIO_DIR)/}; case "$$rel" in */*) ;; *) rel=default/$$rel;; esac; put "$$audio" "/system/resources/audio/$$rel"; done; \
	    find "$(SYSTEM_ICONS_DIR)" -maxdepth 1 -type f ! -name '* *' ! -name '*:*' -print | while IFS= read -r ic; do put "$$ic" "/system/resources/icons/$$(basename "$$ic")"; done; \
	    for cu in $(SYSTEM_CURSOR_FILES); do rel=$${cu#$(SYSTEM_CURSOR_DIR)/}; put "$$cu" "/system/resources/cursors/$$rel"; done; \
	    for fo in $(SYSTEM_RES_FONTS); do put "$$fo" "/system/resources/fonts/$$(basename $$fo)"; done; \
	    for la in $(SYSTEM_LANGUAGE_FILES); do put "$$la" "/system/resources/language/$$(basename $$la)"; done; \
	    put "$(ETC_DRIVERS_CONF)" /etc/drivers.conf; \
	    put "$(ETC_DTTY_CONF)" /etc/dtty.conf; \
	    put "$(ETC_WM_CSS)" /etc/wm.css; \
	    put "$(ETC_THEME_CONF)" /etc/theme.conf; \
	    for svc in $(ETC_SERVICES); do put "$$svc" "/etc/services/$$(basename $$svc)"; done; \
	    for menu in $(ETC_START_MENU); do put "$$menu" "/etc/start_menu/$$(basename $$menu)"; done; \
	    for elf in $(USER_PROGRAM_ELFS); do \
	        b=$$(basename "$$elf"); d=/programs; \
	        case "$$b" in meteorit-*|meteorit_*|meteoritGL.elf|meteoritVulkan.elf) d=/system/bin/meteorit;; decoders-*.elf) d=/system/bin/decoders;; notepad.elf|filemanager.elf) d=/system/bin/apps;; esac; \
	        echo "📦 programs: $$elf -> $$d/$$b"; \
	        put "$$elf" "$$d/$$b"; \
	    done; \
	    if [ -d "$(BUILD_DIR)/system/drivers" ]; then \
	        (cd "$(BUILD_DIR)/system/drivers" && find . -type f ! -name package.stamp) | while IFS= read -r rel; do \
	            rel=$${rel#./}; put "$(BUILD_DIR)/system/drivers/$$rel" "/system/drivers/$$rel"; \
	        done; \
	    fi; \
	    if [ -d "$(SYSTEM_COMPOSITOR_BUILD_DIR)" ]; then \
	        (cd "$(SYSTEM_COMPOSITOR_BUILD_DIR)" && find . -maxdepth 1 -type f ! -name package.stamp) | while IFS= read -r rel; do \
	            rel=$${rel#./}; put "$(SYSTEM_COMPOSITOR_BUILD_DIR)/$$rel" "/system/services/compositor/$$rel"; \
	        done; \
	    fi; \
	    for part in include lib src; do \
	        if [ -d "$(SYSTEM_METEORIT_DIR)/$$part" ]; then \
	            (cd "$(SYSTEM_METEORIT_DIR)" && find "$$part" -type f) | while IFS= read -r rel; do \
	                put "$(SYSTEM_METEORIT_DIR)/$$rel" "/system/$$rel"; \
	            done; \
	        fi; \
	    done; \
	    if [ -d "$(SYSTEM_METEORITD_DIR)" ]; then \
	        (cd "$(SYSTEM_METEORITD_DIR)" && find . -maxdepth 1 -type f ! -name package.stamp) | while IFS= read -r rel; do \
	            rel=$${rel#./}; put "$(SYSTEM_METEORITD_DIR)/$$rel" "/system/services/meteoritd/$$rel"; \
	        done; \
	    fi; \
	    mv "$$img" "$@"
	@echo "Образ диска exFAT создан: $@"

# ISO9660 + El Torito. Собирает tools/make_iso.py только средствами python3:
# xorriso/genisoimage не требуются, поэтому `make iso` работает везде, где
# есть python3. Скрипт сам вписывает в boot-образ LBA ядра внутри ISO.
$(ISO_IMG): $(KERNEL_BIN) $(BOOT_BIN) $(ISO_BOOT_BIN) $(ISO_EFI_PREREQ) $(SYSTEM_INTERPRETER_ELF) $(SYSTEM_CMD_ELF) $(SYSTEM_METEORIT_WM_ELF) $(SYSTEM_ENV_DESKTOP_ELF) $(SYSTEM_INIT_ELF) $(SYSTEM_DRIVER_ELF) $(SYSTEM_LOG_SYSTEM_ELF) $(SYSTEM_DEBUG_ELF) $(SYSTEM_COMPOSITOR_STAMP) $(SYSTEM_METEORIT_STAMP) $(SYSTEM_METEORITD_STAMP) $(ETC_DRIVERS_CONF) $(ETC_DTTY_CONF) $(ETC_WM_CSS) $(ETC_THEME_CONF) $(ETC_SERVICES) $(ETC_START_MENU) $(SYSTEM_FONTS) $(SYSTEM_AUDIO_FILES) $(SYSTEM_ICONS_FILES) $(SYSTEM_CURSOR_FILES) $(SYSTEM_RES_FONTS) $(SYSTEM_LANGUAGE_FILES) $(ALL_PROGRAM_ELFS) $(SYSTEM_DRIVER_TARGETS) $(SRC_DIR)/tools/make_iso.py $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "💿 Creating bootable ISO image..."
	@command -v $(PYTHON) >/dev/null 2>&1 || { echo "Нужен $(PYTHON) (tools/make_iso.py пишет ISO без xorriso)"; exit 1; }
	$(PYTHON) "$(SRC_DIR)/tools/make_iso.py" --kernel "$(KERNEL_BIN)" --system-interpreter "$(SYSTEM_INTERPRETER_ELF)" --system-cmd "$(SYSTEM_CMD_ELF)" --system-wm "$(SYSTEM_METEORIT_WM_ELF)" --system-shell-file "meteorit-shell.elf=$(SYSTEM_METEORIT_SHELL_ELF)" --system-shell-file "meteorit-widgets.elf=$(SYSTEM_METEORIT_WIDGETS_ELF)" --system-shell-file "meteoritGL.elf=$(SYSTEM_METEORIT_GL_ELF)" --system-shell-file "meteoritVulkan.elf=$(SYSTEM_METEORIT_VULKAN_ELF)" --system-shell-file "delta_removable_devices.elf=$(SYSTEM_REMOVABLE_DEVICES_ELF)" --system-desktop "$(SYSTEM_ENV_DESKTOP_ELF)" --system-init "$(SYSTEM_INIT_ELF)" --system-driver "$(SYSTEM_DRIVER_ELF)" --system-log "$(SYSTEM_LOG_SYSTEM_ELF)" --system-debug "$(SYSTEM_DEBUG_ELF)" --drivers-conf "$(ETC_DRIVERS_CONF)" --etc-file "dtty.conf=$(ETC_DTTY_CONF)" --etc-file "wm.css=$(ETC_WM_CSS)" --etc-file "theme.conf=$(ETC_THEME_CONF)" --etc-services-dir "$(ETC_SERVICES_DIR)" --etc-start-menu-dir "$(ETC_START_MENU_DIR)" --system-audio-dir "$(SYSTEM_AUDIO_DIR)" --system-icon-dir "$(SYSTEM_ICONS_DIR)" --system-cursor-dir "$(SYSTEM_CURSOR_DIR)" --system-language-dir "$(SYSTEM_LANGUAGE_DIR)" --system-font "$(SYSTEM_FONTS_DIR)/latin.dfnt" --system-font "$(SYSTEM_FONTS_DIR)/cyrillic.dfnt" --system-font "$(SYSTEM_FONTS_DIR)/symbols.dfnt" --system-font "$(SYSTEM_FONTS_DIR)/emoji.dfnt" --system-font "$(SYSTEM_RES_FONTS_DIR)/OpenSans-Regular.ttf" --drivers-dir "$(BUILD_DIR)/system/drivers" --compositor-dir "$(SYSTEM_COMPOSITOR_BUILD_DIR)" --meteorit-dir "$(SYSTEM_METEORIT_DIR)" --meteoritd-dir "$(SYSTEM_METEORITD_DIR)" --system-boot-file "BOOT.BIN=$(BOOT_BIN)" $(ISO_EFI_BOOT_OPT) --boot-image "$(ISO_BOOT_BIN)" $(ISO_EFI_OPT) $(foreach p,$(USER_PROGRAM_ELFS),--program "$(p)") --output "$@"
	@ls -lh "$@"

# UEFI-приложение: clang под x86_64-windows + lld-link /SUBSYSTEM:EFI.
$(BUILD_DIR)/efi_main.o: $(EFI_DIR)/main.c $(EFI_DIR)/efi.h $(SRC_DIR)/boot/bootinfo.h | $(BUILD_DIR)
	@command -v $(CLANG_EFI) >/dev/null 2>&1 || { echo "Нужен clang для сборки UEFI-загрузчика"; exit 1; }
	$(CLANG_EFI) $(EFI_CFLAGS) -c $< -o $@

$(BUILD_DIR)/efi_pm32.o: $(EFI_DIR)/pm32.S $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	$(CLANG_EFI) --target=x86_64-windows -ffreestanding -c $< -o $@

$(EFI_APP): $(BUILD_DIR)/efi_main.o $(BUILD_DIR)/efi_pm32.o | $(BUILD_DIR)
	@command -v $(LLD_LINK) >/dev/null 2>&1 || { echo "Нужен lld-link для линковки UEFI-приложения"; exit 1; }
	@echo "🔗 Linking BOOTX64.EFI..."
	$(LLD_LINK) -nologo -subsystem:efi_application -entry:efi_main -out:"$@" \
	    $(BUILD_DIR)/efi_main.o $(BUILD_DIR)/efi_pm32.o
	@ls -lh "$@"

# UEFI-диск: GPT с EFI System Partition (FAT32), \EFI\BOOT\BOOTX64.EFI
# и корневым KERNEL.BIN. Разметка нужна для VirtualBox/реальных UEFI-
# прошивок, которые не загружают «суперфлоппи» FAT-образ без таблицы
# разделов. ESP начинается с 1 МиБ (LBA 2048).
$(ESP_IMG): $(EFI_APP) $(BOOT_BIN) $(KERNEL_BIN) $(SYSTEM_INTERPRETER_ELF) $(SYSTEM_CMD_ELF) $(SYSTEM_METEORIT_WM_ELF) $(SYSTEM_ENV_DESKTOP_ELF) $(SYSTEM_INIT_ELF) $(SYSTEM_DRIVER_ELF) $(SYSTEM_LOG_SYSTEM_ELF) $(SYSTEM_DEBUG_ELF) $(SYSTEM_COMPOSITOR_STAMP) $(SYSTEM_METEORIT_STAMP) $(SYSTEM_METEORITD_STAMP) $(ETC_DRIVERS_CONF) $(ETC_DTTY_CONF) $(ETC_WM_CSS) $(ETC_THEME_CONF) $(ETC_SERVICES) $(ETC_START_MENU) $(SYSTEM_FONTS) $(SYSTEM_AUDIO_FILES) $(SYSTEM_ICONS_FILES) $(SYSTEM_CURSOR_FILES) $(SYSTEM_RES_FONTS) $(SYSTEM_LANGUAGE_FILES) $(ALL_PROGRAM_ELFS) $(SYSTEM_DRIVER_TARGETS) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "📀 Creating UEFI GPT/ESP image..."
	@command -v parted >/dev/null 2>&1 || { echo "Нужен parted для GPT-разметки UEFI-диска"; exit 1; }
	@set -eu; img="$@.tmp"; trap 'rm -f "$$img"' EXIT; \
	    : > "$$img"; truncate -s 80M "$$img"; \
	    parted -s "$$img" mklabel gpt mkpart ESP fat32 1MiB 72MiB set 1 esp on >/dev/null; \
	    mkfs.fat -F 32 --offset 2048 "$$img" >/dev/null; \
	    mmd -i "$$img@@1048576" ::EFI </dev/null; \
	    mmd -i "$$img@@1048576" ::EFI/BOOT </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(EFI_APP)" ::EFI/BOOT/BOOTX64.EFI </dev/null; \
	    mmd -i "$$img@@1048576" ::system </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/bin </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/services </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/lib </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/boot </dev/null || true; \
	    mcopy -o -i "$$img@@1048576" "$(BOOT_BIN)" ::system/boot/BOOT.BIN </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(EFI_APP)" ::system/boot/BOOTX64.EFI </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(KERNEL_BIN)" ::system/KERNEL.BIN </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_INTERPRETER_ELF)" ::system/bin/deltaos_comand_line_interpretator.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_CMD_ELF)" ::system/bin/cmd.elf </dev/null; \
	    mmd -i "$$img@@1048576" ::system/bin/shell </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/bin/meteorit </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/bin/decoders </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/bin/apps </dev/null || true; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_METEORIT_WM_ELF)" ::system/bin/meteorit/meteorit-wm.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_METEORIT_SHELL_ELF)" ::system/bin/meteorit/meteorit-shell.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_METEORIT_WIDGETS_ELF)" ::system/bin/meteorit/meteorit-widgets.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_METEORIT_GL_ELF)" ::system/bin/meteorit/meteoritGL.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_METEORIT_VULKAN_ELF)" ::system/bin/meteorit/meteoritVulkan.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_REMOVABLE_DEVICES_ELF)" ::system/bin/shell/delta_removable_devices.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_ENV_DESKTOP_ELF)" ::system/bin/env-desktop.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_INIT_ELF)" ::system/bin/deltainit.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_DRIVER_ELF)" ::system/bin/delta-driver.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_LOG_SYSTEM_ELF)" ::system/bin/log_system.elf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_DEBUG_ELF)" ::system/bin/delta-debug.elf </dev/null; \
	    mmd -i "$$img@@1048576" ::system/fonts </dev/null || true; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_FONTS_DIR)/latin.dfnt" ::system/fonts/latin.dfnt </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_FONTS_DIR)/cyrillic.dfnt" ::system/fonts/cyrillic.dfnt </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_FONTS_DIR)/symbols.dfnt" ::system/fonts/symbols.dfnt </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(SYSTEM_FONTS_DIR)/emoji.dfnt" ::system/fonts/emoji.dfnt </dev/null; \
	    mmd -i "$$img@@1048576" ::system/resources </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/audio </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/audio/default </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/icons </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/cursors </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/cursors/windows10 </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/cursors/default </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/fonts </dev/null || true; \
	    mmd -i "$$img@@1048576" ::system/resources/language </dev/null || true; \
	    for audio in $(SYSTEM_AUDIO_FILES); do rel=$${audio#$(SYSTEM_AUDIO_DIR)/}; case "$$rel" in */*) ;; *) rel=default/$$rel;; esac; mcopy -o -i "$$img@@1048576" "$$audio" "::system/resources/audio/$$rel" </dev/null; done; \
	    find "$(SYSTEM_ICONS_DIR)" -maxdepth 1 -type f ! -name '* *' ! -name '*:*' -print | while IFS= read -r ic; do mcopy -o -i "$$img@@1048576" "$$ic" "::system/resources/icons/$$(basename "$$ic")" </dev/null; done; \
	    for cu in $(SYSTEM_CURSOR_FILES); do rel=$${cu#$(SYSTEM_CURSOR_DIR)/}; mcopy -o -i "$$img@@1048576" "$$cu" "::system/resources/cursors/$$rel" </dev/null; done; \
	    for fo in $(SYSTEM_RES_FONTS); do mcopy -o -i "$$img@@1048576" "$$fo" "::system/resources/fonts/$$(basename $$fo)" </dev/null; done; \
	    for la in $(SYSTEM_LANGUAGE_FILES); do mcopy -o -i "$$img@@1048576" "$$la" "::system/resources/language/$$(basename $$la)" </dev/null; done; \
	    mmd -i "$$img@@1048576" ::etc </dev/null || true; \
	    mcopy -o -i "$$img@@1048576" "$(ETC_DRIVERS_CONF)" ::etc/drivers.conf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(ETC_DTTY_CONF)" ::etc/dtty.conf </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(ETC_WM_CSS)" ::etc/wm.css </dev/null; \
	    mcopy -o -i "$$img@@1048576" "$(ETC_THEME_CONF)" ::etc/theme.conf </dev/null; \
	    mmd -i "$$img@@1048576" ::etc/services </dev/null || true; \
	    for svc in $(ETC_SERVICES); do mcopy -o -i "$$img@@1048576" "$$svc" "::etc/services/$$(basename $$svc)" </dev/null; done; \
	    mmd -i "$$img@@1048576" ::etc/start_menu </dev/null || true; \
	    for menu in $(ETC_START_MENU); do mcopy -o -i "$$img@@1048576" "$$menu" "::etc/start_menu/$$(basename $$menu)" </dev/null; done; \
	    mmd -i "$$img@@1048576" ::programs </dev/null || true; \
	    if [ -n "$(USER_PROGRAM_ELFS)" ]; then \
	        for elf in $(USER_PROGRAM_ELFS); do \
	            b=$$(basename "$$elf"); d=programs; \
	            case "$$b" in meteorit-*|meteorit_*|meteoritGL.elf|meteoritVulkan.elf) d=system/bin/meteorit;; decoders-*.elf) d=system/bin/decoders;; notepad.elf|filemanager.elf) d=system/bin/apps;; esac; \
	            mcopy -o -i "$$img@@1048576" "$$elf" "::$$d/$$b" </dev/null; \
	        done; \
	    fi; \
	    sh "$(SRC_DIR)/tools/install_drivers.sh" "$$img@@1048576" "$(BUILD_DIR)/system/drivers"; \
	    sh "$(SRC_DIR)/tools/install_compositor.sh" "$$img@@1048576" "$(SYSTEM_COMPOSITOR_BUILD_DIR)"; \
	    sh "$(SRC_DIR)/tools/install_meteorit.sh" "$$img@@1048576" "$(SYSTEM_METEORIT_DIR)"; \
	    sh "$(SRC_DIR)/tools/install_meteoritd.sh" "$$img@@1048576" "$(SYSTEM_METEORITD_DIR)"; \
	    mv "$$img" "$@"
	@echo "UEFI GPT/ESP-образ создан: $@"

# Маленький ESP для EFI-секции гибридного ISO: 30 МиБ FAT16. Отдельный
# от $(ESP_IMG) (64 МиБ): поле числа секторов boot-записи El Torito
# 16-битное в 512-байтных секторах — образ обязан влезать в 32 МиБ.
$(ISO_EFI_IMG): $(EFI_APP) $(BOOT_BIN) $(KERNEL_BIN) $(SYSTEM_INTERPRETER_ELF) $(SYSTEM_CMD_ELF) $(SYSTEM_METEORIT_WM_ELF) $(SYSTEM_ENV_DESKTOP_ELF) $(SYSTEM_INIT_ELF) $(SYSTEM_DRIVER_ELF) $(SYSTEM_LOG_SYSTEM_ELF) $(SYSTEM_DEBUG_ELF) $(SYSTEM_COMPOSITOR_STAMP) $(SYSTEM_METEORIT_STAMP) $(SYSTEM_METEORITD_STAMP) $(ETC_DRIVERS_CONF) $(ETC_DTTY_CONF) $(ETC_WM_CSS) $(ETC_THEME_CONF) $(ETC_SERVICES) $(ETC_START_MENU) $(SYSTEM_FONTS) $(SYSTEM_AUDIO_FILES) $(SYSTEM_LANGUAGE_FILES) $(ALL_PROGRAM_ELFS) $(SYSTEM_DRIVER_TARGETS) $(MAKEFILE_DIR)/Makefile | $(BUILD_DIR)
	@echo "📀 Creating small EFI boot image for ISO..."
	    @set -eu; img="$@.tmp"; trap 'rm -f "$$img"' EXIT; \
	    : > "$$img"; truncate -s 30M "$$img"; \
	    mkfs.fat -F 16 "$$img" >/dev/null; \
	    mmd -i "$$img" ::EFI </dev/null; \
	    mmd -i "$$img" ::EFI/BOOT </dev/null; \
	    mcopy -o -i "$$img" "$(EFI_APP)" ::EFI/BOOT/BOOTX64.EFI </dev/null; \
	    mmd -i "$$img" ::system </dev/null || true; \
	    mmd -i "$$img" ::system/bin </dev/null || true; \
	    mmd -i "$$img" ::system/services </dev/null || true; \
	    mmd -i "$$img" ::system/lib </dev/null || true; \
	    mmd -i "$$img" ::system/boot </dev/null || true; \
	    mcopy -o -i "$$img" "$(BOOT_BIN)" ::system/boot/BOOT.BIN </dev/null; \
	    mcopy -o -i "$$img" "$(EFI_APP)" ::system/boot/BOOTX64.EFI </dev/null; \
	    mcopy -o -i "$$img" "$(KERNEL_BIN)" ::system/KERNEL.BIN </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_INTERPRETER_ELF)" ::system/bin/deltaos_comand_line_interpretator.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_CMD_ELF)" ::system/bin/cmd.elf </dev/null; \
	    mmd -i "$$img" ::system/bin/shell </dev/null || true; \
	    mmd -i "$$img" ::system/bin/meteorit </dev/null || true; \
	    mmd -i "$$img" ::system/bin/decoders </dev/null || true; \
	    mmd -i "$$img" ::system/bin/apps </dev/null || true; \
	    mcopy -o -i "$$img" "$(SYSTEM_METEORIT_WM_ELF)" ::system/bin/meteorit/meteorit-wm.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_METEORIT_SHELL_ELF)" ::system/bin/meteorit/meteorit-shell.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_METEORIT_WIDGETS_ELF)" ::system/bin/meteorit/meteorit-widgets.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_METEORIT_GL_ELF)" ::system/bin/meteorit/meteoritGL.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_METEORIT_VULKAN_ELF)" ::system/bin/meteorit/meteoritVulkan.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_REMOVABLE_DEVICES_ELF)" ::system/bin/shell/delta_removable_devices.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_ENV_DESKTOP_ELF)" ::system/bin/env-desktop.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_INIT_ELF)" ::system/bin/deltainit.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_DRIVER_ELF)" ::system/bin/delta-driver.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_LOG_SYSTEM_ELF)" ::system/bin/log_system.elf </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_DEBUG_ELF)" ::system/bin/delta-debug.elf </dev/null; \
	    mmd -i "$$img" ::system/fonts </dev/null || true; \
	    mcopy -o -i "$$img" "$(SYSTEM_FONTS_DIR)/latin.dfnt" ::system/fonts/latin.dfnt </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_FONTS_DIR)/cyrillic.dfnt" ::system/fonts/cyrillic.dfnt </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_FONTS_DIR)/symbols.dfnt" ::system/fonts/symbols.dfnt </dev/null; \
	    mcopy -o -i "$$img" "$(SYSTEM_FONTS_DIR)/emoji.dfnt" ::system/fonts/emoji.dfnt </dev/null; \
	    mmd -i "$$img" ::system/resources </dev/null || true; \
	    mmd -i "$$img" ::system/resources/audio </dev/null || true; \
	    mmd -i "$$img" ::system/resources/audio/default </dev/null || true; \
	    mmd -i "$$img" ::system/resources/icons </dev/null || true; \
	    mmd -i "$$img" ::system/resources/cursors </dev/null || true; \
	    mmd -i "$$img" ::system/resources/cursors/windows10 </dev/null || true; \
	    mmd -i "$$img" ::system/resources/cursors/default </dev/null || true; \
	    mmd -i "$$img" ::system/resources/fonts </dev/null || true; \
	    mmd -i "$$img" ::system/resources/language </dev/null || true; \
	    for audio in $(SYSTEM_AUDIO_FILES); do rel=$${audio#$(SYSTEM_AUDIO_DIR)/}; case "$$rel" in */*) ;; *) rel=default/$$rel;; esac; mcopy -o -i "$$img" "$$audio" "::system/resources/audio/$$rel" </dev/null; done; \
	    find "$(SYSTEM_ICONS_DIR)" -maxdepth 1 -type f ! -name '* *' ! -name '*:*' -print | while IFS= read -r ic; do mcopy -o -i "$$img" "$$ic" "::system/resources/icons/$$(basename "$$ic")" </dev/null; done; \
	    for cu in $(SYSTEM_CURSOR_FILES); do rel=$${cu#$(SYSTEM_CURSOR_DIR)/}; mcopy -o -i "$$img" "$$cu" "::system/resources/cursors/$$rel" </dev/null; done; \
	    for fo in $(SYSTEM_RES_FONTS); do mcopy -o -i "$$img" "$$fo" "::system/resources/fonts/$$(basename $$fo)" </dev/null; done; \
	    for la in $(SYSTEM_LANGUAGE_FILES); do mcopy -o -i "$$img" "$$la" "::system/resources/language/$$(basename $$la)" </dev/null; done; \
	    mmd -i "$$img" ::etc </dev/null || true; \
	    mcopy -o -i "$$img" "$(ETC_DRIVERS_CONF)" ::etc/drivers.conf </dev/null; \
	    mcopy -o -i "$$img" "$(ETC_DTTY_CONF)" ::etc/dtty.conf </dev/null; \
	    mcopy -o -i "$$img" "$(ETC_WM_CSS)" ::etc/wm.css </dev/null; \
	    mcopy -o -i "$$img" "$(ETC_THEME_CONF)" ::etc/theme.conf </dev/null; \
	    mmd -i "$$img" ::etc/services </dev/null || true; \
	    for svc in $(ETC_SERVICES); do mcopy -o -i "$$img" "$$svc" "::etc/services/$$(basename $$svc)" </dev/null; done; \
	    mmd -i "$$img" ::etc/start_menu </dev/null || true; \
	    for menu in $(ETC_START_MENU); do mcopy -o -i "$$img" "$$menu" "::etc/start_menu/$$(basename $$menu)" </dev/null; done; \
	    mmd -i "$$img" ::programs </dev/null || true; \
	    if [ -n "$(USER_PROGRAM_ELFS)" ]; then \
	        for elf in $(USER_PROGRAM_ELFS); do \
	            b=$$(basename "$$elf"); d=programs; \
	            case "$$b" in meteorit-*|meteorit_*|meteoritGL.elf|meteoritVulkan.elf) d=system/bin/meteorit;; decoders-*.elf) d=system/bin/decoders;; notepad.elf|filemanager.elf) d=system/bin/apps;; esac; \
	            mcopy -o -i "$$img" "$$elf" "::$$d/$$b" </dev/null; \
	        done; \
	    fi; \
	    sh "$(SRC_DIR)/tools/install_drivers.sh" "$$img" "$(BUILD_DIR)/system/drivers"; \
	    sh "$(SRC_DIR)/tools/install_compositor.sh" "$$img" "$(SYSTEM_COMPOSITOR_BUILD_DIR)"; \
	    sh "$(SRC_DIR)/tools/install_meteorit.sh" "$$img" "$(SYSTEM_METEORIT_DIR)"; \
	    sh "$(SRC_DIR)/tools/install_meteoritd.sh" "$$img" "$(SYSTEM_METEORITD_DIR)"; \
	    mv "$$img" "$@"
	@echo "EFI-образ для ISO создан: $@"

# =============================================================================
# External drivers: packages in drivers/<class>/<name>/ and tests/drivers/<name>/
# =============================================================================
# Пакет: driver_manifest.json + исходники *.c (собирается в <name>.drv через
# musl CRT1/libc.a, libdelta/program.ld и SDK drivers/common/driver_entry.o) +
# необязательные *.conf и вспомогательные файлы.
driver_extra_srcs = $(if $(wildcard $(1)/extra_sources.txt),$(addprefix $(SRC_DIR)/,$(shell sed -e 's/\#.*//' -e '/^[[:space:]]*$$/d' $(1)/extra_sources.txt | tr -d '\r')))
driver_srcs = $(sort $(wildcard $(1)/*.c) $(wildcard $(1)/*.S) $(wildcard $(1)/*.s) $(call driver_extra_srcs,$(1)))
driver_objs = $(foreach s,$(call driver_srcs,$(2)),$(DRIVER_BUILD_DIR)/$(1)/$(basename $(notdir $(s))).o)

$(DRIVER_ENTRY_O): $(DRIVER_SDK_DIR)/driver_entry.c $(DRIVER_SDK_DIR)/driver_entry.h $(SRC_DIR)/kernel/syscall.h $(MAKEFILE_DIR)/Makefile $(MUSL_STAMP)
	@mkdir -p $(dir $@)
	$(CC) -I$(DRIVER_SDK_DIR) $(PROG_CFLAGS) -c $< -o $@

define DRIVER_OBJECT_RULE
$(DRIVER_BUILD_DIR)/$(1)/$(basename $(notdir $(2))).o: $(2) $(MAKEFILE_DIR)/Makefile $(PROG_COMMON_DIR)/libdelta.h $(PROG_COMMON_DIR)/deltaipc.h $(DRIVER_SDK_DIR)/driver_entry.h $(SRC_DIR)/kernel/syscall.h $(MUSL_STAMP)
	@mkdir -p $(DRIVER_BUILD_DIR)/$(1)
	$(if $(filter %.c,$(2)),$(CC) -I$(3) -I$(DRIVER_SDK_DIR) -I$(PROG_COMMON_DIR) $(PROG_CFLAGS) -c $$< -o $$@,$(CC) -m64 -fno-pie -fno-pic -c $$< -o $$@)
endef

define DRIVER_PACKAGE_TEMPLATE
$(3)/$(1).drv: $(call driver_objs,$(1),$(2)) $(DRIVER_ENTRY_O) $(PROG_BUILD_DIR)/common/libdelta.o $(PROG_BUILD_DIR)/common/deltaipc.o $(PROG_COMMON_DIR)/program.ld $(MAKEFILE_DIR)/Makefile $(MUSL_STAMP)
	@mkdir -p $(3)
	@echo "🔗 Linking driver $(1).drv..."
	$(LD) -m elf_x86_64 -T $(PROG_COMMON_DIR)/program.ld --gc-sections $(MUSL_CRT1) $(call driver_objs,$(1),$(2)) $(DRIVER_ENTRY_O) $(PROG_BUILD_DIR)/common/libdelta.o $(PROG_BUILD_DIR)/common/deltaipc.o $(MUSL_LIBC) `$(CC) -m64 -print-libgcc-file-name` -o $$@
	@ls -lh $$@
$(3)/package.stamp: $(3)/$(1).drv $(2)/driver_manifest.json $(wildcard $(2)/*) $(MAKEFILE_DIR)/Makefile
	@mkdir -p $(3)
	@cp $(2)/driver_manifest.json $(3)/driver_manifest.json
	@find $(2) -maxdepth 1 -type f ! -name '*.c' ! -name '*.h' ! -name '*.S' ! -name '*.s' ! -name '*.o' ! -name 'extra_sources.txt' ! -name 'README.md' ! -name 'driver_manifest.json' -exec cp {} $(3)/ \;
	@touch $$@
$(foreach s,$(call driver_srcs,$(2)),$(eval $(call DRIVER_OBJECT_RULE,$(1),$(s),$(2))))
endef

define SYSTEM_DRIVER_INST
$(eval $(call DRIVER_PACKAGE_TEMPLATE,$(notdir $(patsubst %/,%,$(dir $(1)))),$(patsubst %/,%,$(dir $(1))),$(BUILD_DIR)/system/drivers/$(notdir $(patsubst %/,%,$(dir $(1))))))
endef
define TEST_DRIVER_INST
$(eval $(call DRIVER_PACKAGE_TEMPLATE,$(notdir $(patsubst %/,%,$(dir $(1)))),$(patsubst %/,%,$(dir $(1))),$(BUILD_DIR)/test-drivers/$(notdir $(patsubst %/,%,$(dir $(1))))))
endef
$(foreach m,$(SYSTEM_DRIVER_MANIFESTS),$(eval $(call SYSTEM_DRIVER_INST,$(m))))
$(foreach m,$(TEST_DRIVER_MANIFESTS),$(eval $(call TEST_DRIVER_INST,$(m))))

COMPOSITOR_DRV_OBJ := $(DRIVER_BUILD_DIR)/compositor/main.o
$(COMPOSITOR_DRV_OBJ): $(SYSTEM_COMPOSITOR_SRC_DIR)/main.c $(DRIVER_SDK_DIR)/driver_entry.h $(PROG_COMMON_DIR)/libdelta.h $(SRC_DIR)/kernel/syscall.h $(MAKEFILE_DIR)/Makefile $(MUSL_STAMP) | $(DRIVER_BUILD_DIR)/compositor
	$(CC) -I$(DRIVER_SDK_DIR) -I$(PROG_COMMON_DIR) $(PROG_CFLAGS) -c $< -o $@

$(DRIVER_BUILD_DIR)/compositor:
	@mkdir -p $@

$(SYSTEM_COMPOSITOR_DRV): $(COMPOSITOR_DRV_OBJ) $(DRIVER_ENTRY_O) $(PROG_BUILD_DIR)/common/libdelta.o $(PROG_BUILD_DIR)/common/deltaipc.o $(PROG_COMMON_DIR)/program.ld $(MAKEFILE_DIR)/Makefile $(MUSL_STAMP)
	@mkdir -p $(SYSTEM_COMPOSITOR_BUILD_DIR)
	@echo "🔗 Linking compositor driver compositor.drv..."
	$(LD) -m elf_x86_64 -T $(PROG_COMMON_DIR)/program.ld --gc-sections $(MUSL_CRT1) $(COMPOSITOR_DRV_OBJ) $(DRIVER_ENTRY_O) $(PROG_BUILD_DIR)/common/libdelta.o $(PROG_BUILD_DIR)/common/deltaipc.o $(MUSL_LIBC) `$(CC) -m64 -print-libgcc-file-name` -o $@

$(SYSTEM_COMPOSITOR_DSYS): $(SYSTEM_COMPOSITOR_SRC_DIR)/compositor.dsys $(MAKEFILE_DIR)/Makefile
	@mkdir -p $(SYSTEM_COMPOSITOR_BUILD_DIR)
	@cp $< $@

$(SYSTEM_COMPOSITOR_STAMP): $(SYSTEM_COMPOSITOR_DRV) $(SYSTEM_COMPOSITOR_DSYS) $(SYSTEM_COMPOSITOR_ELF) $(MAKEFILE_DIR)/Makefile
	@mkdir -p $(SYSTEM_COMPOSITOR_BUILD_DIR)
	@cp $(SYSTEM_COMPOSITOR_ELF) $(SYSTEM_COMPOSITOR_BUILD_DIR)/compositor.elf
	@touch $@

.PHONY: compositor-driver
compositor-driver: $(SYSTEM_COMPOSITOR_STAMP)
	@echo "📦 Композитор собран: $(SYSTEM_COMPOSITOR_BUILD_DIR)"

.PHONY: drivers test-driver-packages
drivers: $(SYSTEM_DRIVER_TARGETS)
	@echo "📦 Пакеты драйверов собраны: $(SYSTEM_DRIVER_TARGETS)"

test-driver-packages: $(TEST_DRIVER_TARGETS)
	@echo "📦 Тестовые пакеты драйверов собраны: $(TEST_DRIVER_TARGETS)"

# =============================================================================
# Meteorit: /system/meteorit (unified API + OpenGL/MGL + headers + docs)
$(SYSTEM_METEORIT_BUILD)/dgl.o: $(SYSTEM_METEORIT_SRC)/src/dgl.c $(SYSTEM_METEORIT_SRC)/include/GL/gl.h $(SYSTEM_METEORIT_SRC)/include/GL/dgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/virgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/llvmpipe.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/llvmpipe.o: $(SYSTEM_METEORIT_SRC)/src/llvmpipe.c $(SYSTEM_METEORIT_SRC)/include/meteorit/llvmpipe.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/virgl.o: $(SYSTEM_METEORIT_SRC)/src/virgl.c $(SYSTEM_METEORIT_SRC)/include/meteorit/virgl.h $(SRC_DIR)/kernel/gpu3d_rpc.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include -I$(SRC_DIR) $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/meteorit_gl.o: $(SYSTEM_METEORIT_GL_SRC)/src/meteorit_gl.c $(SYSTEM_METEORIT_GL_SRC)/include/meteorit_gl.h $(SYSTEM_METEORIT_SRC)/include/GL/gl.h $(SYSTEM_METEORIT_SRC)/include/GL/dgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/meteorit.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include -I$(SYSTEM_METEORIT_GL_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/meteorit_vulkan.o: $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_vulkan.c $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_vulkan.h $(SYSTEM_METEORIT_SRC)/delta_mem.h $(SYSTEM_METEORIT_SRC)/include/meteorit/delta_compute.h $(SRC_DIR)/programs/common/libdelta.h $(SRC_DIR)/kernel/gpu3d_rpc.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_VULKAN_SRC)/include -I$(SYSTEM_METEORIT_SRC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/meteorit_venus.o: $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_venus.c $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_venus.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_VULKAN_SRC)/include -I$(SYSTEM_METEORIT_SRC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/glu.o: $(SYSTEM_METEORIT_SRC)/src/glu.c $(SYSTEM_METEORIT_SRC)/include/GL/glu.h $(SYSTEM_METEORIT_SRC)/include/GL/gl.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/res_font.o: $(PROG_COMMON_DIR)/res_font.c $(PROG_COMMON_DIR)/resources.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/meteorit.o: $(SYSTEM_METEORIT_SRC)/src/meteorit.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.h $(SYSTEM_METEORIT_SRC)/include/meteorit/meteorit.h $(SYSTEM_METEORIT_SRC)/include/meteorit/mgl.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/meteorit_client.o: $(SYSTEM_METEORIT_SRC)/src/meteorit_client.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/mgl.o: $(SYSTEM_METEORIT_SRC)/src/mgl.c $(SYSTEM_METEORIT_SRC)/include/meteorit/mgl.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/delta_mem.o: $(SYSTEM_METEORIT_SRC)/delta_mem.c $(SYSTEM_METEORIT_SRC)/delta_mem.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC) $(PROG_CFLAGS) -c $< -o $@
$(SYSTEM_METEORIT_BUILD)/delta_mem_os.o: $(SYSTEM_METEORIT_SRC)/delta_mem_os.c $(SYSTEM_METEORIT_SRC)/delta_mem.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC) $(PROG_CFLAGS) -c $< -o $@
$(SYSTEM_METEORIT_BUILD)/compute.o: $(SYSTEM_METEORIT_SRC)/src/compute.c $(SYSTEM_METEORIT_SRC)/delta_mem.h $(SYSTEM_METEORIT_SRC)/include/meteorit/delta_compute.h $(SYSTEM_METEORIT_SRC)/include/meteorit/vulkan.h $(SYSTEM_METEORIT_SRC)/include/meteorit/opencl.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD)/backend.o: $(SYSTEM_METEORIT_SRC)/src/backend.c $(SYSTEM_METEORIT_SRC)/include/meteorit/backend.h $(SYSTEM_METEORIT_SRC)/include/meteorit/abi.h | $(SYSTEM_METEORIT_BUILD)
	$(CC) -I$(SYSTEM_METEORIT_SRC)/include $(PROG_CFLAGS) -c $< -o $@

$(SYSTEM_METEORIT_BUILD): $(MUSL_STAMP)
	@mkdir -p $@

$(SYSTEM_LIB_OUT) $(SYSTEM_METEORIT_DIR)/include/GL $(SYSTEM_METEORIT_DIR)/include/meteorit $(SYSTEM_METEORIT_DIR)/src/meteorit $(SYSTEM_METEORIT_DIR)/src/meteorit/mesa $(SYSTEM_METEORIT_DIR)/lib:
	@mkdir -p $@

$(SYSTEM_GRAPHICS_LIB): $(SYSTEM_METEORIT_BUILD)/dgl.o $(SYSTEM_METEORIT_BUILD)/llvmpipe.o $(SYSTEM_METEORIT_BUILD)/glu.o $(SYSTEM_METEORIT_BUILD)/res_font.o $(SYSTEM_METEORIT_BUILD)/virgl.o | $(SYSTEM_LIB_OUT)
	@echo "📚 Archiving libGL.dlib..."
	$(AR) rcs $@ $(SYSTEM_METEORIT_BUILD)/dgl.o $(SYSTEM_METEORIT_BUILD)/llvmpipe.o $(SYSTEM_METEORIT_BUILD)/glu.o $(SYSTEM_METEORIT_BUILD)/res_font.o $(SYSTEM_METEORIT_BUILD)/virgl.o

$(SYSTEM_METEORIT_LIB): $(SYSTEM_METEORIT_OBJS) | $(SYSTEM_LIB_OUT)
	@echo "📚 Archiving libmeteorit.dlib..."
	$(AR) rcs $@ $(SYSTEM_METEORIT_OBJS)

$(SYSTEM_METEORIT_GL_LIB): $(SYSTEM_METEORIT_BUILD)/meteorit_gl.o | $(SYSTEM_LIB_OUT)
	@echo "📚 Archiving libmeteorit-gl.dlib..."
	$(AR) rcs $@ $(SYSTEM_METEORIT_BUILD)/meteorit_gl.o

$(SYSTEM_METEORIT_VULKAN_LIB): $(SYSTEM_METEORIT_BUILD)/meteorit_vulkan.o $(SYSTEM_METEORIT_BUILD)/meteorit_venus.o | $(SYSTEM_LIB_OUT)
	@echo "📚 Archiving libmeteorit-vulkan.dlib..."
	$(AR) rcs $@ $(SYSTEM_METEORIT_BUILD)/meteorit_vulkan.o $(SYSTEM_METEORIT_BUILD)/meteorit_venus.o

$(SYSTEM_METEORIT_STAMP): $(SYSTEM_METEORIT_LIB) $(SYSTEM_GRAPHICS_LIB) $(SYSTEM_METEORIT_GL_LIB) $(SYSTEM_METEORIT_VULKAN_LIB) $(SYSTEM_METEORIT_SRC)/include/GL/gl.h $(SYSTEM_METEORIT_SRC)/include/GL/glu.h $(SYSTEM_METEORIT_SRC)/include/GL/dgl.h $(SYSTEM_METEORIT_GL_SRC)/include/meteorit_gl.h $(SYSTEM_METEORIT_GL_SRC)/src/meteorit_gl.c $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_vulkan.h $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_venus.h $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_vulkan.c $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_venus.c $(SYSTEM_METEORIT_SRC)/include/meteorit/meteorit.h $(SYSTEM_METEORIT_SRC)/include/meteorit/mgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/virgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/delta_compute.h $(SYSTEM_METEORIT_SRC)/include/meteorit/vulkan.h $(SYSTEM_METEORIT_SRC)/include/meteorit/opencl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/abi.h $(SYSTEM_METEORIT_SRC)/include/meteorit/wire.h $(SYSTEM_METEORIT_SRC)/include/meteorit/backend.h $(SYSTEM_METEORIT_SRC)/include/meteorit/llvmpipe.h $(SYSTEM_METEORIT_SRC)/src/dgl.c $(SYSTEM_METEORIT_SRC)/src/llvmpipe.c $(SYSTEM_METEORIT_SRC)/src/glu.c $(SYSTEM_METEORIT_SRC)/src/virgl.c $(SYSTEM_METEORIT_SRC)/src/meteorit.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.h $(SYSTEM_METEORIT_SRC)/src/backend.c $(SYSTEM_METEORIT_SRC)/src/compute.c $(SYSTEM_METEORIT_SRC)/src/mgl.c $(SYSTEM_METEORIT_SRC)/delta_mem.c $(SYSTEM_METEORIT_SRC)/delta_mem_os.c $(SYSTEM_METEORIT_SRC)/delta_mem.h $(SYSTEM_METEORIT_SRC)/include/meteorit/memobj.h $(SYSTEM_METEORIT_SRC)/README.md $(wildcard $(SYSTEM_METEORIT_SRC)/mesa/include/GL/*.h $(SYSTEM_METEORIT_SRC)/mesa/include/KHR/*.h $(SYSTEM_METEORIT_SRC)/mesa/*) $(MAKEFILE_DIR)/Makefile | $(SYSTEM_METEORIT_DIR)/include/GL $(SYSTEM_METEORIT_DIR)/include/meteorit $(SYSTEM_METEORIT_DIR)/src/meteorit $(SYSTEM_METEORIT_DIR)/src/meteorit/mesa $(SYSTEM_METEORIT_DIR)/lib
	@cp $(SYSTEM_METEORIT_SRC)/include/GL/gl.h $(SYSTEM_METEORIT_SRC)/include/GL/glu.h $(SYSTEM_METEORIT_SRC)/include/GL/dgl.h $(SYSTEM_METEORIT_DIR)/include/GL/
	@cp $(SYSTEM_METEORIT_SRC)/include/meteorit/meteorit.h $(SYSTEM_METEORIT_SRC)/include/meteorit/mgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/llvmpipe.h $(SYSTEM_METEORIT_SRC)/include/meteorit/virgl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/delta_compute.h $(SYSTEM_METEORIT_SRC)/include/meteorit/vulkan.h $(SYSTEM_METEORIT_SRC)/include/meteorit/opencl.h $(SYSTEM_METEORIT_SRC)/include/meteorit/abi.h $(SYSTEM_METEORIT_SRC)/include/meteorit/wire.h $(SYSTEM_METEORIT_SRC)/include/meteorit/backend.h $(SYSTEM_METEORIT_DIR)/include/meteorit/
	@cp $(SYSTEM_METEORIT_GL_SRC)/include/meteorit_gl.h $(SYSTEM_METEORIT_DIR)/include/meteorit/meteorit_gl.h
	@cp $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_vulkan.h $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_venus.h $(SYSTEM_METEORIT_DIR)/include/meteorit/
	@cp $(SYSTEM_METEORIT_VULKAN_SRC)/include/meteorit_vulkan.h $(SYSTEM_METEORIT_DIR)/include/meteorit/meteorit_vulkan.h
	@cp $(SYSTEM_METEORIT_SRC)/delta_mem.h $(SYSTEM_METEORIT_DIR)/include/meteorit/delta_mem.h
	@cp $(SYSTEM_METEORIT_SRC)/include/meteorit/memobj.h $(SYSTEM_METEORIT_DIR)/include/meteorit/memobj.h
	@cp $(SYSTEM_METEORIT_SRC)/src/dgl.c $(SYSTEM_METEORIT_SRC)/src/llvmpipe.c $(SYSTEM_METEORIT_SRC)/src/glu.c $(SYSTEM_METEORIT_SRC)/src/virgl.c $(SYSTEM_METEORIT_SRC)/src/meteorit.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.c $(SYSTEM_METEORIT_SRC)/src/meteorit_client.h $(SYSTEM_METEORIT_SRC)/src/backend.c $(SYSTEM_METEORIT_SRC)/src/compute.c $(SYSTEM_METEORIT_SRC)/src/mgl.c $(SYSTEM_METEORIT_DIR)/src/meteorit/
	@cp $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_vulkan.c $(SYSTEM_METEORIT_VULKAN_SRC)/src/meteorit_venus.c $(SYSTEM_METEORIT_DIR)/src/meteorit/
	@cp -R $(SYSTEM_METEORIT_SRC)/mesa/. $(SYSTEM_METEORIT_DIR)/src/meteorit/mesa/
	@cp $(SYSTEM_METEORIT_SRC)/README.md $(SYSTEM_METEORIT_DIR)/src/meteorit/README.md
	@cp $(SYSTEM_METEORIT_LIB) $(SYSTEM_GRAPHICS_LIB) $(SYSTEM_METEORIT_GL_LIB) $(SYSTEM_METEORIT_VULKAN_LIB) $(SYSTEM_METEORIT_DIR)/lib/
	@touch $@


# meteorit-compositor: /system/services/meteorit-compositor/meteorit-compositor.elf
# (через PROGRAM_TEMPLATE); метеоритd-каталог содержит совместимый алиас
# meteoritd.elf и метеорит-compositor.elf для старых путей/тестов.
$(SYSTEM_METEORIT_COMPOSITOR_ELF): $(SRC_DIR)/system/meteoritd/meteoritd.h $(SRC_DIR)/system/meteoritd/meteoritd_ipc.h $(SRC_DIR)/system/meteoritd/meteoritd_policy.h $(SRC_DIR)/system/meteoritd/meteoritd_theme.h $(SRC_DIR)/system/meteoritd/meteoritd_font5x12.h $(MAKEFILE_DIR)/Makefile
$(SYSTEM_METEORITD_DIR) $(SYSTEM_METEORITD_STAMP): $(SYSTEM_METEORIT_COMPOSITOR_ELF) | $(BUILD_DIR)
	@mkdir -p $(SYSTEM_METEORITD_DIR)
	@cp $(SYSTEM_METEORIT_COMPOSITOR_ELF) $(SYSTEM_METEORITD_DIR)/meteorit-compositor.elf
	@cp $(SYSTEM_METEORIT_COMPOSITOR_ELF) $(SYSTEM_METEORITD_DIR)/meteoritd.elf
	@touch $(SYSTEM_METEORITD_STAMP)

.PHONY: meteoritd-test test-meteorit-memory
meteoritd-test: $(BUILD_DIR)/meteoritd-test
	$<
test-meteorit-memory: $(BUILD_DIR)/meteorit-memory-test
	$<
$(BUILD_DIR)/meteorit-memory-test: $(SRC_DIR)/tests/test_meteorit_memory.c $(SRC_DIR)/system/meteorit/delta_mem.c $(SRC_DIR)/system/meteorit/delta_mem.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTA_MEM_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit -I$(SRC_DIR)/system/meteorit/include $(SRC_DIR)/tests/test_meteorit_memory.c $(SRC_DIR)/system/meteorit/delta_mem.c -o $@
test-meteorit-registry: $(BUILD_DIR)/delta-mem-registry-test
	$<
$(BUILD_DIR)/delta-mem-registry-test: $(SRC_DIR)/tests/test_delta_mem_registry.c $(SRC_DIR)/kernel/delta_mem.c $(SRC_DIR)/kernel/delta_mem.h $(SRC_DIR)/system/meteorit/include/meteorit/memobj.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTA_MEM_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include $(SRC_DIR)/tests/test_delta_mem_registry.c $(SRC_DIR)/kernel/delta_mem.c -o $@
test-delta-fmt: $(BUILD_DIR)/delta-fmt-test
	$<
$(BUILD_DIR)/delta-fmt-test: $(SRC_DIR)/tests/test_delta_fmt.c $(SRC_DIR)/drivers/gpu/delta_fmt.h $(SRC_DIR)/system/meteoritd/meteoritd.h $(SRC_DIR)/system/meteorit/delta_mem.h $(SRC_DIR)/system/meteorit/include/meteorit/memobj.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteoritd $(SRC_DIR)/tests/test_delta_fmt.c -o $@
test-meteorit-compute: $(BUILD_DIR)/meteorit-compute-test
	$<
$(BUILD_DIR)/meteorit-compute-test: $(SRC_DIR)/tests/test_compute_skeleton.c $(SRC_DIR)/system/meteorit/src/compute.c $(SRC_DIR)/system/meteorit/delta_mem.c $(SRC_DIR)/system/meteorit/delta_mem.h $(SRC_DIR)/system/meteorit/include/meteorit/delta_compute.h $(SRC_DIR)/system/meteorit/include/meteorit/vulkan.h $(SRC_DIR)/system/meteorit/include/meteorit/opencl.h $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/include/meteorit_vulkan.h $(PROG_COMMON_DIR)/meteorit_bus.c $(PROG_COMMON_DIR)/meteorit_bus.h $(PROG_COMMON_DIR)/deltaipc.c $(PROG_COMMON_DIR)/deltaipc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTAIPC_HOST_TEST -DDELTA_MEM_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit-vulkan/include -I$(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_compute_skeleton.c $(SRC_DIR)/system/meteorit/src/compute.c $(SRC_DIR)/system/meteorit/delta_mem.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_venus.c $(PROG_COMMON_DIR)/meteorit_bus.c $(PROG_COMMON_DIR)/deltaipc.c -o $@
test-gpu-contract: $(BUILD_DIR)/gpu-contract-test
	$<
$(BUILD_DIR)/gpu-contract-test: $(SRC_DIR)/tests/test_gpu_contract.c $(SRC_DIR)/drivers/gpu/gpu_driver.h $(SRC_DIR)/drivers/gpu/gpu_plane.h $(SRC_DIR)/drivers/gpu/delta_fmt.h $(SRC_DIR)/drivers/gpu/drm-kms/vram_alloc.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/drm_rpc.h $(SRC_DIR)/kernel/drm_ring.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_gpu_contract.c -o $@
test-svga3: $(BUILD_DIR)/svga3-test
	$<
$(BUILD_DIR)/svga3-test: $(SRC_DIR)/tests/test_svga3.c $(SRC_DIR)/drivers/gpu/vboxvideo/svga3.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_svga3.c -o $@
test-meteorit-sdk: $(BUILD_DIR)/meteorit-sdk-test
	$<
$(BUILD_DIR)/meteorit-sdk-test: $(SRC_DIR)/tests/test_meteorit_sdk.c $(SRC_DIR)/system/meteorit/src/meteorit_client.c $(SRC_DIR)/system/meteorit/src/meteorit_client.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_meteorit_sdk.c $(SRC_DIR)/system/meteorit/src/meteorit_client.c -o $@
$(BUILD_DIR)/meteoritd-test: $(SRC_DIR)/tests/test_meteoritd.c $(SRC_DIR)/system/meteoritd/meteoritd_core.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c $(SRC_DIR)/system/meteoritd/meteoritd_policy.c $(SRC_DIR)/system/meteoritd/meteoritd.h $(SRC_DIR)/system/meteoritd/meteoritd_ipc.h $(SRC_DIR)/system/meteoritd/meteoritd_policy.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d_region.h $(SRC_DIR)/system/meteorit2d/src/region.c | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DMETEORITD_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit2d/include $(SRC_DIR)/tests/test_meteoritd.c $(SRC_DIR)/system/meteoritd/meteoritd_core.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c $(SRC_DIR)/system/meteoritd/meteoritd_policy.c $(SRC_DIR)/system/meteorit2d/src/region.c -o $@

test-abi: $(BUILD_DIR)/abi-test
	$<
$(BUILD_DIR)/abi-test: $(SRC_DIR)/tests/test_abi.c $(SRC_DIR)/kernel/meteorit_abi.c $(SRC_DIR)/kernel/meteorit_abi.h $(SRC_DIR)/system/meteorit/src/backend.c $(SRC_DIR)/system/meteorit/src/meteorit_client.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c $(SRC_DIR)/system/meteorit/include/meteorit/abi.h $(SRC_DIR)/system/meteorit/include/meteorit/wire.h $(SRC_DIR)/system/meteorit/include/meteorit/backend.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -DMETEORITD_HOST_TEST -DMETEORIT_ABI_HOST_TEST $(SRC_DIR)/tests/test_abi.c $(SRC_DIR)/kernel/meteorit_abi.c $(SRC_DIR)/system/meteorit/src/backend.c $(SRC_DIR)/system/meteorit/src/meteorit_client.c $(SRC_DIR)/system/meteoritd/meteoritd_ipc.c -o $@

test-blitter: $(BUILD_DIR)/blitter-test
	$<
$(BUILD_DIR)/blitter-test: $(SRC_DIR)/tests/test_blitter.c $(SRC_DIR)/system/meteorit/include/meteorit/blitter.h $(SRC_DIR)/system/meteorit/include/meteorit/accel.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d_region.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit2d/include $(SRC_DIR)/tests/test_blitter.c -o $@

test-meteorit2d: $(BUILD_DIR)/meteorit2d-test
	$<
$(BUILD_DIR)/meteorit2d-test: $(SRC_DIR)/tests/test_meteorit2d.c $(SRC_DIR)/system/meteorit2d/src/region.c $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d_region.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit2d/include $(SRC_DIR)/tests/test_meteorit2d.c $(SRC_DIR)/system/meteorit2d/src/region.c -o $@

test-meteorit-gui: $(BUILD_DIR)/meteorit-gui-test
	$<
$(BUILD_DIR)/meteorit-gui-test: $(SRC_DIR)/tests/test_meteorit_gui.c $(SRC_DIR)/system/meteorit-gui/include/meteorit_gui.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit2d/include -I$(SRC_DIR)/system/meteorit-gui/include $(SRC_DIR)/tests/test_meteorit_gui.c -o $@

test-meterorit-widgets: $(BUILD_DIR)/meterorit-widgets-test
	$<
$(BUILD_DIR)/meterorit-widgets-test: $(SRC_DIR)/tests/test_meterorit_widgets.c $(SRC_DIR)/system/meterorit-widgets/src/meterorit_widgets.c $(SRC_DIR)/system/meterorit-widgets/src/mw_internal.h $(SRC_DIR)/system/meterorit-widgets/include/meterorit_widgets.h $(SRC_DIR)/system/meteorit-gui/include/meteorit_gui.h $(SRC_DIR)/system/meteorit/include/GL/dgl.h $(SRC_DIR)/drivers/gpu/delta_fmt.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit-gui/include -I$(SRC_DIR)/system/meterorit-widgets/include $(SRC_DIR)/tests/test_meterorit_widgets.c $(SRC_DIR)/system/meterorit-widgets/src/meterorit_widgets.c -o $@

test-meteorit-gl: $(BUILD_DIR)/meteorit-gl-test
	$<
$(BUILD_DIR)/meteorit-gl-test: $(SRC_DIR)/tests/test_meteorit_gl.c $(SRC_DIR)/system/meteorit-gl/include/meteorit_gl.h $(SRC_DIR)/system/meteorit/include/GL/dgl.h $(SRC_DIR)/system/meteorit/include/meteorit/meteorit.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit-gl/include $(SRC_DIR)/tests/test_meteorit_gl.c -o $@

test-meteorit-vulkan: $(BUILD_DIR)/meteorit-vulkan-test
	$<
$(BUILD_DIR)/meteorit-vulkan-test: $(SRC_DIR)/tests/test_meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_venus.c $(SRC_DIR)/system/meteorit-vulkan/include/meteorit_vulkan.h $(SRC_DIR)/system/meteorit-vulkan/include/meteorit_venus.h $(SRC_DIR)/system/meteorit/src/compute.c $(SRC_DIR)/system/meteorit/delta_mem.c $(SRC_DIR)/system/meteorit/delta_mem.h $(SRC_DIR)/system/meteorit/include/meteorit/delta_compute.h $(SRC_DIR)/kernel/gpu3d_rpc.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -DDELTA_MEM_HOST_TEST -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit-vulkan/include $(SRC_DIR)/tests/test_meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_vulkan.c $(SRC_DIR)/system/meteorit-vulkan/src/meteorit_venus.c $(SRC_DIR)/system/meteorit/src/compute.c $(SRC_DIR)/system/meteorit/delta_mem.c -o $@

test-client-damage: $(BUILD_DIR)/client-damage-test
	$<
$(BUILD_DIR)/client-damage-test: $(SRC_DIR)/tests/test_client_damage.c $(SRC_DIR)/system/meteorit/include/meteorit/damage.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR)/system/meteorit/include $(SRC_DIR)/tests/test_client_damage.c -o $@

test-dgl-host: $(BUILD_DIR)/dgl-host-test
	$<
$(BUILD_DIR)/dgl-host-test: $(SRC_DIR)/tests/test_dgl_host.c $(SRC_DIR)/system/meteorit/src/dgl.c $(SRC_DIR)/system/meteorit/src/llvmpipe.c $(SRC_DIR)/system/meteorit/src/virgl.c $(SRC_DIR)/system/meteorit/include/meteorit/llvmpipe.h $(SRC_DIR)/system/meteorit/include/meteorit/virgl.h $(SRC_DIR)/system/meteorit/include/meteorit/blitter.h $(SRC_DIR)/system/meteorit/include/meteorit/accel.h $(PROG_COMMON_DIR)/res_font.c $(PROG_COMMON_DIR)/resources.h | $(BUILD_DIR)
	$(CC) -std=c11 -O2 $(HOST_CFLAGS) -DDGL_HOST_TEST -DLLVMPIPE_HOST_TEST -pthread -I$(SRC_DIR) -I$(SRC_DIR)/system/meteorit/include -I$(SRC_DIR)/system/meteorit -idirafter $(PROG_COMMON_DIR) $(SRC_DIR)/tests/test_dgl_host.c $(SRC_DIR)/system/meteorit/src/dgl.c $(SRC_DIR)/system/meteorit/src/llvmpipe.c $(SRC_DIR)/system/meteorit/src/virgl.c $(PROG_COMMON_DIR)/res_font.c -o $@

test-llvmpipe: $(BUILD_DIR)/llvmpipe-test
	$<
$(BUILD_DIR)/llvmpipe-test: $(SRC_DIR)/tests/test_llvmpipe.c $(SRC_DIR)/system/meteorit/src/llvmpipe.c $(SRC_DIR)/system/meteorit/include/meteorit/llvmpipe.h | $(BUILD_DIR)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(HOST_CFLAGS) -DLLVMPIPE_HOST_TEST -pthread -I$(SRC_DIR)/system/meteorit/include $(SRC_DIR)/tests/test_llvmpipe.c $(SRC_DIR)/system/meteorit/src/llvmpipe.c -o $@

test-drm-render: $(BUILD_DIR)/drm-render-test
	$<
$(BUILD_DIR)/drm-render-test: $(SRC_DIR)/tests/test_drm_render.c $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/drivers/gpu/delta_fmt.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(HOST_CFLAGS) -I$(SRC_DIR) $(SRC_DIR)/tests/test_drm_render.c -o $@

test-meteoritd-qemu:
	$(PYTHON) $(SRC_DIR)/tests/test_meteoritd_qemu.py

test-gfx006-3d:
	$(PYTHON) $(SRC_DIR)/tests/test_gfx006_3d.py

test-meteorit-baseline:
	$(PYTHON) $(SRC_DIR)/tests/test_meteorit_baseline.py

.PHONY: graphics meteorit
graphics meteorit: $(SYSTEM_METEORIT_STAMP)
	@echo "📦 Подсистема Meteorit собрана: $(SYSTEM_METEORIT_DIR)"

# =============================================================================
# Programs: separate user-space ELFs in programs/ (унифицированная сборка)
# =============================================================================
# Контракт (полностью — Documents/PROGRAMS.md):
#   programs/<name>/   все *.c/*.S/*.s в корне каталога = исходники программы;
#                      необязательно extra_sources.txt (доп. исходники от корня
#                      репозитория, напр. переиспользовать drivers/.../part.c),
#                      program.ld/crt0.S/libdelta.c — свои замены общих.
#   programs/common/   общие crt0.S (вызывает delta_main), program.ld (@0x400000),
#                      libdelta.* (обёртки над syscall/sysret) и string.c — линкуются
#                      в каждую программу, если она не заменила их своими.
#   programs/<name>.elf  результат сборки; сюда же можно просто положить
#                      готовый ELF — Makefile скопирует его на диск в
#                      /programs/<name>.elf без пересборки (правило $(DISK_IMG)).
# Внутри DeltaOS программа запускается загрузчиком kernel/elf.c, общается
# с ядром через syscall/sysret (kernel/syscall.h) и завершается возвратом из
# delta_main() или delta_exit(). Запуск из shell: ./<name>.elf [устройство]
# в каталоге programs или /programs/<name>.elf [устройство] (см. shell.c).

# Правило компиляции одного объектного файла программы $(1) из исходника $(2).
# .c собирается PROG_CFLAGS с -Iprograms/$(1) -Iprograms/common, .S/.s — просто
# ассемблером gcc. Базовое имя объекта должно быть уникально в пределах
# программы (объект: distr/programs/$(1)/<basename>.o).
define OBJECT_RULE
$(PROG_BUILD_DIR)/$(1)/$(basename $(notdir $(2))).o: $(2) $(MAKEFILE_DIR)/Makefile $(PROG_COMMON_DIR)/libdelta.h $(PROG_COMMON_DIR)/deltaipc.h $(PROG_COMMON_DIR)/meteorit_tui.h $(SRC_DIR)/system/meteorit-gl/include/meteorit_gl.h $(SRC_DIR)/system/meteorit2d/include/meteorit2d.h $(SRC_DIR)/system/meteorit-gui/include/meteorit_gui.h $(SRC_DIR)/system/meteorit-tui/include/meteorit_tui.h $(SRC_DIR)/system/meterorit-widgets/include/meterorit_widgets.h $(SRC_DIR)/system/meterorit-widgets/src/mw_internal.h $(SRC_DIR)/kernel/syscall.h $(SYSTEM_METEORIT_SRC)/include/meteorit/meteorit.h $(SYSTEM_METEORIT_SRC)/include/GL/dgl.h $(SYSTEM_METEORIT_SRC)/include/GL/gl.h | $(PROG_BUILD_DIR)/$(1)
	$(if $(filter %.c,$(2)),$(CC) -I$(PROGRAMS_DIR)/$(1) $(PROG_CFLAGS) -c $$< -o $$@,$(CC) -m64 -fno-pie -fno-pic -c $$< -o $$@)
endef

# Линковка одной программы $(1) -> programs/$(1).elf (+ все её объекты).
define PROGRAM_TEMPLATE
$(call program_elf_path,$(1)): $(call program_objs,$(1)) $(call program_common_objs,$(1)) $(call program_ldscript,$(1)) $(MAKEFILE_DIR)/Makefile $(if $(filter $(1),$(MUSL_PROGRAMS)),$(MUSL_STAMP))
	@mkdir -p $$(dir $$@)
	@echo "🔗 Linking $(call program_elf_path,$(1))..."
	$(LD) -m elf_x86_64 -T $(call program_ldscript,$(1)) --gc-sections $(if $(filter $(1),$(MUSL_PROGRAMS)),$(MUSL_CRT1)) $(call program_objs,$(1)) $(call program_common_objs,$(1)) $(if $(filter $(1),$(MUSL_PROGRAMS)),$(MUSL_LIBC)) `$(CC) -m64 -print-libgcc-file-name` -o $$@
	@ls -lh $$@
$(foreach s,$(call program_srcs,$(1)),$(eval $(call OBJECT_RULE,$(1),$(s))))
endef

$(foreach p,$(PROGRAM_NAMES),$(eval $(call PROGRAM_TEMPLATE,$(p))))
# Цель-агрегат: собрать все программы (собранные из исходников включаются
# по $(BUILT_PROGRAM_ELFS), готовые programs/*.elf — как есть).
.PHONY: programs
programs: $(ALL_PROGRAM_ELFS)
	@echo "📦 Программы готовы: $(ALL_PROGRAM_ELFS)"

# Общие объекты из programs/common/ (переиспользуются всеми программами).
$(PROG_BUILD_DIR)/common/libdelta.o: $(PROG_COMMON_DIR)/libdelta.c $(PROG_COMMON_DIR)/libdelta.h $(SRC_DIR)/kernel/syscall.h $(SRC_DIR)/kernel/ipc.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/deltaipc.o: $(PROG_COMMON_DIR)/deltaipc.c $(PROG_COMMON_DIR)/deltaipc.h $(PROG_COMMON_DIR)/libdelta.h $(SRC_DIR)/kernel/ipc.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/delta_media_decoder_client.o: $(SRC_DIR)/system/deltaMediaDecoder/src/delta_media_decoder_client.c $(SRC_DIR)/system/deltaMediaDecoder/include/delta_media_decoder.h $(PROG_COMMON_DIR)/resources.h $(PROG_COMMON_DIR)/libdelta.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/meteorit_bus.o: $(PROG_COMMON_DIR)/meteorit_bus.c $(PROG_COMMON_DIR)/meteorit_bus.h $(PROG_COMMON_DIR)/deltaipc.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -I$(PROG_COMMON_DIR) -c $< -o $@

$(PROG_BUILD_DIR)/common/deltagfx.o: $(PROG_COMMON_DIR)/deltagfx.c $(PROG_COMMON_DIR)/deltagfx.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -I$(PROG_COMMON_DIR) -c $< -o $@

$(PROG_BUILD_DIR)/common/deltagfx_render.o: $(PROG_COMMON_DIR)/deltagfx_render.c $(PROG_COMMON_DIR)/deltagfx_render.h $(PROG_COMMON_DIR)/deltagfx.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -I$(PROG_COMMON_DIR) -c $< -o $@

$(PROG_BUILD_DIR)/common/deltaway.o: $(PROG_COMMON_DIR)/deltaway.c $(PROG_COMMON_DIR)/deltaway.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/deltaway_drm.o: $(PROG_COMMON_DIR)/deltaway_drm.c $(PROG_COMMON_DIR)/deltaway.h $(PROG_COMMON_DIR)/libdelta.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/dinput.o: $(PROG_COMMON_DIR)/dinput.c $(PROG_COMMON_DIR)/dinput.h $(SRC_DIR)/kernel/syscall.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/dsys.o: $(PROG_COMMON_DIR)/dsys.c $(PROG_COMMON_DIR)/dsys.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR)/common/crt0.o: $(PROG_COMMON_DIR)/crt0.S $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) -m64 -fno-pie -fno-pic -c $< -o $@

$(PROG_BUILD_DIR)/common/string.o: $(SRC_DIR)/drivers/filesystem/fatfs/string.c $(SRC_DIR)/drivers/filesystem/fatfs/string.h $(MAKEFILE_DIR)/Makefile | $(PROG_BUILD_DIR)/common
	$(CC) $(PROG_CFLAGS) -c $< -o $@

$(PROG_BUILD_DIR) $(PROG_BUILD_DIR)/common: $(MUSL_STAMP)
	@mkdir -p $@

# Каталоги объектов программ: distr/programs/<name>/
$(PROG_BUILD_DIR)/%: $(MUSL_STAMP)
	@mkdir -p $@

# Ensure build directory exists
$(BUILD_DIR):
	@mkdir -p $@ $(BOOT_DIR) $(KERNEL_DIR)

# =============================================================================
# musl (порт libc для DeltaOS)
# =============================================================================
$(MUSL_STAMP): $(SRC_DIR)/system/musl/build.sh $(SRC_DIR)/third_party/musl/configure $(MUSL_PORT_FILES)
	@echo "🧱 Building musl port..."
	sh $(SRC_DIR)/system/musl/build.sh $(MUSL_DIR)
	@touch $@

.PHONY: musl
musl: $(MUSL_STAMP)

# =============================================================================
# Clean targets
# =============================================================================
clean:
	@echo "🧹 Cleaning build artifacts..."
	@rm -rf $(BUILD_DIR)
	@rm -f $(BUILT_PROGRAM_ELFS)

# =============================================================================
# Help
# =============================================================================
help:
	@echo "deltaos - Simple x86_64 OS (long mode)"
	@echo ""
	@echo "Usage: make [target]"
	@echo ""
	@echo "Targets:"
	@echo "  all, build, image - Создать загрузочный образ диска exFAT (default)"
	@echo "  iso               - Создать загрузочный ISO (BIOS/UEFI, Joliet, /programs, нужен только python3)"
	@echo "  run, qemu         - Собрать и запустить в QEMU (GTK)"
	@echo "  run-headless      - Запуск без дисплея с debugcon в stdio"
	@echo "  run-iso           - Запустить ISO в QEMU как CD-ROM (GTK)"
	@echo "  run-iso-headless  - Запуск ISO без дисплея с debugcon в stdio"
	@echo "  uefi              - Создать GPT/ESP-образ (UEFI, нужен clang/lld-link, parted, mkfs.fat/mcopy)"
	@echo "  run-uefi          - Запустить ESP-образ в QEMU под OVMF (GTK)"
	@echo "  run-uefi-headless - Запуск UEFI без дисплея с debugcon в stdio"
	@echo "  run-debug         - Отладка ядра под GDB (QEMU -s -S + .gdbinit)"
	@echo "  test              - Все тесты: host + оставшиеся QEMU-тесты (test-host + test-qemu)"
	@echo "  test-host         - Все host-тесты (gcc/python)"
	@echo "  test-qemu         - Все оставшиеся QEMU-тесты"
	@echo "  test-matrix       - Таблица матрицы тестов (тип, группа, требования, агрегат; TEST-001)"
	@echo "  test-matrix-check - Проверить матрицу против Makefile и Documents/TESTING.md"
	@echo "  test-report       - Запустить раннер с логами и exit code (TEST_ARGS, по умолчанию host)"
	@echo "  static-check      - Проверка синтаксиса Python/shell-скриптов (compileall, sh -n)"
	@echo "  docs-check        - Проверка документации: ссылки, разметка, оглавление книги"
	@echo "  test-rtc, test-rtc-format, test-rtc-format-gnu, test-fs - Тесты"
	@echo "  test-fs           - Тесты путей файловой системы (host)"
	@echo "  test-fs-qemu      - Проверка FS-команд (mkdir/touch/ls/cat) в QEMU"
	@echo "  test-vfs          - Host-тест VFS: типы объектов, object_info_t, монтирования"

	@echo "  test-hal          - Host-тест базового HAL: реестр устройств, open/close/ioctl, devfs-мост"
	@echo "  test-lcompat      - Host-тест Linux Driver Compatibility Layer: транслятор HAL, символы и зависимости модулей"
	@echo "  test-lcompat-types- Host-тест типов драйверов: input, DRM/KMS, ALSA PCM и network netdev"
	@echo "  test-driver-dirs  - Host-тест структуры /drivers/: канонические каталоги, README и legacy-драйверы"
	@echo "  test-amd-drivers  - Host-тест AMD GPU/chipset-драйверов: манифесты, политики, ID и режимы"
	@echo "  test-driver-pkg   - Host-тест разбора driver_manifest.json внешних драйверов"
	@echo "  test-driver-entry - Host-тест шаблона driver_entry.c и макроса DELTA_DRIVER_REGISTER"
	@echo "  test-driver-packages - Собрать тестовые пакеты *.drv (tests/drivers/*)"
	@echo "  test-vbox-drivers - QEMU/VirtualBox-тест внешних vboxguest (VMMDev) и vboxvideo"
	@echo "  test-chipset-qemu - QEMU-тест внешних драйверов чипсета (i440FX/PIIX3/SMBus)"
	@echo "  test-iso9660      - Host-тест ISO9660/Joliet драйвера CD/DVD (read-only)"
	@echo "  test-cdrom        - Проверка чтения ISO9660 с CD в QEMU (ls, read-only)"
	@echo "  test-nano         - Проверка редактора nano (запуск, UI, ^X выход, запись файла) в QEMU"
	@echo "  test-boot         - Проверка загрузки BIOS-HDD (exFAT) в QEMU"
	@echo "  test-iso          - Проверка ISO (Joliet, /programs, запуск программы с CD) в QEMU"
	@echo "  test-uefi         - Проверка UEFI/OVMF: GPT-диск и SATA CD ISO в QEMU"
	@echo "  test-legacy       - Проверка legacy BIOS-загрузки (exFAT HDD и ISO, E820/RSDP)"
	@echo "  test-status       - Проверка панели и date в QEMU"
	@echo "  test-printk       - Host-тесты раннего printk/klog (пункт 1.1.4)"
	@echo "  test-printk-qemu  - Проверка printk-баннера в debugcon под QEMU"
	@echo "  test-physmem      - Host-тест физического аллокатора (bitmap)"
	@echo "  test-physmem-qemu - Проверка инициализации физ. памяти в QEMU (маркеры GMAPKCY)"
	@echo "  test-vmem         - Host-тесты виртуальной памяти и CoW (пункт 1.2.2)"
	@echo "  test-vmem-qemu    - Проверка включения paging в QEMU (маркеры GMAPKCYV)"
	@echo "  test-page-protection-qemu - Ring3 #PF при записи в RO-страницу и исполнении NX-стека"
	@echo "  test-heap         - Host-тесты slab-кучи: kmalloc/kfree, пулы, статистика (пункт 1.2.3)"
	@echo "  test-heap-qemu    - Проверка инициализации кучи в QEMU (маркеры GMAPKCYVH)"

	@echo "  test-shell-qemu   - Проверка стрелок, Backspace и истории команд shell (10 записей)"
	@echo "  test-keyinput     - Host-тест перевода клавиш в байты stdin (SYS_READ fd=0)"
	@echo "  test-sched        - Host-тест PCB, кадров, MLFQ и планировщика (пункты 1.4.1–1.4.3)"
	@echo "  test-smp          - Host-тест топологии SMP (ACPI MADT, CPUID fallback)"
	@echo "  test-process      - Host-тест процессов: fork/exec/wait/exit, группы процессов"
	@echo "  test-threads      - Host-тест потоков, TLS, mutex и semaphore"
	@echo "  test-ipc          - Host-тест IPC: pipes, signals, shared memory, message queues"
	@echo "  test-deltaipc     - Host-тест DeltaIPC: протокол, сериализация, D-Bus адаптер"
	@echo "  test-meteorit-ipc - Host-тест этапа 2: конверт, сообщения, ACL, generation, очередь/SurfaceLost"
	@echo "  meteoritd-test - Host-тест этапа 3: scene graph, z-order, damage, buffers, grab, modeset"
	@echo "  test-meteoritd-qemu - QEMU-тест этапа 3/4/9.6.1/9.6.3/9.6.4: meteoritd, DRM scene, modeset, DeltaMemObject zero-copy, perf-гейт, scroll_us, COMMIT p95, glcube FPS, input→present и burst ввода (METEORIT_QEMU_ACCEL=tcg|kvm)"
	@echo "  test-meteorit-memory - Host-тест этапа 4: DeltaMemObject, pitch, домены, fence/sync, cmd_queue"
	@echo "  test-meteorit-registry - Host-тест 10.1.2: системный реестр DeltaMemObject (права/генерации/map/exit/BO)"
	@echo "  test-delta-fmt      - Host-тест 10.1.3: канонические форматы, альфа-правила, конверсии, NV12-задел"
	@echo "  test-meteorit-compute - Host-тест этапа 7/T2: Vulkan/OpenCL заделы на DeltaMemObject и org.deltaos.Compute"
	@echo "  test-gpu-contract  - Host-тест этапа 7/7.1.1/9.5.4: контракт GPU-драйверов, 2D/cursor plane, vblank, DRM caps"
	@echo "  test-meteorit-sdk - Host-тест 5.T2: протокол клиента, ответы, ошибки и события meteoritd"
	@echo "  test-abi          - Host-тест 10.1.1: ABI-версии, handle/generation, права, wire v2/legacy shim, backend-контексты и единый enum ошибок"
	@echo "  test-blitter      - Host-тест 9.3.6/9.6.1: общие CPU-примитивы (fill/copy/swap/swap_rb_or/blend/scale)"
	@echo "  test-meteorit2d   - Host-тест 5.3: libmeteorit2d (m2d_region_* и m2d_* blitter-примитивы)"
	@echo "  test-meteorit-gui - Host-тест 5.4: libmeteorit-gui (UTF-8/упаковка/геометрия виджетов)"
	@echo "  test-meterorit-widgets - Host-тест библиотеки meterorit-widgets (логика 26 виджетов)"
	@echo "  test-meteorit-gl  - Host-тест 5.5: libmeteorit-gl (выбор бэкенда DGL/virgl по умолчанию)"
	@echo "  test-meteorit-vulkan - Host-тест 5.6: libmeteorit-vulkan (software-бэкенд, venus fallback, fill/copy)"
	@echo "  test-dgl-host     - Host-тест 9.3: математика/MVP, растеризатор, 2D и текстуры DGL"
	@echo "  test-wayland      - Host-тест Wayland-протокола (4.2.1/4.2.2): wire, wl_display/registry, surface/buffer, wl_shm/wl_drm, xdg_shell, decorations, gtk_shell"
	@echo "  test-scrollback-qemu - Проверка прокрутки истории консоли (PgUp/PgDn) в QEMU"
	@echo "  test-shell-gl-qemu - Проверка TUI/GL-рендера окна shell (панель задач WM, текст, курсор, прокрутка) в QEMU"
	@echo "  test-mouse-cursor - Host-тест генератора SVG-курсора и заголовка mouse_cursor.h"
	@echo "  test-shell-commands-qemu - Проверка lsblk/lsusb/cp/mv/rename/dmesg и help shell"
	@echo "  test-dtty-qemu - Проверка цепочки deltaInit -> meteoritd/WM -> DeltaTerminal (cmd.elf) -> deltaos_comand_line_interpretator в QEMU"
	@echo "  test-mc-qemu      - Проверка mc (две панели, мышь, просмотр, выход) в QEMU"
	@echo "  test-btop-qemu    - Проверка btop (UI, графики, мышь, меню, фильтр, выход) в QEMU"
	@echo "  test-exceptions   - Host-тесты обработчиков исключений: #PF/#DE/#GP, стек (пункт 1.3.2)"
	@echo "  test-bsod         - Host-тест диагностики BSOD: регистры, stack trace, fallback COM1/debugcon (INT-002)"
	@echo "  programs          - Собрать все программы из programs/ (см. Documents/PROGRAMS.md)"
	@echo "  clean             - Удалить артефакты сборки (готовые programs/*.elf не трогает)"
	@echo "  help              - Эта справка"
	@echo ""
	@echo "Output:"
	@echo "  $(DISK_IMG) - Загрузочный образ BIOS-диска с разделом exFAT"
	@echo "  $(ISO_IMG) - Загрузочный ISO-образ BIOS/CD (El Torito, KERNEL.BIN внутри)"
	@echo "  $(KERNEL_ELF) - Ядро ELF с символами (для отладки)"
	@echo "  $(ESP_IMG) - GPT-образ с FAT32 ESP (BOOTX64.EFI + /system/KERNEL.BIN)"
	@echo "  $(KERNEL_BIN) - Плоский бинарник ядра"
	@echo "  programs/*.elf    - Пользовательские программы (собранные или готовые; на диск - в /programs/)"
