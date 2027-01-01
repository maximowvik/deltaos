# DeltaOS — книга для обучения: оглавление

Добро пожаловать в учебник по DeltaOS — 64-битной операционной системе на x86_64, написанной с нуля. Здесь собраны главы о каждой подсистеме: от загрузчика и памяти до графики и пользовательских программ. Книга рассчитана на новичков и описывает **текущее состояние** системы.

Если вы открыли книгу впервые:

1. Прочитайте [0.1 — Введение: как читать эту книгу](0.1-vvedenie.md) и [0.2 — Глоссарий](0.2-glossary.md).
2. Соберите и запустите систему по корневому [`README.md`](../../README.md) («Быстрый старт»).
3. Идите по части 1 (ядро) сверху вниз, по возможности открывая рядом упомянутые файлы кода.

Проектный замысел системы (куда она развивается) описан отдельно в [`Documents/DeltaOS_Design_Document.md`](../DeltaOS_Design_Document.md); правила ведения этой книги — в [`Documents/DOCUMENTATION.md`](../DOCUMENTATION.md).

## Как пользоваться оглавлением

- Номера разделов задают порядок чтения. Некоторые номера пока не заполнены (например, 3.x и 5.x) — главы по этим темам ещё не написаны.
- У каждой главы в начале указаны файлы реализации и тесты, поэтому текст удобно читать рядом с кодом.
- Если нужно быстро найти тему, используйте названия разделов ниже.

## Глава 0. Введение

- [0.1-vvedenie.md](0.1-vvedenie.md) — введение: что такое DeltaOS, как устроена книга, маршрут для новичка, сборка и запуск
- [0.2-glossary.md](0.2-glossary.md) — глоссарий терминов и сокращений с ссылками на главы

## Часть 1. Ядро и загрузка

### 1.1 Загрузка и окружение процессора

- [1.1.2-protected-mode.md](1.1.2-protected-mode.md) — переход в защищённый режим
- [1.1.2-legacy-bootloader.md](1.1.2-legacy-bootloader.md) — legacy-загрузчик: MBR → VBR → exFAT → ядро
- [1.1.2-uefi-bootloader.md](1.1.2-uefi-bootloader.md) — UEFI-загрузчик (`BOOTX64.EFI`)
- [1.1.2-gdt.md](1.1.2-gdt.md) — GDT, TSS, селекторы ring0/ring3 и STAR для `SYSRET`
- [1.1.2-idt.md](1.1.2-idt.md) — IDT, стабы прерываний и слой системных вызовов
- [1.1.4-printk.md](1.1.4-printk.md) — ранний вывод ядра и журнал сообщений (printk/klog)

### 1.2 Память

- [1.2.1-physmem.md](1.2.1-physmem.md) — физическая память: bitmap-аллокатор страниц
- [1.2.2-vmem.md](1.2.2-vmem.md) — виртуальная память: 4-уровневый paging, map/unmap, CoW
- [1.2.3-heap.md](1.2.3-heap.md) — куча ядра: slab-аллокатор, `kmalloc`/`kfree`, memory pools

### 1.3 Прерывания и исключения

- [1.3.1-interrupts.md](1.3.1-interrupts.md) — обработка прерываний
- [1.3.2-exceptions.md](1.3.2-exceptions.md) — исключения процессора и ошибки пользовательских программ
- [bsod-debug.md](bsod-debug.md) — синий экран (BSOD), диагностика, Ctrl+Alt+Del и ACPI-выключение

### 1.4 Планировщик

- [1.4.1-scheduler.md](1.4.1-scheduler.md) — базовый вытесняющий планировщик
- [1.4.2-mlfq.md](1.4.2-mlfq.md) — многоуровневые очереди с обратной связью (MLFQ)
- [1.4.3-smp.md](1.4.3-smp.md) — многопроцессорность (SMP)

### 1.5 Процессы и потоки

- [1.5.1-processes.md](1.5.1-processes.md) — процессы: fork/exec/wait/exit, группы процессов
- [1.5.2-threads.md](1.5.2-threads.md) — потоки, TLS и синхронизация

### 1.6 Межпроцессное взаимодействие (IPC)

