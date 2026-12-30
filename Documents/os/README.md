# Документация по подсистемам DeltaOS

Этот индекс описывает актуальное состояние ядра и пользовательского
окружения DeltaOS. Подробности по каждой подсистеме — в тематических
документах; обзор и сборка — в корневом [`README.md`](../../README.md).

## Текущие ключевые соглашения

- **Системные вызовы:** только `SYSCALL`/`SYSRET` (`kernel/syscall_asm.S`,
  `kernel/syscall_common.c`, MSR `STAR/LSTAR/FMASK`, `EFER.SCE`). Вектор
  IDT `0x80` не используется для вызовов из ring3 (остаётся обычным
  DPL0-стабом). Вектор `0x81` — кооперативный yield планировщика.
- **GDT:** ring0 code/data `0x08`/`0x10`, ring3 data `0x38`, ring3 code
  `0x40`; после `SYSRET` — `CS = 0x43`, `SS = 0x3B`; `STAR[63:48] = 0x33`;
  TSS — `0x48`. Подробнее: [1.1.2-gdt.md](1.1.2-gdt.md),
  [1.1.2-idt.md](1.1.2-idt.md).
- **Память:** 4-уровневые таблицы x86_64 (PML4/PDPT/PD/PT), 4 KiB и
  2 MiB страницы, PCID, CoW, отдельные пользовательские адресные
  пространства. Подробнее: [1.2.2-vmem.md](1.2.2-vmem.md).
- **Исключения и BSOD:** 64-битный кадр прерывания (23 qword), `iretq`,
  полные 64-битные регистры на BSOD, код ошибки CPU и возвратный кадр
  `IRET->`. Подробнее: [1.3.2-exceptions.md](1.3.2-exceptions.md),
  [bsod-debug.md](bsod-debug.md).
- **Тесты:** host-тесты `tests/*.c`/`tests/*.py`, QEMU-тесты
  `tests/test_*_qemu.py`; запуск через `make test-host`, `make test-qemu`
  и отдельные цели Makefile. Прежние `testmenu.elf` и каталог
  `/programs/debug` из поставки удалены; ручная диагностика ведётся
  штатными shell-командами и тестами.

## Ядро и загрузка

- [1.1.2-gdt.md](1.1.2-gdt.md) — GDT, TSS, селекторы ring0/ring3, STAR для SYSRET
- [1.1.2-idt.md](1.1.2-idt.md) — IDT, стабы, syscall-слой
- [1.1.2-protected-mode.md](1.1.2-protected-mode.md) — переход в 64-битный режим
- [1.1.2-legacy-bootloader.md](1.1.2-legacy-bootloader.md) — MBR → VBR → exFAT
- [1.1.2-uefi-bootloader.md](1.1.2-uefi-bootloader.md) — UEFI-загрузчик
- [1.1.4-printk.md](1.1.4-printk.md) — ранний printk/klog

## Память, прерывания, планировщик

- [1.2.1-physmem.md](1.2.1-physmem.md) — физический аллокатор
- [1.2.2-vmem.md](1.2.2-vmem.md) — виртуальная память, 4-уровневый paging, CoW
- [1.2.3-heap.md](1.2.3-heap.md) — slab-аллокатор ядра
- [1.3.1-interrupts.md](1.3.1-interrupts.md) — обработка прерываний
- [1.3.2-exceptions.md](1.3.2-exceptions.md) — исключения и user-fault
- [bsod-debug.md](bsod-debug.md) — BSOD, диагностика, Ctrl+Alt+Del и ACPI
- [1.4.1-scheduler.md](1.4.1-scheduler.md) — планировщик
- [1.4.2-mlfq.md](1.4.2-mlfq.md) — MLFQ
- [1.4.3-smp.md](1.4.3-smp.md) — SMP
- [1.5.1-processes.md](1.5.1-processes.md) — процессы
- [1.5.2-threads.md](1.5.2-threads.md) — потоки
- [1.6.1-ipc.md](1.6.1-ipc.md) — IPC
- [1.6.2-deltaipc.md](1.6.2-deltaipc.md) — DeltaIPC

## Файловая система и совместимость

- [1.7.1-vfs.md](1.7.1-vfs.md) — VFS
- [1.7.2-deltafs.md](1.7.2-deltafs.md) — DeltaFS
- [1.7.3-files.md](1.7.3-files.md) — файловые операции
- [1.7.4-dirs.md](1.7.4-dirs.md) — каталоги
- [1.7.5-devices.md](1.7.5-devices.md) — устройства и блочные устройства
- [1.7.5-iso9660.md](1.7.5-iso9660.md) — ISO9660/Joliet
- [1.7.6-mouse.md](1.7.6-mouse.md) — мышь
- [1.7.7-mc.md](1.7.7-mc.md) — файловый менеджер mc
- [1.8.1-posix.md](1.8.1-posix.md) — POSIX-слой
- [1.8.2-deltaos.md](1.8.2-deltaos.md) — DeltaOS-вызовы

