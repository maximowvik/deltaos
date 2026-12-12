# 💿 DeltaOS — собственная 32-битная операционная система на x86

[![Build](https://img.shields.io/badge/build-Makefile-blue.svg)](Makefile)
[![Arch](https://img.shields.io/badge/arch-x86_32-green.svg)](kernel/)
[![License](https://img.shields.io/badge/license-MIT-green.svg)](LICENSE)
[![QEMU](https://img.shields.io/badge/tested-QEMU-yellow.svg)](https://www.qemu.org/)

**Автор:** Виктор Максимов (@maximowvik)  
**Статус:** В разработке  
**Язык документации:** Русский

---

## 1. О проекте

**DeltaOS** — лёгкая операционная система, написанная с нуля для архитектуры x86 в защищённом режиме (32-bit).  
Проект включает кастомный загрузчик (BIOS Legacy + UEFI), собственное ядро с оболочкой, драйверы файловых систем (FAT32, NTFS), пользовательские ELF-программы и набор инструментов для сборки и запуска под QEMU.

Цель проекта — изучение и разработка полноценной ОС «под железо»: от загрузчика до пользовательского пространства.

### 1.1 Что реализовано на данный момент

- 🖥 **Загрузчик BIOS:** MBR → VBR → FAT32-раздел → `BOOT.BIN` → `KERNEL.BIN` (в protected mode)
- 💿 **Загрузчик ISO:** El Torito (без эмуляции), только `python3` — без `xorriso`
- 🟢 **UEFI-загрузчик:** ESP-образ с `BOOTX64.EFI` (x86_64 Windows PE32+) + OVMF
- 🐧 **Ядро (32-bit, freestanding):** планировщик-заглушка, VGA-текстовый вывод, прерывания (IDT), ACPI, RTC, системные вызовы (int 0x80), паника, статус-панель
- 💾 **Файловые системы:** FAT32 (чтение/запись на диск-образ), NTFS (через GRUB-драйвер: `ntfs.c`, `fshelp.c`)
- 📦 **ELF-загрузка программ:** ядро загружает пользовательские ELF (адрес `0x400000`) через `kernel/elf.c`
- ⌨ **Ввод:** PS/2 клавиатура, оболочка (`shell.c`) с командами
- 🔧 **Пользовательская программа:** `cfdisk` — редактор таблиц разделов (отдельный ELF)
- 🧪 **Тесты:** загрузка (BIOS/UEFI/ISO), файловая система, паника, RTC, статус

---

## 2. Архитектура системы

### 2.1 Общая схема загрузки и исполнения

```
┌─────────────────────────────────────────────────────────────┐
│                      Userland (programs/)                   │
│                   cfdisk.elf (ELF, 0x400000)                │
├─────────────────────────────────────────────────────────────┤
│                    Kernel (protected mode, 0x10000)         │
│  entry.asm → kernel.c → shell, syscalls, VGA, IDT, ACPI, RTC│
│  fs: FAT32, NTFS (GRUB shim), block devices, part tables   │
├─────────────────────────────────────────────────────────────┤
│                    Bootloader (BOOT.BIN)                    │
│  GDT → IDT → VBE → protected mode → jump to kernel          │
├─────────────────────────────────────────────────────────────┤
│                    BIOS / UEFI firmware                     │
│  MBR (Legacy)  |  El Torito (ISO)  |  OVMF + ESP (UEFI)   │
└─────────────────────────────────────────────────────────────┘
```

### 2.2 Тип ядра

**Монолитное ядро в защищённом режиме** с модульной структурой:

- Критичные подсистемы (ввод-вывод, файловая система, прерывания) — в `kernel-space`
- Пользовательские программы — отдельные ELF-бинарники, загружаются по фиксированному адресу `0x400000`
- Системные вызовы (syscall) — через `int 0x80` (`kernel/syscall.c`, `syscall_asm.S`)

---

## 3. Быстрый старт

### 3.1 Требования для сборки

| Инструмент | Назначение |
|:-----------|:-----------|
| `nasm` | Ассемблер загрузчика и entry-точки ядра |
| `gcc` (с `-m32`) | Компилятор ядра и программ |
| `ld` | Линковка ядра (скрипт `kernel/kernel.ld`) |
| `objcopy` | Конвертация ELF → бинарный образ |
| `dd`, `mkfs.fat`, `mcopy`, `mmd` | Создание FAT32-образа диска |
| `qemu-system-i386` | Запуск под QEMU (BIOS/Legacy) |
| `qemu-system-x86_64` + `OVMF.fd` | Запуск под UEFI |
| `python3` | Сборка ISO (`tools/make_iso.py`) |
| `clang` + `lld-link` | Сборка UEFI-загрузчика (`BOOTX64.EFI`) |

### 3.2 Сборка и запуск

```bash
# Клонирование репозитория
git clone https://github.com/maximowvik/deltaos.git
cd deltaos

# Сборка загрузочного образа диска (по умолчанию)
make

# Запуск в QEMU (GTK)
make run

# Запуск без дисплея (debugcon в stdio)
make run-headless

# Сборка и запуск ISO-образа (BIOS/CD)
make iso
make run-iso

# Сборка и запуск UEFI (OVMF)
make uefi
make run-uefi

# Очистка артефактов сборки
make clean
```

> Все образы собираются в каталог `os/` (добавлен в `.gitignore`).

### 3.3 Доступные цели `make`

| Цель | Описание |
|:-----|:---------|
| `all`, `build`, `image` | Собрать загрузочный образ FAT32-диска (`os/simple_disk.img`) |
| `iso` | Собрать загрузочный ISO (`os/deltaos.iso`) |
| `run`, `qemu` | Собрать и запустить в QEMU (GTK) |
| `run-headless` | Запуск без дисплея с `debugcon` в stdio |
| `run-iso` / `run-iso-headless` | Запуск ISO в QEMU как CD-ROM |
| `uefi` / `run-uefi` | Собрать и запустить ESP-образ под OVMF (UEFI) |
| `run-uefi-headless` | Запуск UEFI без дисплея |
| `test-boot` | Проверка загрузки FAT32 в QEMU |
| `test-iso` | Проверка сборки и загрузки ISO |
| `test-uefi` | Проверка загрузки UEFI/OVMF |
| `test-legacy` | Проверка legacy BIOS (FAT32 HDD + ISO, E820/RSDP) |
| `test-status` | Проверка панели и даты в QEMU |
| `test-fs` / `test-fs-qemu` | Тесты файловой системы |
| `test-panic` | Тест функции паники ядра |
| `clean` | Удалить артефакты сборки |
| `help` | Справка по целям Makefile |

---

## 4. Структура проекта

```
deltaos/
├── Makefile              # Сборка образа, ядра, программ, тестов
├── README.md             # Этот файл
├── .gitignore            # Игнорирует каталог os/ (сборка)
├── boot/                 # Загрузчик (BIOS Legacy + UEFI + ISO)
│   ├── mbr.asm           # Master Boot Record
│   ├── vbr.asm           # Volume Boot Record (FAT32)
│   ├── fat32.asm         # Расширение VBR / FAT32 код
│   ├── bootloader.asm    # BOOT.BIN — загрузчик ядра
│   ├── iso_boot.asm      # El Torito загрузочный сектор для CD
│   ├── efi/main.c        # UEFI-загрузчик (x86_64 Windows PE32+)
│   ├── efi/pm32.S        # Переход в protected mode из UEFI
│   ├── efi.h, bootinfo.h # Заголовочные файлы UEFI
│   ├── gdt.asm, idt.asm  # GDT / IDT для загрузчика
│   ├── print.asm, vbe.asm, biosinfo.asm, data.asm, disk.asm, layout.inc, fat16.asm
├── kernel/               # Ядро (32-bit protected mode)
│   ├── kernel.c          # Точка входа ядра, основной цикл
│   ├── entry.asm         # Точка входа (переход в protected mode)
│   ├── kernel.ld         # Скрипт линковщика (адрес загрузки 0x10000)
│   ├── shell.c           # Пользовательская оболочка
│   ├── shell.h
│   ├── syscall.c, syscall.h, syscall_asm.S   # Системные вызовы (int 0x80)
│   ├── idt.c, idt.h, idt_asm.S               # Таблица дескрипторов прерываний
│   ├── vga.c             # VGA-текстовый вывод
│   ├── acpi.c            # ACPI (RSDP, события питания)
│   ├── rtc.c, rtc.h      # Real-Time Clock
│   ├── rtc_format.c, rtc_format.h            # Форматирование времени RTC
│   ├── status.c, status.h                    # Статус-панель ядра
│   ├── panic.c, panic.h                      # Обработка критических ошибок
│   ├── elf.c, elf.h            # Загрузка пользовательских ELF-программ
│   ├── fs.c, part.c, block.c, ff.c ...       # Драйверы ФС (FAT32/NTFS)
│   ├── ata.c, ahci.c, pci.c, floppy.c, raid.c # Блочные устройства
│   └── version.h
├── drivers/              # Драйверы (видео, ввод, файловая система)
│   ├── vga.c
│   ├── interrupts.c
│   ├── input/keyboard/ps2.c, keyboard.c      # PS/2 клавиатура
│   ├── filesystem/     # VFS, FAT32 (ff.c), NTFS (GRUB shim), block, part
│   └── ...
├── programs/             # Пользовательские ELF-программы
│   ├── cfdisk/         # cfdisk — редактор разделов
│   ├── cfdisk.elf      # Собранная ELF-программа cfdisk
│   └── program.ld      # Скрипт линковки (адрес 0x400000)
├── tools/                # Вспомогательные инструменты
│   ├── make_iso.py     # Сборка ISO без xorriso
│   └── test_rtc.c
├── tests/                # Тесты (QEMU + Python + C)
│   ├── test_boot_fat32_qemu.py
│   ├── test_iso_qemu.py
│   ├── test_uefi_qemu.py
│   ├── test_legacy_qemu.py
│   ├── test_fs_qemu.py
│   ├── test_status_qemu.py
│   └── test_panic.c
├── os/                   # Сборочная директория (игнорируется git)
│   ├── simple_disk.img # Загрузочный образ BIOS-диска (FAT32)
│   ├── deltaos.iso     # Загрузочный ISO-образ
│   ├── esp.img         # ESP-образ для UEFI
│   └── BOOTX64.EFI     # UEFI-приложение
└── Documents/            # Документация проекта
    ├── DeltaOS_Design_Document.md   # Полный дизайн-документ ОС
    └── DeltaOS_TODO.md              # Список задач по фазам разработки
```

---

## 5. Документация

| Документ | Описание |
|:---------|:---------|
| [`Documents/DeltaOS_Design_Document.md`](Documents/DeltaOS_Design_Document.md) | Полный дизайн-документ DeltaOS: архитектура, ядро, файловая система, сеть, безопасность, графика, пользовательское пространство, пакетный менеджер, дорожная карта |
| [`Documents/DeltaOS_TODO.md`](Documents/DeltaOS_TODO.md) | Список задач (ТОDO) по фазам разработки с чеклистами |

---

## 6. Roadmap разработки

Основные этапы (из [`DeltaOS_Design_Document.md`](Documents/DeltaOS_Design_Document.md)):

| Фаза | Название | Содержание |
|:-----|:---------|:-----------|
| 1 | Ядро | Базовое ядро, планировщик, память, VFS, системные вызовы |
| 2 | HAL и драйверы | HAL API, DRM/KMS, драйверы ввода |
| 3 | Сеть | TCP/IP стек, Wi-Fi |
| 4 | Графика | Compositor, Wayland-слой, GTK4 |
| 5 | Userland | Кастомный GNOME Shell, приложения, инсталлятор |
| 6 | Доп. системы | Пакетный менеджер, обновления, питание, логирование |
| 7 | Персонализация | Темы, иконки, локализация, доступность |
| 8 | Тестирование | Security audit,ベンчмарки, исправление багов |

Итого: примерно 16 месяцев до первого стабильного релиза.

---

## 7. Лицензия

Проект распространяется под лицензией **MIT**.  
Подробности — в файле `LICENSE` (добавьте файл при необходимости).

---

## 8. Связь

- **Автор:** Виктор Максимов  
- **GitHub:** [@maximowvik](https://github.com/maximowvik)  
- **Репозиторий:** [github.com/maximowvik/deltaos](https://github.com/maximowvik/deltaos)

---

> 💡 *Совет:* чтобы запустить проект из любого каталога, используйте:\
> `make -f /путь/к/deltaos/Makefile iso`