- [1.6.1-ipc.md](1.6.1-ipc.md) — pipes, сигналы, разделяемая память, очереди сообщений
- [1.6.2-deltaipc.md](1.6.2-deltaipc.md) — DeltaIPC: бинарный протокол, сериализация, адаптер D-Bus

### 1.7 Файловая система и устройства

- [1.7.1-vfs.md](1.7.1-vfs.md) — VFS: слой виртуальной файловой системы и типизированные объекты
- [1.7.2-deltafs.md](1.7.2-deltafs.md) — DeltaFS: суперблок, inode table, CoW и журнал
- [1.7.3-files.md](1.7.3-files.md) — файловые операции, ACL, xattr и шифрование AES-256-XTS
- [1.7.4-dirs.md](1.7.4-dirs.md) — директории, текущий каталог, рекурсивные операции
- [1.7.5-devices.md](1.7.5-devices.md) — устройства, блочные устройства, `/disks` и самодостаточный ISO
- [1.7.5-iso9660.md](1.7.5-iso9660.md) — CD/DVD: ISO9660/Joliet поверх ATAPI
- [1.7.6-mouse.md](1.7.6-mouse.md) — мышь и графический курсор
- [1.7.7-mc.md](1.7.7-mc.md) — файловый менеджер Midnight Commander (mc)

### 1.8 Системные вызовы

- [1.8.1-posix.md](1.8.1-posix.md) — POSIX-совместимые вызовы
- [1.8.2-deltaos.md](1.8.2-deltaos.md) — DeltaOS-специфичные вызовы

## Часть 2. HAL, драйверы и устройства

### 2.1 HAL и пользовательские драйверы

- [2.1.1-hal.md](2.1.1-hal.md) — базовый HAL: реестр устройств и операции открытия/чтения/записи
- [2.1.2-usrdrv.md](2.1.2-usrdrv.md) — user-space драйверы: загрузка, песочница, перезапуск при сбое

### 2.2 Совместимость с драйверами Linux

- [2.2.1-linux-compat.md](2.2.1-linux-compat.md) — Linux Driver Compatibility Layer
- [2.2.2-driver-types.md](2.2.2-driver-types.md) — типы драйверов: input, DRM/KMS, ALSA PCM, netdev

### 2.3 Драйверы по типам устройств

- [2.3.1-driver-dirs.md](2.3.1-driver-dirs.md) — структура каталогов `/drivers/`
- [2.3.2-driver-packages.md](2.3.2-driver-packages.md) — внешние пакеты драйверов `/system/drivers/`
- [2.3.3-qemu-drivers.md](2.3.3-qemu-drivers.md) — драйверы для QEMU: видео и звук
- [2.3.4-vbox-drivers.md](2.3.4-vbox-drivers.md) — драйверы для VirtualBox: VMMDev и VBoxVideo
- [2.3.5-audio-drivers.md](2.3.5-audio-drivers.md) — аудиодрайверы: Intel HDA, ES1371, SB16
- [2.3.6-usb-and-cd-drivers.md](2.3.6-usb-and-cd-drivers.md) — драйверы CD/DVD и USB
- [2.3.7-fs-drivers.md](2.3.7-fs-drivers.md) — драйверы файловых систем: exFAT, NTFS, ext2/3/4
- [2.3.9-chipset-drivers.md](2.3.9-chipset-drivers.md) — драйверы чипсетов
- [2.3.10-amd-drivers.md](2.3.10-amd-drivers.md) — AMD GPU и chipset-драйверы
- [2.4-driver-manager.md](2.4-driver-manager.md) — менеджер драйверов `delta-driver`

### 6.3 Платформа

- [6.3.1-acpi.md](6.3.1-acpi.md) — ACPI: ранний fallback и внешний ACPI/AML-драйвер

## Часть 4. Графика и пользовательский интерфейс

### 4.1 Основа графики

- [4.1.1-drm-kms.md](4.1.1-drm-kms.md) — DRM/KMS: режимы экрана, буферы, page flip
- [4.1.2-rendering.md](4.1.2-rendering.md) — рендеринг: композитор, alpha blending, масштабирование, анимации
- [4.1.3-window-management.md](4.1.3-window-management.md) — окна: порядок наложения, z-order, оформление, полноэкранный режим