## HAL, драйверы и устройства

- [2.1.1-hal.md](2.1.1-hal.md) — HAL
- [2.1.2-usrdrv.md](2.1.2-usrdrv.md) — пользовательские драйверы
- [2.2.1-linux-compat.md](2.2.1-linux-compat.md) — Linux Driver Compatibility Layer
- [2.2.2-driver-types.md](2.2.2-driver-types.md) — типы драйверов
- [2.3.1-driver-dirs.md](2.3.1-driver-dirs.md) — каталоги драйверов
- [2.3.2-driver-packages.md](2.3.2-driver-packages.md) — пакеты драйверов
- [2.3.3-qemu-drivers.md](2.3.3-qemu-drivers.md) — QEMU-драйверы
- [2.3.4-vbox-drivers.md](2.3.4-vbox-drivers.md) — VirtualBox-драйверы
- [2.3.5-audio-drivers.md](2.3.5-audio-drivers.md) — аудиодрайверы
- [2.3.6-usb-and-cd-drivers.md](2.3.6-usb-and-cd-drivers.md) — USB и CD
- [2.3.7-fs-drivers.md](2.3.7-fs-drivers.md) — драйверы ФС
- [2.3.9-chipset-drivers.md](2.3.9-chipset-drivers.md) — chipset-драйверы
- [2.3.10-amd-drivers.md](2.3.10-amd-drivers.md) — AMD GPU и chipset-драйверы
- [2.4-driver-manager.md](2.4-driver-manager.md) — менеджер драйверов
- [6.3.1-acpi.md](6.3.1-acpi.md) — ACPI

## Графика, окна и интерфейс

- [4.1.1-drm-kms.md](4.1.1-drm-kms.md) — DRM/KMS
- [4.1.2-rendering.md](4.1.2-rendering.md) — рендеринг
- [4.1.3-window-management.md](4.1.3-window-management.md) — оконный менеджер
- [4.2.1-wayland-core.md](4.2.1-wayland-core.md) — Wayland core
- [4.2.2-wayland-extensions.md](4.2.2-wayland-extensions.md) — расширения Wayland
- [4.3-compositor.md](4.3-compositor.md) — композитор
- [4.3.1-input-devices.md](4.3.1-input-devices.md) — устройства ввода
- [4.3.2-input-processing.md](4.3.2-input-processing.md) — обработка ввода
- [4.4-opengl.md](4.4-opengl.md) — OpenGL
- [4.5-meteoritd.md](4.5-meteoritd.md) — meteoritd
- [4.5-meteorit-lock.md](4.5-meteorit-lock.md) — блокировки Meteorit
- [4.5-meteorit-ipc.md](4.5-meteorit-ipc.md) — IPC Meteorit
- [4.5-meteorit-memory.md](4.5-meteorit-memory.md) — память Meteorit
- [4.5-meteorit-gpu.md](4.5-meteorit-gpu.md) — GPU Meteorit
- [4.5-meteorit-pipeline.md](4.5-meteorit-pipeline.md) — конвейер
- [4.5-meteorit-render.md](4.5-meteorit-render.md) — рендеринг Meteorit
- [4.5-meteorit-scheduling.md](4.5-meteorit-scheduling.md) — планирование
- [4.5-meteorit-sdk.md](4.5-meteorit-sdk.md) — SDK
- [4.5-meteorit-clients.md](4.5-meteorit-clients.md) — клиенты
- [4.5-meteorit-baseline.md](4.5-meteorit-baseline.md) — baseline-метрики
- [4.5-meteorit-performance.md](4.5-meteorit-performance.md) — производительность
- [4.5-meteorit-performance-targets.md](4.5-meteorit-performance-targets.md) — цели производительности
- [display-refresh.md](display-refresh.md) — обновление дисплея
- [font-system.md](font-system.md) — шрифты

## Форматы, API и протоколы

- [abi.md](abi.md) — ABI
- [api.md](api.md) — API
- [wire-protocol.md](wire-protocol.md) — проводной протокол
- [delta-formats.md](delta-formats.md) — форматы DeltaOS
- [delta-memobject.md](delta-memobject.md) — DeltaMemObject
