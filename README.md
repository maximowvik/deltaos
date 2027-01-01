# 💿 DeltaOS — собственная 64-битная операционная система на x86_64

[![Build](https://img.shields.io/badge/build-Makefile-blue.svg)](Makefile)
[![Arch](https://img.shields.io/badge/arch-x86_64-green.svg)](kernel/)
![License](https://img.shields.io/badge/license-MIT-green.svg)
[![QEMU](https://img.shields.io/badge/tested-QEMU-yellow.svg)](https://www.qemu.org/)

- **Автор:** Виктор Максимов (@maximowvik)
- **Статус:** В разработке
- **Язык документации:** Русский

---

## С чего начать

**DeltaOS** — учебная 64-битная операционная система для x86_64, написанная с нуля: свой загрузчик (BIOS Legacy и UEFI), собственное ядро с оболочкой, драйверы файловых систем, пользовательские ELF-программы и инструменты сборки под QEMU.

Если вы впервые открыли проект, идите по этим шагам:

1. Прочитайте обзор в разделе [«1. О проекте»](#1-о-проекте) ниже.
2. Соберите и запустите систему по разделу [«3. Быстрый старт»](#3-быстрый-старт): минимально нужны `make` и `make run` (пользователю Linux с QEMU).
3. Перейдите к учебнику по подсистемам — [Documents/os/README.md](Documents/os/README.md). Это оглавление книги: загрузчик, память, прерывания, планировщик, процессы, IPC, файловая система, HAL, драйверы, графика и API.
4. Для разработки программ смотрите [Documents/PROGRAMS.md](Documents/PROGRAMS.md), для тестирования — [Documents/TESTING.md](Documents/TESTING.md).

---

## 1. О проекте

**DeltaOS** — лёгкая операционная система, написанная с нуля для архитектуры x86_64 в 64-битном режиме (long mode).
Проект включает кастомный загрузчик (BIOS Legacy + UEFI), собственное ядро с оболочкой, драйверы файловых систем (exFAT, FAT32/16, NTFS), пользовательские ELF-программы и набор инструментов для сборки и запуска под QEMU.

Цель проекта — изучение и разработка полноценной ОС «под железо»: от загрузчика до пользовательского пространства.

### 1.1 Что реализовано на данный момент

- 🖥 **Загрузчик BIOS:** MBR → exFAT VBR → `/system/BOOT.BIN` → `/system/KERNEL.BIN` (переход в long mode через `boot/longmode.asm`); системный диск DeltaOS — exFAT
- 💿 **Загрузчик ISO:** El Torito (без эмуляции), только `python3` — без `xorriso`
- 🟢 **UEFI-загрузчик:** ESP-образ с `BOOTX64.EFI` (x86_64 Windows PE32+) + OVMF; прямой long-mode переход в ядро
- 🐧 **Ядро (x86_64 long mode, freestanding):** вытесняющий MLFQ-планировщик задач (140 приоритетов 0–139, aging, демоушен, таймерная преемпция, yield, SMP-модель: per-CPU очереди, affinity, load balancing), менеджер процессов (fork/exec/wait/exit, группы процессов; изолированные адресные пространства ELF и user-space fork/exec/wait), потоки (kernel threads, pthreads-совместимые user threads, TLS, mutex/semaphore), IPC (pipes, signals, shared memory, message queues), DeltaIPC (бинарный протокол, сериализация и D-Bus адаптер), VFS (типизированные объекты и object_info_t), DeltaFS (суперблок, inode table, CoW и журнал), 4-уровневый paging и физический аллокатор с поддержкой RAM >4 ГиБ, VGA-текстовый вывод, прерывания (IDT), ACPI, RTC, 64-битные системные вызовы (`syscall`/`sysret`, MSR STAR/LSTAR/FMASK), паника, статус-панель
- 🧱 **Базовый HAL (2.1.1):** реестр устройств (`hal_register_device`/`hal_unregister_device`), дескрипторы `hal_device_t`, `hal_device_open/close/ioctl/read/write`, мост к devfs и fallback для `/dev`/`/disks`-путей (`kernel/hal.{h,c}`)
- 🔌 **User-space драйверы (2.1.2):** менеджер `usrdrv` (`kernel/usrdrv.{h,c}`): загрузка ELF-драйверов отдельными процессами, версионирование (`major.minor[.patch]`) и ABI, sandbox-allowlist syscall, кооперативная выгрузка через IPC и crash recovery с лимитом перезапусков; syscall 130–133 и обёртки `delta_userdrv_*`
- 🧩 **Linux Driver Compatibility Layer (2.2.1):** `kernel/lcompat.{h,c}` — конвертер `linuxk_open/read/write/ioctl/close` → HAL и адаптер Linux `file_operations` → `hal_device_ops_t`, менеджер user-space модулей с зависимостями/циклами и таблица символов (встроенные `linuxk_*`, импорты/экспорты модулей); syscall 134–137 и `delta_lxmod_*`
- 🎛 **Типы драйверов (2.2.2):** `kernel/lcompat_types.{h,c}` — реестры и адаптеры input (события `EV_KEY/REL/ABS`), DRM/KMS (`mode_set/page_flip/dpms`), ALSA PCM (`set_params/read/write/trigger`, встроенный `sndnull`) и network netdev (MAC/MTU/TX/RX, встроенный loopback `lo`); поле `driver_type` в метаданных модулей
- 📁 **Структура драйверов (2.3.1):** канонические каталоги `drivers/input/`, `drivers/block/`, `drivers/net/`, `drivers/gpu/`, `drivers/audio/`, `drivers/usb/`, `drivers/virt/` с README; legacy-пути `drivers/storage/` и `drivers/video/` сохранены
- 📦 **Внешние пакеты драйверов:** `/system/drivers/<name>/` с `driver_manifest.json`, ELF64 `<name>.drv`, `*.conf` и доп. файлами; SDK `drivers/common/driver_entry.{h,c}` и макрос `DELTA_DRIVER_REGISTER`; сборка `make drivers`, загрузка и проверка при старте, BSOD `0xC0`/`0xC1`/`0xC2` при битом пакете, sandbox-нарушении или падении драйвера; при пустом `/system/drivers/` shell работает на встроенных драйверах ядра
- 🖥️ **Внешние драйверы QEMU:** `qemu-vga` (QEMU std VGA / Bochs VBE 1280x1024x32, fallback 1024x768x32, через `SYS_DRV_FB_GET/SET`, MMIO framebuffer) и `qemu-ac97` (Intel 82801AA AC'97, DMA PCM Out 48 кГц stereo, проверка WAV); драйверный доступ к PCI/I/O/MMIO/DMA — только для `driver_id > 0`
- 🔊 **Аудиодрайверы ВМ и универсальный HDA:** `intel-hda` (PCI класс `0403`, CORB/RIRB, обход codec-виджетов DAC→pin, BDL DMA 48 кГц stereo S16 — QEMU/VirtualBox/VMware HDA и ноутбуки/матплаты), `es1371` (ES1370/ES1371/ES1373 — QEMU/VMware), `sb16` (Sound Blaster 16, ISA `0x220`, 8-bit DMA); новый syscall `SYS_DRV_PCI_FIND_CLASS` (147)
- 📦 **Внешние драйверы VirtualBox:** `vboxguest` (PCI `80EE:CAFE`, VMMDev: проверка `vmmdev_memory` и `VMMDEVREQ_GET_HOST_VERSION`) и `vboxvideo` (PCI `80EE:BEEF`, VBE 1024x768x32, framebuffer BAR0); при отсутствии устройств сообщают `device not present` и не блокируют загрузку
- 🧭 **Инициализация:** ядро запускает `deltaInit` (pid 1); он поднимает runlevels `sysinit → boot → default`, ждёт готовности `meteoritd` до запуска shell и графических программ; `power off` штатно завершает процессы и выгружает драйверы.
- 💾 **Файловые системы:** exFAT — основной системный диск и файлы пользователя (чтение/запись, `mkfs -t exfat`), FAT16/FAT32 — UEFI ESP и внешние тома, NTFS (через GRUB-драйвер: `ntfs.c`, `fshelp.c`)
- 📦 **ELF-загрузка программ:** ядро загружает пользовательские ELF64 x86_64 (адрес `0x400000`) через `kernel/elf.c`
- ⌨ **Ввод:** PS/2 и USB HID boot-клавиатура (UHCI, корневой порт и USB-хабы, автоповтор), PS/2 мышь (IntelliMouse-колесо) с SVG-курсором и прокруткой истории консоли в framebuffer
- 🐚 **Пользовательская программа:** `deltaos_comand_line_interpretator` — интерактивная оболочка (`/system/bin/deltaos_comand_line_interpretator.elf`), запускается при старте; приглашение командной строки, история команд и прокрутка колесом/PgUp/PgDn, команды делегируются kernel-бэкенду (`kernel/shell.c`)
- 🔧 **Пользовательская программа:** `cfdisk` — редактор таблиц разделов (отдельный ELF)
- 🗂 **Пользовательская программа:** `mc` — двухпанельный файловый менеджер в стиле Midnight Commander с мышью, просмотрщиком и базовыми операциями (`mkdir`/удаление)
- ✍️ **Пользовательская программа:** `nano` — текстовый редактор в стиле GNU nano (отдельный ELF; открытие/сохранение целых файлов через системные вызовы `SYS_FILE_READ`/`SYS_FILE_WRITE`, имя файла — аргументом: `./nano.elf /файл`)
- 🧪 **Тесты:** host-тесты (`tests/*.c`) и QEMU-тесты (`tests/test_*_qemu.py`); до графического режима и запуска shell ядро выполняет монохромный boot-самотест подсистем с Linux-подобными строками `[done] load ...` и итогом `BOOT SELF-TEST: PASS/FAIL` в VGA и COM1, а shell очищает экран перед стартом; также загрузка (BIOS/UEFI/ISO), файловая система, паника, RTC, статус, nano, мышь и SVG-курсор; матрица тестов, раннер с логами и CI-пайплайн описаны в `Documents/TESTING.md` (`make test-matrix-check`, `make static-check`)
- 🧩 **POSIX-совместимый слой:** `open/close/read/write/lseek`, `fork/exec/wait/exit`, `mmap/munmap`, `ioctl` (`programs/common/posix.h`, syscall 115–117)
- ⚙️ **DeltaOS-вызовы:** `delta_spawn/yield`, `delta_ipc_send/recv`, `delta_create_file/directory/device/blockdev`, `delta_driver_load/unload` (syscall 118–126, обёртки в `programs/common/libdelta.c`)

---

## 2. Архитектура системы

### 2.1 Общая схема загрузки и исполнения

```
┌─────────────────────────────────────────────────────────────┐
│                      Userland (programs/)                   │
│                   cfdisk.elf (ELF, 0x400000)                │
├─────────────────────────────────────────────────────────────┤
│                    Kernel (x86_64 long mode, 0x10000)        │
│  entry.asm → kernel.c → shell, syscalls, VGA, IDT, ACPI, RTC│
│  fs: exFAT (root), FAT32/16, NTFS, block devices, parts    │
├─────────────────────────────────────────────────────────────┤
│                    Bootloader (BOOT.BIN)                    │
│  GDT/IDT → текст 80x25 → long mode → jump to kernel          │
├─────────────────────────────────────────────────────────────┤
│                    BIOS / UEFI firmware                     │
│  MBR (Legacy)  |  El Torito (ISO)  |  OVMF + ESP (UEFI)   │
└─────────────────────────────────────────────────────────────┘
```

### 2.2 Тип ядра

**Монолитное 64-битное ядро (x86_64 long mode)** с модульной структурой:

- Критичные подсистемы (ввод-вывод, файловая система, прерывания) — в `kernel-space`
- Пользовательские программы — отдельные ELF-бинарники, загружаются по фиксированному адресу `0x400000`
- Системные вызовы — через `syscall`/`sysret` (`MSR_LSTAR` → `kernel/syscall_asm.S`, диспетчер `kernel/syscall.c`)

---

## 3. Быстрый старт

### 3.1 Необходимые инструменты для сборки и запуска

Сборка и запуск предполагают **Linux** и QEMU. Инструменты делятся на обязательные (без них не собирается даже обычный BIOS-образ), нужные только для ISO и тестов, и опциональные — только для UEFI-целей (`uefi`, `run-uefi`).

#### 3.1.1 Обязательные инструменты (сборка образа диска и запуск BIOS)

| Команда | Пакет | Назначение |
|:--------|:------|:-----------|
| `make` | `make` | Запуск сборки по `Makefile` |
| `nasm` | `nasm` | Ассемблер загрузчика и точки входа ядра |
| `gcc` (x86_64) | `gcc` | Компилятор ядра и программ (`-m64`) |
| `ld`, `objcopy` | `binutils` | Линковка ядра (скрипт `kernel/kernel.ld`) и конвертация ELF → бинарный образ |
| `dd`, `truncate` | GNU coreutils | Создание образа диска и запись загрузочных секторов |
| `exfatfs` | `tools/exfatfs` (собирается Makefile) | Форматирование и наполнение exFAT-раздела основного образа |
| `mkfs.fat`, `mcopy`, `mmd` | `dosfstools`, `mtools` | Только UEFI ESP / ISO-ESP образы (FAT16/FAT32) |
| `qemu-system-x86_64` | `qemu-system-x86` / `qemu-full` | Запуск в QEMU (цели `run`, `run-headless`) — только для запуска, сборке не нужен |

> ⚠️ Ядро и пользовательские программы собираются под x86_64 (`-m64`); `Makefile` линкует их с 64-битной `libgcc` (`$(CC) -m64 -print-libgcc-file-name`), пакет `gcc-multilib` больше не нужен.

#### 3.1.2 Инструменты для ISO и тестов

| Команда | Назначение |
|:--------|:-----------|
| `python3` | Сборка ISO (`tools/make_iso.py`) и QEMU-тесты из `tests/`. `xorriso`/`genisoimage` **не требуются** — ISO пишет сам скрипт |

Headless-запуск (`run-headless`, `test-fs-qemu` и т.д.) использует `-display none -debugcon stdio`, поэтому графический дисплей не нужен.

#### 3.1.3 Только для UEFI (опционально)

Требуются лишь для целей `uefi`, `run-uefi`, `run-uefi-headless`, `test-uefi`; без них BIOS- и ISO-образы собираются как обычно.

| Команда / файл | Назначение |
|:---------------|:-----------|
| `clang` | Компиляция UEFI-загрузчика (`boot/efi/main.c`, таргет x86_64-windows) |
| `lld-link` | Линковка `BOOTX64.EFI` (`/SUBSYSTEM:EFI_APPLICATION`) |
| `parted` | Создание GPT-разметки и ESP на образе `esp.img` |
| `qemu-system-x86_64` | Запуск UEFI под QEMU/OVMF |
| Прошивка OVMF (`OVMF*.fd`) | UEFI-прошивка; по умолчанию ожидается `/usr/share/ovmf/x64/OVMF.4m.fd`, переопределяется так: `make run-uefi OVMF_FD=/path/to/OVMF.fd` |

#### 3.1.4 Проверка установки

```bash
# Обязательные инструменты
for t in make nasm gcc ld objcopy dd python3 qemu-system-x86_64; do
    command -v "$t" >/dev/null || echo "ОТСУТСТВУЕТ: $t"
done

# 64-битный libgcc (должен существовать)
gcc -m64 -print-libgcc-file-name

# Опционально для UEFI
for t in clang lld-link parted qemu-system-x86_64; do
    command -v "$t" >/dev/null || echo "ОТСУТСТВУЕТ (UEFI): $t"
done
ls /usr/share/ovmf/x64/OVMF.4m.fd   # или укажите свой OVMF_FD=
```

Примеры установки:

```bash
# Arch Linux
sudo pacman -S base-devel nasm dosfstools mtools python qemu-full clang lld ovmf parted

# Debian / Ubuntu
sudo apt install build-essential nasm dosfstools mtools \
    python3 qemu-system-x86 clang lld ovmf parted
```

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

> Все образы собираются в каталог `distr/` (каталог внесён в `.gitignore`).

### 3.3 Доступные цели `make`

| Цель | Описание |
|:-----|:---------|
| `all`, `build`, `image` | Собрать загрузочный exFAT-образ (`distr/simple_disk.img`) |
| `iso` | Собрать загрузочный ISO (`distr/deltaos.iso`) |
| `run`, `qemu` | Собрать и запустить в QEMU (GTK) |
| `run-headless` | Запуск без дисплея с `debugcon` в stdio |
| `run-iso` / `run-iso-headless` | Запуск ISO в QEMU как CD-ROM |
| `uefi` / `run-uefi` | Собрать и запустить ESP-образ под OVMF (UEFI) |
| `run-uefi-headless` | Запуск UEFI без дисплея |
| `test-boot` | Проверка загрузки BIOS-HDD в QEMU |
| `test-iso` | Проверка сборки и загрузки самодостаточного ISO (Joliet, `/programs`, boot-самотестирование shell) |
| `test-uefi` | Проверка загрузки UEFI/OVMF |
| `test-legacy` | Проверка legacy BIOS (exFAT HDD + ISO, E820/RSDP) |
| `test-status` | Проверка панели и даты в QEMU |
| `test-fs` / `test-fs-qemu` | Тесты файловой системы |
| `test-vfs` / `test-deltafs` / `test-devfs` | Host-тесты VFS, DeltaFS и devfs |
| `test-hal` | Host-тест базового HAL: реестр устройств, `hal_device_open/close/ioctl/read/write`, devfs-мост, регистрация устройств |
| `test-lcompat` / `test-lcompat-types` | Host-тесты Linux Driver Compatibility Layer и типов драйверов |
| `test-driver-dirs` / `test-driver-pkg` / `test-driver-entry` / `test-driver-packages` | Host-тесты структуры, манифеста, шаблона и пакетов драйверов |
| `test-vbox-drivers` / `test-chipset-qemu` | QEMU-тесты VirtualBox-драйверов и chipset-драйверов |
| `test-nano` / `test-mc-qemu` / `test-btop-qemu` | QEMU-тесты TUI-программ `nano`, `mc`, `btop` |
| `test-mouse-cursor` | Host-тест генератора SVG-курсора |
| `test-sched` / `test-smp` / `test-process` / `test-threads` / `test-ipc` / `test-deltaipc` / `test-wayland` | Host-тесты планировщика, SMP, процессов, потоков, IPC, DeltaIPC и Wayland-слоя |
| `test-exceptions` / `test-panic` / `test-printk` | Host-тесты исключений, panic и раннего printk/klog |
| `test-physmem` / `test-vmem` / `test-heap` | Host-тесты физической памяти, виртуальной памяти и кучи |
| `test-gdt-tss` / `test-ringpolicy` / `test-keyinput` / `test-iso9660` | Host-тесты GDT/TSS, ringpolicy, ввода и ISO9660 |
| `meteoritd-test` / `test-meteorit-memory` / `test-meteorit-compute` / `test-gpu-contract` / `test-meteorit-ipc` / `test-abi` | Host-тесты meteoritd, памяти, compute, GPU-контракта, IPC Meteorit и ABI |
| `test-qemu` / `test-host` / `test` | Агрегаторы: все QEMU-тесты, все host-тесты и оба набора |
| `test-matrix` / `test-matrix-check` / `test-report` | Матрица тестов, её проверка против Makefile/документации и раннер с логами/exit code (`Documents/TESTING.md`) |
| `static-check` | Статическая проверка синтаксиса Python/shell-скриптов (`compileall`, `sh -n`) |
| `clean` | Удалить артефакты сборки |
| `help` | Справка по целям Makefile |

---

## 4. Структура проекта

```
deltaos/
├── Makefile              # Сборка образа, ядра, программ, тестов
├── README.md             # Этот файл
├── .gitignore            # Игнорирует каталог distr/ (сборка) и артефакты
├── boot/                 # Загрузчик (BIOS Legacy + UEFI + ISO)
│   ├── mbr.asm           # Master Boot Record
│   ├── exfat_vbr.asm     # VBR exFAT (boot sector code)
│   ├── exfat.asm         # Расширение VBR / exFAT загрузчик
│   ├── bootloader.asm    # BOOT.BIN — загрузчик ядра
│   ├── iso_boot.asm      # El Torito загрузочный сектор для CD
│   ├── efi/main.c        # UEFI-загрузчик (x86_64 Windows PE32+)
│   ├── efi/pm32.S        # Прямой long-mode переход из UEFI (свои page tables)
│   ├── efi.h, bootinfo.h # Заголовочные файлы UEFI
│   ├── gdt.asm, idt.asm  # GDT / IDT для загрузчика
│   ├── longmode.asm      # Переход в long mode (64-битный режим)
│   ├── fat32.asm, vbr.asm # VBR FAT32 и вспомогательный VBR
│   └── print.asm, vbe.asm, biosinfo.asm, data.asm, disk.asm, layout.inc, fat16.asm
├── kernel/               # Ядро (x86_64 long mode)
│   ├── kernel.c          # Точка входа ядра, основной цикл
│   ├── entry.asm         # 64-битная точка входа ядра (BITS 64)
│   ├── kernel.ld         # Скрипт линковщика (адрес загрузки 0x10000)
│   ├── shell.c           # Пользовательская оболочка
│   ├── shell.h
│   ├── syscall.c, syscall.h, syscall_asm.S   # Системные вызовы (syscall/sysret)
│   ├── idt.c, idt.h, idt_asm.S               # Таблица дескрипторов прерываний
│   ├── rtc_format.c, rtc_format.h            # Форматирование времени RTC
│   ├── status.c, status.h                    # Статус-панель ядра
│   ├── panic.c, panic.h                      # Обработка критических ошибок
│   ├── bsod.c, bsod.h                        # Синий экран смерти (BSOD) и STOP-коды
│   ├── printk.c, printk.h                    # Ранний printk/klog в debugcon, журнал (1.1.4)
│   ├── elf.c, elf.h            # Загрузка пользовательских ELF-программ
│   └── version.h
├── drivers/              # Драйверы по классам и пакеты *.drv (README)
│   ├── input/            # Ввод: PS/2-клавиатура и мышь
│   ├── block/            # Класс блочных устройств (README)
│   ├── net/              # Класс сетевых устройств (README)
│   ├── gpu/              # Класс GPU-драйверов (README)
│   ├── audio/            # Класс звуковых драйверов (README)
│   ├── usb/              # UHCI host + USB HID boot-клавиатура
│   ├── video/            # Legacy VGA/framebuffer-консоль и шрифт
│   ├── storage/          # Legacy ATA/ATAPI, AHCI, floppy
│   ├── bus/              # PCI
│   ├── acpi/             # ACPI (RSDP, события питания)
│   ├── rtc/              # Real-Time Clock
│   ├── system/           # базовое питание/перезагрузка
│   └── filesystem/       # VFS, exFAT/FatFs, NTFS (GRUB shim), block, part
├── programs/             # Пользовательские ELF-программы (см. Documents/PROGRAMS.md)
│   ├── common/         # Общие crt0.S, program.ld (0x400000), libdelta.*
│   ├── hello/          # hello — минимальная программа-пример
│   ├── cfdisk/         # cfdisk — редактор разделов (+ extra_sources.txt)
│   ├── log_system/     # сервис сбора логов из DeltaIPC
│   ├── delta-driver/   # менеджер загрузки user-space драйверов
│   └── *.elf           # Собранные ELF программ
├── tools/                # Вспомогательные инструменты
│   ├── make_iso.py     # Сборка ISO без xorriso
│   └── test_rtc.c
├── tests/                # Тесты (QEMU + Python + C)
│   ├── test_boot_fat32_qemu.py
│   ├── test_iso_qemu.py
│   ├── test_uefi_qemu.py
│   ├── test_legacy_qemu.py
│   ├── test_fs_qemu.py
│   ├── test_meteoritd_qemu.py
│   └── test_panic.c
├── distr/                # Сборочная директория (игнорируется git)
│   ├── simple_disk.img # Загрузочный образ BIOS-диска (exFAT)
│   ├── deltaos.iso     # Загрузочный ISO-образ
│   ├── esp.img         # ESP-образ для UEFI
│   └── BOOTX64.EFI     # UEFI-приложение
└── Documents/            # Документация проекта
    ├── DeltaOS_Design_Document.md    # Полный дизайн-документ ОС
    ├── DeltaOS_TODO.md               # Список задач по фазам разработки
    ├── PROGRAMS.md                   # Разработка пользовательских программ
    ├── TESTING.md                    # Матрица тестирования и раннер тестов
    ├── REGRESSION_MATRIX.md          # Обязательная регрессионная матрица
    ├── DELTA_DESKTOP_ARCHITECTURE.md # Архитектура минимального рабочего стола
    ├── os/                           # Учебник по подсистемам (os/README.md — оглавление)
    └── fix_problem/                  # Рабочие заметки, планы и обзоры исправлений
```

---

## 5. Документация

| Документ | Описание |
|:---------|:---------|
| [`Documents/os/README.md`](Documents/os/README.md) | **Учебник по подсистемам DeltaOS** — оглавление и ссылки на главы: загрузчик, память, прерывания, планировщик, процессы, IPC, файловая система, HAL, драйверы, графика, форматы и API |
| [`Documents/DeltaOS_Design_Document.md`](Documents/DeltaOS_Design_Document.md) | Полный дизайн-документ DeltaOS: архитектура, ядро, файловая система, сеть, безопасность, графика, пользовательское пространство, пакетный менеджер, дорожная карта |
| [`Documents/DeltaOS_TODO.md`](Documents/DeltaOS_TODO.md) | Список задач (TODO) по фазам разработки с чеклистами |
| [`Documents/PROGRAMS.md`](Documents/PROGRAMS.md) | Разработка пользовательских программ для DeltaOS: контракт загрузки, `syscall`/`sysret` ABI, `libdelta`, BSOD и унифицированная сборка программ через Makefile |
| [`Documents/TESTING.md`](Documents/TESTING.md) | Матрица тестирования: все цели `test-*`, требования, раннер `tests/run_tests.py`, логи и exit code, `make test-matrix-check` |
| [`Documents/REGRESSION_MATRIX.md`](Documents/REGRESSION_MATRIX.md) | Обязательная регрессионная матрица (TEST-003): какой пункт каким тестом проверяется и что осталось ручной проверкой |
| [`Documents/DELTA_DESKTOP_ARCHITECTURE.md`](Documents/DELTA_DESKTOP_ARCHITECTURE.md) | Архитектура минимального рабочего стола Delta Desktop (DESKTOP-001): окна, фокус, ввод, терминал, файловый менеджер, настройки |
| [`Documents/os/bsod-debug.md`](Documents/os/bsod-debug.md) | Диагностика и BSOD: STOP-коды, регистры/кадр `IRET->`, Ctrl+Alt+Del и ACPI-выключение |

Рабочие заметки и планы по отдельным исправлениям лежат в каталоге [`Documents/fix_problem/`](Documents/fix_problem/).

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
| 8 | Тестирование | Security audit, бенчмарки, исправление багов |

Итого: примерно 16 месяцев до первого стабильного релиза.

---

## 7. Лицензия

Проект распространяется под лицензией **MIT**.

---

## 8. Связь

- **Автор:** Виктор Максимов
- **GitHub:** [@maximowvik](https://github.com/maximowvik)
- **Репозиторий:** [github.com/maximowvik/deltaos](https://github.com/maximowvik/deltaos)

---

> 💡 *Совет:* чтобы запустить проект из любого каталога, используйте:\
> `make -f /путь/к/deltaos/Makefile iso`