### 4.2 Протокол Wayland

- [4.2.1-wayland-core.md](4.2.1-wayland-core.md) — Wayland: базовые протоколы
- [4.2.2-wayland-extensions.md](4.2.2-wayland-extensions.md) — Wayland: расширения

### 4.3 Композитор и ввод

- [4.3-compositor.md](4.3-compositor.md) — композитор и системный пакет `/system/services/compositor`
- [4.3.1-input-devices.md](4.3.1-input-devices.md) — устройства ввода
- [4.3.2-input-processing.md](4.3.2-input-processing.md) — обработка событий ввода

### 4.4 OpenGL и графика Meteorit

- [4.4-opengl.md](4.4-opengl.md) — графическая подсистема Meteorit (`/system/src/meteorit`) и OpenGL

### 4.5 Подсистема Meteorit по этапам

- [4.5-meteorit-baseline.md](4.5-meteorit-baseline.md) — этап 0: диагностика и базовые измерения (METEORIT_PERF)
- [4.5-meteorit-lock.md](4.5-meteorit-lock.md) — этап 1: эксклюзивная блокировка DRM (lease) и fence
- [4.5-meteorit-ipc.md](4.5-meteorit-ipc.md) — этап 2: шина D-Bus / DeltaIPC
- [4.5-meteoritd.md](4.5-meteoritd.md) — этап 3: системный композитор `meteoritd`
- [4.5-meteorit-memory.md](4.5-meteorit-memory.md) — память, VRAM и ускорение через GPU
- [4.5-meteorit-pipeline.md](4.5-meteorit-pipeline.md) — композитор и пиксельный конвейер
- [4.5-meteorit-render.md](4.5-meteorit-render.md) — DGL/MGL: программный рендеринг и текстовый интерфейс
- [4.5-meteorit-scheduling.md](4.5-meteorit-scheduling.md) — IPC, события, планирование кадров
- [4.5-meteorit-performance.md](4.5-meteorit-performance.md) — производительность активного контура
- [4.5-meteorit-performance-targets.md](4.5-meteorit-performance-targets.md) — целевые показатели производительности
- [4.5-meteorit-sdk.md](4.5-meteorit-sdk.md) — этап 5: клиентский SDK `libmeteorit`
- [4.5-meteorit-clients.md](4.5-meteorit-clients.md) — этап 6: оконные клиенты и запасной вывод
- [4.5-meteorit-gpu.md](4.5-meteorit-gpu.md) — этап 7: расширение GPU-бэкендов

### Дополнительно о графике

- [display-refresh.md](display-refresh.md) — обновление экрана с частотой монитора (60 Гц)
- [font-system.md](font-system.md) — система шрифтов DeltaOS

## Часть 10. Платформенные контракты

- [abi.md](abi.md) — границы слоёв и версии ABI
- [api.md](api.md) — стабильный C API `libmeteorit`
- [wire-protocol.md](wire-protocol.md) — версионированный протокол client ↔ meteoritd
- [delta-formats.md](delta-formats.md) — пиксельные форматы и цветовые пространства
- [delta-memobject.md](delta-memobject.md) — системный реестр DeltaMemObject

## Маршруты чтения

| Кого интересует | Что читать |
|:----------------|:-----------|
| Первый запуск и общая картина | [0.1 — Введение](0.1-vvedenie.md), [0.2 — Глоссарий](0.2-glossary.md), корневой [`README.md`](../../README.md) |
| Ядро и загрузка | 1.1 → 1.2 → 1.3 → 1.4 → 1.5 → 1.6 → 1.7 → 1.8 |
| Написание драйвера | 2.1.1 → 2.1.2 → 2.3.2 → 2.4 → 2.2.1 (при переносе Linux-драйвера) |
| Графика и рабочий стол | 4.1 → 4.2 → 4.3 → 4.4 → 4.5 |
| Отладка ошибок и BSOD | [bsod-debug.md](bsod-debug.md), [1.3.2-exceptions.md](1.3.2-exceptions.md) |
