# DeltaOS — документация по коду

Документация по фактической реализации (не по дизайн-документам):
каждый файл — подпункту TODO и описывает конкретные файлы кода,
контракты между загрузчиком и ядром и отладочные метки.

## Boot-самотестирование

`kernel/kernel.c` (`boot_selftest_run()`) выполняет проверки подсистем загрузки
до переключения в VBE-графику и до запуска `/system/bin/deltainit.elf` → `/system/bin/meteorit-wm.elf` (WM) → `/system/bin/cmd.elf` (dtty) → `/system/bin/deltaos_comand_line_interpretator.elf` (в BIOS-ветке —
в монохромном VGA-тексте 80×25; вывод дублируется в COM1). Список этапов —
`boot_stages`; для каждого проверяется реальная готовность подсистемы
(память: выделение/освобождение и запись-чтение двух страниц; paging:
`vm_translate` и число отображённых страниц; куча: `kmalloc`/`krealloc`/slab-
пул; исключения: guard-страница и canary; interrupts: IDT-шлюзы 0/14/32 и
PIC IRQ0; SMP, планировщик, процессы, потоки с mutex/sem и kernel-thread;
IPC: запись/чтение через pipe; таймер; RTC; ACPI; клавиатура, мышь, USB;
syscall: MSR STAR/LSTAR/FMASK (syscall/sysret); блочное устройство: чтение сектора 0; VFS + проверка
тома; devfs: `/dev/null` и `/dev/zero` через devfs и HAL-мост; драйверы:
load/unload, готовность `usrdrv`, `lcompat` и реестров типов
`lcompat_types` (встроенные `sndnull`/`lo`)). Формат строк
Linux-подобный: `[done] load <этап>`, `[skip] ...` для
отсутствующего опционального оборудования и `[fail] ...` при ошибке; итог —
`BOOT SELF-TEST: PASS/FAIL (done=... failed=... skipped=...)`. После вывода
делается короткая пауза, чтобы лог был виден до графического режима, а
`shell_boot()` очищает экран перед баннером shell. Тестовые программы
(включая прежний `testmenu.elf`) из поставки удалены; ручная диагностика
ядра доступна через `SYS_SHELL_INFO`.

## Пункт 1.1.2 «Реализовать загрузчик»

- [UEFI bootloader](1.1.2-uefi-bootloader.md) — `boot/efi/main.c`,
  `efi.h`, `pm32.S`; загрузка `/system/KERNEL.BIN` из ESP, GOP, ExitBootServices.
- [Legacy BIOS bootloader](1.1.2-legacy-bootloader.md) — MBR→VBR→exFAT
  и El Torito ISO; текстовый старт 80×25 (`boot/vbe.asm`), переключение
  в VBE 1280×1024 (fallback 1024×768) в ядре (`kernel/vbe.c`, `kernel/vbe_tramp.asm`),
  E820/RSDP (`boot/biosinfo.asm`).
- [Переход в long mode](1.1.2-protected-mode.md) — BIOS/ISO:
  `boot/longmode.asm` (4-уровневые таблицы по `0x100000`, `EFER.LME`,
  `CR0.PG`, GDT64); UEFI: `boot/efi/pm32.S` остаётся в long mode и
  переключает CR3 на собственные identity-таблицы; контракт `entry.asm`.
- [GDT](1.1.2-gdt.md) — `boot/gdt.asm`, селекторы `0x08/0x10`
  (64-битный код `L=1` и flat data).
- [IDT](1.1.2-idt.md) — временная `boot/idt.asm` и полная
  `kernel/idt.c`/`idt_asm.S`, вектор `0x80`.

## Пункт 1.1.4 «Ранний вывод и журнал сообщений»

- [Early printk / klog](1.1.4-printk.md) — `kernel/printk.{h,c}`:
  форматирование без libc, вывод в debugcon до VGA, кольцевой журнал
  (1536 Б до heap, далее 32 КиБ; shell `dmesg`), уровни `KLOG_*`; `panic()` и обработчик
  исключений IDT — через printk.

## Пункт 1.2.1 «Физическая память»

- [Physical memory allocator](1.2.1-physmem.md) — `kernel/physmem.c`;
  64-битная нормализованная карта памяти от загрузчиков (`memmap_*` в
  `boot_info`, `mem_region_t` по `MEMMAP_ADDR` 0x6000), bitmap-аллокатор
  страниц от 1 MiB с поддержкой RAM выше 4 ГиБ, метка `Y` в debugcon;
  `physmem_installed_bytes()` считает установленную RAM суммой usable-регионов.

## Пункт 1.2.2 «Виртуальная память»

- [Virtual memory / paging / CoW](1.2.2-vmem.md) — `kernel/vmem.c`;
  4-уровневые таблицы x86_64 (PML4/PDPT/PD/PT, 4 KiB, хост-тестируемо),
  identity-карта RAM (низкие 2 МиБ постранично, далее 2-МиБ страницы,
  участок 4–8 МиБ оставлен под ELF), поддержка RAM выше 4 GiB,
  CR3/CR0.PG|WP в ядре, refcount'ы кадров, метка `V` в debugcon
  после `Y` (`v` — paging недоступен), обработчик #PF разрешает только
  CoW-записи, команда shell `vmem`.

## Пункт 1.2.3 «Куча ядра»

- [Kernel heap / slab allocator](1.2.3-heap.md) — `kernel/heap.c`;
  slab-классы 16–1024 байт по одной странице, крупные аллокации
  страницами, `kmalloc/kzalloc/krealloc/kfree`, memory pools
  (`kmem_cache_*`), статистика и команда shell `heap`, метка `H` в
  debugcon после `V`.

## Пункт 1.3.1 «Обработчики прерываний»

- [Interrupts / IRQ / timer](1.3.1-interrupts.md) — `kernel/pic.{h,c}`
  (8259A PIC: master `0x20`, slave `0x28`, каскад, `pic_enable_irq()`,
  `pic_send_eoi()`), `kernel/irq.{h,c}` (таблица обработчиков на
  16 IRQ, `irq_register_handler()`, диспетчеризация векторов
  IDT `>= 32` как IRQ `vector - 32`), `kernel/timer.{h,c}`
  (PIT-канал 0, ~1000 Гц, IRQ0, `tick_count`); в `kernel/kernel.c`
  после кучи выполняются `pic_init()`/`timer_init()`/`sti`,
  метка `I` в debugcon; APIC не задействован, клавиатура/RTC пока
  работают опросом, для прочих IRQ — обработчик по умолчанию.

## Пункт 1.3.2 «Обработка исключений»

- [Exceptions / #PF / #DE / #GP / stack overflow](1.3.2-exceptions.md) —
  `kernel/exceptions.{h,c}`: векторы 0..31 из `kernel/idt.c`
  диспетчеризируются в `exc_dispatch()`; #PF декодирует код ошибки и
  разрешает только CoW-записи (1.2.2), #DE/#GP/#SS/#NP/#TS/#DF — дамп
  регистров в klog и halt; защита стека — guard-страница под ним
  (`kernel/kernel.ld`, снимается с карты после paging), canary по низу
  стека и критический ESP в timer tick; команды shell `exc` и
  `fault div0|gp|pf`, метка `E` в debugcon после `V`.

## Пункт 1.4.1 «Базовый планировщик»

- [Базовый вытесняющий планировщик](1.4.1-scheduler.md) —
  `kernel/sched.{h,c}`, `kernel/sched_asm.S`: PCB на 8 слотов,
  состояния `FREE/READY/RUNNING/TERMINATED`, round-robin с квантом 2 тика,
  переключение через сохранённый 64-битный кадр в `idt_common_stub`,
  таймерная преемпция из IRQ0 (`sched_tick()`), кооперативный yield
  через `int 0x81` и `SYS_YIELD`, `SYS_GETPID`; shell-команда `sched`
  и `./testmenu.elf schedtest`, тесты `test-sched` и `test-sched-qemu`.

## Пункт 1.4.2 «Многоуровневые очереди (MLFQ)»

- [MLFQ: приоритеты 0–139, очереди, demotion и aging](1.4.2-mlfq.md) —
  `kernel/sched.{h,c}`: 140 FIFO-очередей по приоритетам 0..139,
  `sched_create_task_prio()`/`sched_set_priority()`, понижение на 10
  при исчерпании кванта, aging (8 тиков ожидания → повышение на 20),
  счётчики `prom`/`dem`/`aging`, shell-команда `sched` и
  `./testmenu.elf mlfqtest`; host-тест `test-sched` и QEMU-тест
  `test-sched-qemu`.

## Пункт 1.4.3 «SMP-поддержка»

- [SMP: топология CPU, per-CPU scheduling, affinity, load balancing](1.4.3-smp.md) —
  `kernel/smp.{h,c}`: обнаружение CPU по ACPI MADT (RSDT/XSDT) с
  fallback на CPUID/`boot_info->num_cpu`, `smp_cpu_t`, счётчики
  `present/online/hw`; `kernel/sched.{h,c}`: очереди и текущая задача на
  CPU, `sched_tick_cpu()`/`sched_yield_cpu()`, `sched_set_affinity()`,
  `sched_balance()` (порог разницы load > 1); shell `smp` и
  `./testmenu.elf smptest`, тесты `test-smp`, `test-sched`, `test-smp-qemu`.
  Аппаратный запуск AP
  (SIPI/LAPIC) пока не реализован — задачи исполняет BSP.

## Пункт 1.5.1 «Управление процессами»

- [Процессы: fork/exec/wait/exit, группы процессов и изоляция ELF](1.5.1-processes.md) —
  `kernel/process.{h,c}`: таблица до 16 PCB (`pid/ppid/pgid/state/
  exit_code/task_id`), `proc_fork()`, `proc_exec()`, `proc_start()`,
  `proc_wait()`, `proc_exit()`, группы процессов; shell-команда `proc` и
  `./testmenu.elf proctest`; syscall `SYS_GETPPID`/`SYS_SETPGID`/`SYS_GETPGID`,
  `SYS_FORK`/`SYS_EXEC`/`SYS_WAIT` и код возврата `SYS_EXIT`; тесты
  `test-process`, `test-process-qemu`, `test-userfork-qemu`. Каждый ELF
  запускается в отдельном адресном пространстве (собственный PDE index 1
  и CR3) и исполняется в ring3 с per-task kernel-стеком (`TSS.RSP0`),
  поддерживаются user-space `fork`/`exec`/`wait`; логические классы
  ring1/2 ограничиваются матрицей syscall (`kernel/ringpolicy.c`), а
  исключения из ring3 завершают процесс без BSOD. Тесты:
  `test-kernel-stack-qemu`, `test-ring3-qemu`, `test-ring12-qemu`,
  `test-ringpolicy`.

## Пункт 1.5.2 «Потоки, TLS и синхронизация»

- [Потоки: kernel threads, pthreads, TLS, mutex и semaphore](1.5.2-threads.md) —
  `kernel/thread.{h,c}`: таблица потоков, `kthread_create/join/exit/self`,
  TLS-слоты, `thread_mutex_*`/`thread_sem_*`; `kernel/process.c`:
  `proc_user_thread_create()` и главный поток ELF-процесса;
  `programs/common/pthread.h`, `semaphore.h`, `crt0.S`
  (`__delta_thread_start`), `libdelta`-обёртки; syscall 65–81;
  `./testmenu.elf kthreadtest`; тест `./testmenu.elf threads` (`programs/testmenu/suites/threads.c`);
  тесты `test-threads` и `test-threads-qemu`.

## Пункт 1.6.1 «Базовые механизмы IPC»

- [IPC: pipes, signals, shared memory, message queues](1.6.1-ipc.md) —
  `kernel/ipc.{h,c}`: pipes (16 объектов, буфер 512 байт), signals
  (pending-маска, синхронная доставка на возврате syscall), shared
  memory (сегменты до 16 страниц, attach-таблица, `VM_PAGE_NO_REF`),
  message queues (16 очередей по 8 сообщений до 64 байт), zero-copy
  сообщения через shm-дескрипторы (`SYS_IPC_SEND_ZC`/`SYS_IPC_RECV_ZC`)
  и асинхронные SQ/CQ-кольца в стиле io_uring (`kernel/ipc_ring.h`,
  syscall 250–254, `delta_ipc_ring_*`);
  `kernel/process.c` — map/unmap shared-страниц в PDE1 и очистка
  `ipc_process_exit()` при reap; `kernel/vmem.c` — сохранение
  `NO_REF`-страниц при fork; syscall 82–92, 250–254; `libdelta` API;
  тест `./testmenu.elf iptest` (`programs/testmenu/suites/iptest.c`); тесты `test-ipc` и
  `test-ipc-qemu`.

## Пункт 1.6.2 «DeltaIPC»

- [DeltaIPC: бинарный протокол, сериализация и D-Bus адаптер](1.6.2-deltaipc.md) —
  `programs/common/deltaipc.{h,c}`: заголовок `DIPC` (16 байт),
  inline-кадры до 48 байт и SHM-дескриптор для больших тел,
  `dip_writer_t`/`dip_reader_t` (u8/u16/u32/i32/bool/str/bytes),
  `dip_dbus_message_t` (CALL/RETURN/SIGNAL/ERROR, path/interface/member,
  args), реестр имён; транспорт `dip_send`/`dip_recv` поверх MQ и SHM
  1.6.1 без новых syscall; тест `./testmenu.elf deltaipctest` (`programs/testmenu/suites/deltaipctest.c`); тесты
  `test-deltaipc` и `test-deltaipc-qemu`.

## Пункт 1.7.1 «VFS»

- [VFS: типизированные объекты и object_info_t](1.7.1-vfs.md) —
  `drivers/filesystem/vfs.{h,c}`: модель `object_type_t` (FILE/DIRECTORY/
  VOLUME/DEVICE/BLOCKDEV/SOCKET/PIPE), `object_info_t` (POD, 104 байта),
  таблица монтирований и `vfs_ops_t` (`stat`/`list`), root-бэкенд
  `deltafs`; `fs_stat_detailed()`/`fs_volume_stat()` в `fs.c`;
  syscall 98–99; `delta_stat()`/`delta_get_type()`/`delta_is_*`;
  тест `./testmenu.elf vfstest` (`programs/testmenu/suites/vfstest.c`); тесты `test-vfs` и `test-vfs-qemu`.

## Пункт 1.7.2 «DeltaFS»

- [DeltaFS: суперблок, inode table, CoW и журналирование](1.7.2-deltafs.md) —
  `drivers/filesystem/deltafs.{h,c}`: superblock `DFS1` с CRC32,
  inode-таблица (128 байт/inode), bitmap-аллокация с CoW и отложенным
  освобождением, redo-журнал `DFSJRNL1`/`DFSREC01` с PREPARE/DEFER/FULL,
  replay и checkpoint; `deltafs_vfs.{h,c}` — VFS `stat`/`list`;
  тест `./testmenu.elf deltafstest` (`programs/testmenu/suites/deltafstest.c`); тесты `test-deltafs` и
  `test-deltafs-qemu`.

## Пункт 1.7.3 «Файловые операции»

- [DeltaFS: файловые операции, ACL, xattr и AES-256-XTS](1.7.3-files.md) —
  `drivers/filesystem/deltafs.{h,c}`: inode v2 (поля в резерве 64..127:
  `acl`, `xattr_block`, `dflags`), `delta_file_open/read/write/close/seek/tell`,
  `delta_file_create/delete/truncate` (отложенное удаление при открытом
  файле), ACL owner/group/other/mask и xattr-блок на файл;
  `drivers/filesystem/deltafs_crypt.{h,c}` — AES-256-XTS для блоков данных;
  тесты `test-deltafs` (`189 checks`) и `test-deltafs-qemu`.

## Пункт 1.7.4 «Операции с директориями»

- [DeltaFS: операции с директориями, cwd и рекурсивные операции](1.7.4-dirs.md) —
  `drivers/filesystem/deltafs.{h,c}`: `delta_dir_create/delete/list/change`,
  `deltafs_resolve_path` (абсолютные/относительные пути, `.`/`..`), cwd в
  `deltafs_t`, `delta_dir_is_empty`, рекурсивные
  `delta_dir_create_recursive`, `delta_dir_delete_recursive` и
  `delta_dir_walk`; on-disk формат 1.7.2–1.7.3 не изменён (`.`/`..` не
  хранятся); тесты `test-deltafs` (`279 checks`) и `test-deltafs-qemu`.

## Пункт 1.7.5 «Устройства»: CD/DVD (ISO9660)

- [CD/DVD ISO9660 поверх ATAPI](1.7.5-iso9660.md) — детект ATAPI и
  пакетные чтения в `drivers/storage/ata.c`, регистрация `sr0`, `sr1`, …
  в блочном слое, проба `FSK_ISO9660` в `part.c`, read-only драйвер
  `drivers/filesystem/iso9660.c` (Joliet при наличии) и интеграция
  томов в `fs.c`; пути вида `sr0:/...`, запись запрещена везде.

## Пункт 1.7.5 «Устройства»: API устройств и самодостаточный ISO

- [Устройства, блочные устройства, /disks и самодостаточный ISO](1.7.5-devices.md) —
  `drivers/filesystem/devfs.{h,c}` (VFS `/disks` и `/dev`), `blockdev_info_t`
  и API `delta_device_*`/`delta_blockdev_*` (syscall 100–110, обёртки
  `libdelta`), тест `./testmenu.elf devtest` (`programs/testmenu/suites/devtest.c`), тесты `test-devfs`,
  `test-devfs-qemu`; `tools/make_iso.py` — Joliet SVD и `/programs/*.elf`,
  самодостаточная загрузка с CD с доступом к файлам и запуском программ;
  `test-iso` проверяет структуру ISO и запуск `deltafstest.elf` с CD.

## Пункт 1.8.1 «POSIX-совместимые вызовы»

- [POSIX-совместимые вызовы](1.8.1-posix.md) — `programs/common/posix.h`
  (`open/close/read/write/lseek`, `fork/execv/waitpid/exit`, `mmap/munmap`,
  `ioctl`), `libdelta`-обёртки `delta_posix_*`/`delta_mmap`/`delta_munmap`/
  `delta_ioctl`, syscall 115–117 (`SYS_MMAP`, `SYS_MUNMAP`, `SYS_IOCTL`);
  mmap-регионы в `process_t`, `vm_user_alloc_page()` в `vmem`, резерв
  fd 0–2 в devfs; тест `./testmenu.elf posixtest` (`programs/testmenu/suites/posixtest.c`); тест
  `make test-posix-qemu`.

## Пункт 1.8.2 «DeltaOS-специфичные вызовы»

- [DeltaOS-специфичные вызовы](1.8.2-deltaos.md) — `delta_spawn()`
  (`proc_spawn_elf_from`), `delta_yield()`, per-process почтовые ящики
  `delta_ipc_send/recv`, `delta_create_file/directory/device/blockdev`,
  динамические узлы devfs и RAM-блочные устройства, реестр встроенных
  драйверов `delta_driver_load/unload`; syscall 118–126; программа
  `./testmenu.elf deltatest` (`programs/testmenu/suites/deltatest.c` + `msgchild.c`); тест
  `make test-deltatest-qemu`.

## Пункт 2.1.1 «Базовый HAL»

- [Базовый HAL](2.1.1-hal.md) — `kernel/hal.{h,c}`: реестр устройств
  (`hal_register_device()`/`hal_unregister_device()`, до 16 устройств),
  непрозрачные дескрипторы `hal_device_t`, `hal_device_open*()`/`close()`,
  `hal_device_read/write/ioctl()`, интроспекция реестра; мост к devfs для
  `/dev/null`, `/dev/zero` и прозрачный fallback для остальных
  `/dev`/`/disks`-путей; `hal_init()` вызывается после `devfs_init()` в
  `kernel/kernel.c`, HAL проверяется в boot-этапе `devfs`; host-тест
  `make test-hal`, QEMU-регрессии `test-status`/`test-devfs-qemu`.

## Пункт 2.1.2 «User-space драйверы»

- [User-space драйверы](2.1.2-usrdrv.md) — `kernel/usrdrv.{h,c}`: реестр
  из 16 драйверов, загрузка ELF как изолированного процесса с `driver_id`,
  версионирование `major.minor[.patch]` и проверка ABI, sandbox-allowlist
  syscall с учётом `sandbox_denials`, кооперативная выгрузка по IPC
  `USRDRV_MSG_UNLOAD`, отложенный crash recovery через
  `usrdrv_on_process_exit()`/`usrdrv_poll()` (без постоянного kthread) и
  `proc_reap_pid()`; syscall 130–133 и `delta_userdrv_*`; демо-драйвер
  `programs/udrv/`, тест `./testmenu.elf usrdrvtest`, QEMU-тест
  `make test-usrdrv-qemu`.

## Пункт 2.2.1 «Транслятор API»

- [Linux Driver Compatibility Layer](2.2.1-linux-compat.md) —
  `kernel/lcompat.{h,c}`: обёртки `linuxk_open/read/write/ioctl/close`
  над HAL и адаптер `linuxk_file_operations_t` → `hal_device_ops_t`;
  таблица символов (встроенные `linuxk_*`, экспорты/импорты модулей);
  менеджер модулей с DFS-разрешением зависимостей, обнаружением циклов,
  проверкой импортов до запуска ELF и отказом выгрузки используемой
  зависимости; фактическая загрузка идёт через `usrdrv`, syscall 134–137
  и `delta_lxmod_*`; демо-модуль `programs/lxdrv/`, тест
  `./testmenu.elf lxmodtest`, host-тест `make test-lcompat`, QEMU-тест
  `make test-lxcompat-qemu`.

## Пункт 2.2.2 «Типы драйверов»

- [Типы драйверов](2.2.2-driver-types.md) — `kernel/lcompat_types.{h,c}`:
  реестры и адаптеры input (`linuxk_input_*`, события `EV_KEY/REL/ABS`,
  очередь), DRM/KMS (`linuxk_drm_*`, `mode_set/page_flip/dpms`), ALSA PCM
  (`linuxk_alsa_*`, `set_params/read/write/trigger`, встроенный `sndnull`)
  и network netdev (`linuxk_netdev_*`, MAC/MTU/TX/RX, статистика,
  встроенный loopback `lo`); поле `driver_type` в метаданных модулей
  `lcompat`; `lcompat_types_init()` и проверка в boot-этапе `drivers`;
  демо-проверка `./testmenu.elf lxtypetest`, host-тест `make test-lcompat-types`,
  QEMU-тест `make test-lxtypes-qemu`. Scrollback-буферы VGA перенесены в
  кучу (`vga_scrollback_init()`), чтобы освободить `.bss` под реестры.

## Внешние пакеты драйверов `/system/drivers/`

- [Внешние пакеты драйверов](2.3.2-driver-packages.md) — `kernel/driverpkg_parse.{h,c}`,
  `kernel/driverpkg.{h,c}`: пакеты `/system/drivers/<name>/` с
  `driver_manifest.json`, ELF64 `<name>.drv`, `*.conf` и вспомогательными
  файлами; сборка `make drivers` / `make test-driver-packages` и укладка
  через `tools/install_drivers.sh`; загрузка при старте в этапе `drivers`
  через `lcompat`/`usrdrv`; ошибки пакета → BSOD `0xC0`
  (`DRIVER_PACKAGE_INVALID`), sandbox-нарушение → BSOD `0xC1`
  (`DRIVER_SANDBOX_VIOLATION`), падение критического драйвера → BSOD
  `0xC2` (`DRIVER_CRASHED`); пустой `/system/drivers/` оставляет shell
  на встроенных драйверах ядра; команда shell `drivers`; SDK `drivers/common/driver_entry.{h,c}` и
  макрос `DELTA_DRIVER_REGISTER`; host-тесты `make test-driver-pkg`
  (27 checks) и `make test-driver-entry` (13 checks), QEMU-тест
  `make test-driverpkg-qemu` (7 сценариев); драйверы оборудования QEMU и
  `SYS_DRV_*` — в [2.3.3-qemu-drivers.md](2.3.3-qemu-drivers.md); драйверы
  Oracle VirtualBox — в [2.3.4-vbox-drivers.md](2.3.4-vbox-drivers.md).

## Внешние драйверы QEMU (видео и аудио)

- [Внешние драйверы QEMU](2.3.3-qemu-drivers.md) — `drivers/gpu/qemu-vga/`
  (QEMU std VGA / Bochs VBE 1280x1024x32, `SYS_DRV_FB_GET/SET`, MMIO) и
  `drivers/audio/qemu-ac97/` (Intel 82801AA AC'97, PCI bus master DMA,
  48 кГц stereo S16); syscall `SYS_DRV_PCI_*`, `SYS_DRV_IO_*`,
  `SYS_DRV_MMIO_MAP`, `SYS_DRV_DMA_ALLOC`, `SYS_DRV_FB_*` только для
  `driver_id > 0`; `driver_entry.c` использует блокирующий
  `delta_ipc_wait()` (`SYS_DELTA_IPC_WAIT`); QEMU-тест
  `make test-video-audio-qemu`.

## Внешние драйверы VirtualBox (VMMDev и VBoxVideo)

- [Внешние драйверы VirtualBox](2.3.4-vbox-drivers.md) —
  `drivers/virt/vboxguest/` (PCI `80EE:CAFE`, проверка `vmmdev_memory`,
  `VMMDEVREQ_GET_HOST_VERSION`) и `drivers/gpu/vboxvideo/` (PCI
  `80EE:BEEF`, BAR0 framebuffer, VBE 1280x1024x32); при отсутствии
  устройства оба сообщают `device not present`; QEMU+VirtualBox-тест
  `make test-vbox-drivers`.

## Внешние аудиодрайверы (ВМ и универсальный HDA)

- [Внешние аудиодрайверы](2.3.5-audio-drivers.md) —
  `drivers/audio/intel-hda/` (PCI класс `0403`, CORB/RIRB, обход
  codec-виджетов, BDL DMA 48 кГц stereo S16 — QEMU/VirtualBox/VMware HDA и
  ноутбуки/матплаты), `drivers/audio/es1371/` (ES1370/ES1371/ES1373,
  QEMU/VMware), `drivers/audio/sb16/` (Sound Blaster 16, ISA `0x220`);
  syscall `SYS_DRV_PCI_FIND_CLASS` (147); QEMU-тест
  `make test-audio-drivers`.

## Управление драйверами (пункт 2.4)

- [Управление драйверами](2.4-driver-manager.md) —
  `/system/bin/delta-driver.elf` (`programs/delta-driver/main.c`): команды
  `list/info/load/unload/autoload/enable/disable`; политика
  `/etc/drivers.conf` и проверка наличия оборудования `SYS_HW_MATCH`;
  пакеты без подходящего устройства не загружаются; syscalls
  `SYS_DRV_PKG_COUNT/INFO/LOAD/UNLOAD` (148–151) и `SYS_HW_MATCH` (152);
  QEMU-тест `make test-driverpkg-qemu`.

## Обновление экрана (60 Гц)

- [Обновление экрана](display-refresh.md) — `kernel/status.{h,c}`:
  кадровый аккумулятор на PIT IRQ0 (1000 Гц) с частотой 60 Гц вместо
  прежнего опроса PIT-канала 2 (~4.5 Гц); настраиваемая частота
  `refresh [hz]` (24..144 Гц), счётчик кадров, 32bpp alpha-blend без
  палитры и батчинг статусной строки в `drivers/video/vga.c`;
  QEMU-тест `make test-refresh-qemu`.

## Система шрифтов (UTF-8, Latin + Cyrillic)

- [Система шрифтов](font-system.md) — `drivers/video/font.{h,c}`:
  встроенный Latin fallback `fbfont.h` и подгружаемые `.dfnt`-шрифты
  `/system/fonts/latin.dfnt`, `cyrillic.dfnt` и `symbols.dfnt` (рамки,
  блоки и стрелки для btop; генератор `tools/make_font.c`, DejaVu Sans
  Mono 12x24); UTF-8-декодер, Unicode BMP-ячейки консоли,
  `SYS_PUT_CELL_CP` (153) / `vga_put_cell_cp`, boot-этап `fonts`, команды
  shell `fonts` и `fonttest`; QEMU-тест `make test-fonts-qemu`.

## DRM/KMS (пункт 4.1.1)

- [DRM/KMS: режимы, буферы и page flip](4.1.1-drm-kms.md) —
  внешний пакет `drivers/gpu/drm-kms/` + `kernel/drm.{h,c}` (RPC-мост), syscalls
  `SYS_DRM_INFO/MODE_GET/SET_MODE/FB_CREATE/FB_DESTROY/FB_INFO/FB_MAP/FB_UNMAP/FLIP`
  (155–163), пул VRAM-буферов с выравниванием по странице и `pitch`,
  прямой доступ к GPU-памяти из user-space через mapping, переключение
  режимов `640x480/800x600/1024x768/1280x720/1280x1024` (максимальный 1280x1024 применяется при старте) и аппаратный
  page flip через VBE `Y_OFFSET`; автозагрузка внешнего пакета
  `/system/drivers/drm-kms/` (`/etc/drivers.conf`, `delta-driver`),
  команда `drm`, suite `drmtest` и QEMU-тест `make test-drm-qemu`.

## Рендеринг и управление окнами (пункты 4.1.2 и 4.1.3)

- [Рендеринг](4.1.2-rendering.md) — программный композитор
  `kernel/drm_wm.{h,c}`: syscalls `SYS_DRM_WIN_CREATE/DESTROY/SET_ATTR/
  ZORDER/COMPOSE/LIST` (169–174), частичная damage-перерисовка
  `SYS_DRM_WIN_COMPOSE_RECT` (175) без полноэкранной очистки, частота
  обновления экрана `SYS_GET_REFRESH_HZ` (176), прямое чтение/запись VRAM
  через identity-карту ядра, alpha blending (`NONE/ALPHA/ADD`),
  nearest-neighbour scaling (`STRETCH/FIT`), детерминированные
  shader-анимации (`FADE/SLIDE/WIPE`), обёртки `delta_drm_win_*`, suite
  `drmtest wm`, QEMU-тест `make test-drm-qemu`.
- [Управление окнами](4.1.3-window-management.md) — stacking и
  z-order (`RAISE/LOWER/TOP/BOTTOM/ABOVE/BELOW`), декорации (рамка и
  title bar), fullscreen через page flip на FB окна и возврат на
  консольный FB; ёмкость 7 окон, проверки `drmtest wm/wmfull/wmrestore`.
  damage-обновление через `SYS_DRM_WIN_COMPOSE_RECT` без мерцания,
  привязка к `SYS_GET_REFRESH_HZ`, исправления ringpolicy (DRM для
  ring3), курсора и статусной строки.

## Wayland (пункты 4.2.1 и 4.2.2)

- [Wayland: базовые протоколы](4.2.1-wayland-core.md) — `deltaway.{h,c}`:
  wire-кодек Wayland, серверное и клиентское состояние, `wl_display`,
  `wl_registry`, `wl_compositor`, `wl_surface`, `wl_buffer`, `wl_seat`
  (`wl_keyboard`, `wl_pointer`, `wl_touch`), `xdg_shell` (`xdg_wm_base`,
  `xdg_surface`, `xdg_toplevel`), loopback-транспорт и интеграция с
  `drm_wm`; host-тест `make test-wayland` и QEMU-suite `waylandtest`.
- [Wayland: расширения](4.2.2-wayland-extensions.md) — `wl_shm`
  (inline `shmid`, пулы/буферы), `wl_drm` (DRM FB как GPU-буфер),
  `xdg-decoration` (server/client-side режимы), `gtk_shell1`/
  `gtk_surface1` (минимальный GNOME-совместимый набор), backend
  `deltaway_drm.c` (SHM→DRM FB, ввод клавиатуры/мыши) и исправление
  `proc_find_free_block` для маппинга крупных буферов; QEMU-тест
  `make test-wayland-qemu`.

## Input (пункт 4.3) и пакет композитора `/system/services/compositor`

- [Устройства ввода](4.3.1-input-devices.md) — `kernel/input.{h,c}`:
  evdev-события `struct sys_input_event`, устройства
  `/dev/input/event0..2` (клавиатура PS/2+USB, PS/2 мышь, виртуальный
  touch), виртуальные устройства до 6 слотов, syscalls
  `SYS_INPUT_DEV_COUNT/DEV_INFO/READ/INJECT/DEV_CREATE/DEV_DESTROY`
  (177–182), обёртки `delta_input_*`, VFS-каталог `/dev/input` в
  `devfs.c`; QEMU-suite `evdevtest`, тест `make test-input-evdev-qemu`.
- [Обработка ввода](4.3.2-input-processing.md) — `programs/common/dinput.{h,c}`:
  key mapping EN/RU (`Shift XOR Caps`, переключение `Ctrl+Shift`), простой
  IME на dead-key compose, UTF-8, маршрутизация `key → text → pointer →
  touch` с независимыми раскладками/IME по seat-ам (до 4), focus-клиент
  на seat; host-тест `make test-dinput` (91 проверка).
- [Композитор и `/system/services/compositor`](4.3-compositor.md) —
  `/system/services/compositor/compositor.elf`, `compositor.dsys` (JSON-манифест
  `dsys_parse`: format/abi/name/version/binary/elf/type/ring/deps) и
  `compositor.drv` (user-space драйвер через `driver_entry`, загрузка
  через usrdrv); `programs/compositor/main.c`, `drivers/system/services/compositor/`,
  `programs/common/dsys.{h,c}`, `tools/install_compositor.sh` и
  `tools/make_iso.py --compositor-dir`; host-тест `make test-dsys` и
  QEMU-тест `make test-input-evdev-qemu`.

## Пункт 2.3.1 «Структура директории /drivers/»

- [Структура директории drivers](2.3.1-driver-dirs.md) — канонические
  каталоги классов `drivers/input/`, `drivers/block/`, `drivers/net/`,
  `drivers/gpu/`, `drivers/audio/`, `drivers/usb/`, `drivers/virt/` с README-описаниями;
  существующие реализации PS/2, USB, storage и video сохранены, legacy-пути
  `drivers/storage/` и `drivers/video/` зафиксированы; host-тест
  `make test-driver-dirs`.

## Отладка: `SYS_SHELL_INFO`, boot-самотест и синий экран смерти (BSOD)

- [Отладочные программы и BSOD](bsod-debug.md) — тестовые ELF из
  `programs/` и каталог `/programs/debug` из поставки удалены;
  `kernel/bsod.{h,c}` — полноэкранный BSOD с STOP-кодом, деталями,
  регистрами и serial-маркером, вызываемый из `panic()`, фатальных
  исключений, `SYS_BSOD=127` (`delta_bsod`) и shell-команды `fault`; на
  BSOD работают Ctrl+Alt+Del (перезагрузка) и ACPI-сигнал выключения.
  Ранний встроенный ACPI-fallback `drivers/acpi/acpi.c`
  входит в ACPI-режим через `FADT.SMI_CMD/ACPI_ENABLE` с ожиданием `SCI_EN`,
  разбирает XSDT/RSDT, DSDT/SSDT `_S5`, настраивает level-trigger SCI в
  ELCR, обрабатывает PWRBTN и выполняет двухфазное S5-выключение.
  Полноценный внешний ACPI/AML-драйвер `drivers/acpi/acpi/` (`acpi.drv`)
  автозагружается по `SYS_HW_MATCH acpi`, строит AML-пространство имён из
  DSDT/SSDT, вычисляет `_S5`/`_S3`/`_LID`/батарею/термозоны и передаёт
  состояние в ядро через `SYS_DRV_ACPI_CLAIM`/`SYS_DRV_ACPI_NOTIFY`
  (подробно: `Documents/os/6.3.1-acpi.md`).

## Драйверы: структура и USB-клавиатура

- Канонические каталоги классов драйверов: `drivers/input/`,
  `drivers/block/`, `drivers/net/`, `drivers/gpu/`, `drivers/audio/`,
  `drivers/usb/` (README и `make test-driver-dirs`). Драйверы сгруппированы
  по подсистемам: `drivers/video/` (legacy VGA/framebuffer),
  `drivers/input/keyboard/` (PS/2 и единый диспетчер событий),
  `drivers/usb/` (UHCI, USB-хабы и HID boot-клавиатура),
  `drivers/storage/` (legacy ATA/ATAPI, AHCI, floppy), `drivers/bus/` (PCI),
  `drivers/acpi/`, `drivers/rtc/`, `drivers/system/` и
  `drivers/filesystem/`.
- USB-подсистема работает в polled-режиме: `uhci.c` находит PCI-контроллер
  UHCI, сбрасывает корневые порты, выполняет control-транзакции для
  enumeration устройств, поддерживает USB-хабы (класс 9) с опросом портов
  и подключает HID boot-клавиатуру как на корневом порту, так и за хабом.
  `usb_keyboard.c` разбирает 8-байтовый boot-report, передаёт
  ASCII/`KEY_*` с модификаторами в общий поток `keyboard_poll_key()` и
  реализует автоповтор удерживаемой клавиши (задержка 500 мс, далее
  100 мс). Ядро вызывает `usb_init()` после `keyboard_init()`.
- Диагностика: команда shell `usb` (`controllers`, `keyboard`, число
  отчётов/клавиш и `hubs`); тест `make test-usb-qemu` проверяет корневой
  порт, клавиатуру через хаб и автоповтор.
- [Мышь и графический курсор](1.7.6-mouse.md) — polled-драйвер PS/2
  auxiliary port `drivers/input/mouse/ps2_mouse.c`, маршрутизация AUX-байтов
  из `ps2.c`, SVG-исходник `assets/cursors/default.svg` и генератор
  `tools/svg_to_cursor.py` → `drivers/video/mouse_cursor.h`; программный
  курсор в framebuffer'е (`vga_mouse_*`), команда shell `mouse`, тесты
  `test-mouse-cursor`/`test-mouse-qemu`.
- [Midnight Commander (mc)](1.7.7-mc.md) — двухпанельный файловый менеджер
  `programs/mc/mc.c`: каталоги/файлы, просмотрщик, `F1..F10`, мышь через
  `SYS_MOUSE_STATE`, новые сисколлы `SYS_READ_DIR`/`SYS_GET_CWD`;
  тест `make test-mc-qemu`.
- **btop++** — системный монитор `programs/btop/btop.c` на новых syscall
  мониторинга 208–214 (`SYS_CPU_STATS`, `SYS_LOADAVG`, `SYS_PROC_INFO`,
  `SYS_MEM_STATS`, `SYS_DISK_STATS`, `SYS_NET_STATS`, `SYS_SLEEP_IDLE`):
  блоки CPU/Mem/Disks/Net/Proc с графиками и метрами на глифах
  `symbols.dfnt`, темы, пресеты, меню/помощь/опции, мышь, сортировка,
  фильтр, дерево процессов, детали и SIGTERM/SIGKILL; тест
  `make test-btop-qemu`.
- **DeltaTerminal (cmd.elf), WM-окно и shell как обработчик команд** — цепочка
  `boot -> kernel -> deltaInit -> meteoritd (WM) -> DeltaTerminal (cmd.elf) -> deltaos_comand_line_interpretator.elf`.
  `deltaInit` на уровне `graphics` автоматически запускает
  `/system/bin/meteorit-wm.elf` (сервис `meteoritd`, `etc/services/meteoritd.link`),
  затем сессию `/system/bin/cmd.elf` (`etc/services/cmd.link`, `session=1`).
  `DeltaTerminal` (`cmd.elf`) при доступном `meteoritd` открывает в центре экрана окно
  командной строки Meteorit с заголовком и кнопками управления
  (`[_]`/`[O]`/`[X]`, перетаскивание) и конфигурацией по умолчанию из
  `/etc/dtty.conf` (пользовательский путь `/user/<name>/config/dtty.conf`
  поддержан `delta_config_read()` и будет использоваться после введения
  пользователей/ролей). Внутри работают prompt `[sda:/] deltaos> `,
  построчный редактор, история, прокрутка и `/system/bin/deltaos_comand_line_interpretator.elf`;
  при недоступном `meteoritd` остаётся текстовый fallback. `deltaos_comand_line_interpretator.elf`
  стал только обработчиком команд: принимает строки от `DeltaTerminal` (`cmd.elf`) через
  DeltaIPC (`DTTY_IPC_CMD`/`DTTY_IPC_DONE`) и передаёт их в
  `SYS_SHELL_CMD` (`kernel/shell.c`). Старый `compositor` переведён в
  окно командной строки рисует общий `meteorit_tui`.
  Команды shell (`kernel/shell.c`): `ls`, `lsblk`, `lsusb`, `pwd`, `cd`,
  `mkdir`, `touch`, `cat`, `rm`, `rm -rf`, `cp SRC DST`, `mv SRC DST`,
  `rename OLD NEW`, `mkfs`, `date`, `dmesg`, `power`, `clear`, `help` и
  запуск ELF-программ. `cp`/`mv` работают с файлами (в т.ч. между томами;
  `mv` при необходимости копирует и удаляет источник), `rename`/`mv`
  поддерживают FAT-переименование; `lsusb` выводит перечисленные
  UHCI-устройства (`drivers/usb/uhci.c`: адрес, VID:PID, класс, тип),
  `lsblk` — диски/разделы/ФС; `dmesg` печатает полный журнал загрузки,
  boot-самотеста и событий программ. Диагностическая команда `acpi info`
  удалена. Тесты: `make test-dtty-qemu`, `make test-shell-commands-qemu`,
  `make test-scrollback-qemu`, `make test-shell-gl-qemu`, `make test-status`,
  `make test-nano`.

## Пользовательские программы

- [PROGRAMS.md](../PROGRAMS.md) — руководство разработчика программ:
  контракт ELF-загрузки (`kernel/elf.c`, точка входа `delta_main`),
  системные вызовы `syscall`/`sysret` (`kernel/syscall.h`), библиотека
  `programs/common/libdelta.*` и унифицированная сборка каталогов
  `programs/<имя>/` верхним Makefile (включая готовые ELF без исходников).

## Общий контракт boot_info

Загрузчик любого пути оставляет `boot_info_t` (`boot/bootinfo.h`)
по физическому `0x5000`; валидность — проверка `magic == 0x53724572`.
Графика: BIOS-загрузчик оставляет текстовый режим 80×25 и `fb.addr==0`;
ядро (`kernel/kernel.c`) после инициализации и до shell переключает BIOS-VBE
на 1280×1024x32 (fallback 1024×768x32/8).
На UEFI GOP framebuffer уже задан загрузчиком (`fb.addr!=0`, `bpp=32`).
`fb_format` читается для 32 bpp.
Поля `total_memory` (байты), `rsdp_addr`, `tables_phys`,
`kernel_mem_start/end` заполняются обоими путями (UEFI — из
`GetMemoryMap`/конфиг-таблиц, BIOS — E820 и скан RSDP). Карту памяти
(`memmap_addr/count/version` + `mem_region_t[]` по `MEMMAP_ADDR`)
потребляет физический аллокатор (TODO 1.2.1, `kernel/physmem.c`),
`rsdp_addr/tables_phys` — ACPI (TODO 6.3.1).

Отладочные метки debugcon (порт `0xE9`), порядок при загрузке:
UEFI — `U F G X P K C`; legacy — `G M A P K C`; затем `Y` — физическая
память инициализирована (`N` — отказ), `V` — виртуальная память:
таблицы identity-карты построены, CR3 загружен, paging 4 KiB включён
и проба (в т.ч. CoW page fault) пройдена; `v` — paging недоступен,
ядро работает без него. Далее `E` — исключения и защита стека готовы
(`kernel/exceptions.c`: границы стека, canary, guard-страница снята с
карты при включённом paging), затем `H` — куча ядра (slab-аллокатор) готова
(проба kmalloc/pool), `h` — недоступна. Ошибка загрузчика — метка `!`.

## Тесты загрузки

| Цель Makefile | Файл теста | Что проверяет |
|---|---|---|
| `make test-boot` | `tests/test_boot_fat32_qemu.py` | BIOS-HDD: загрузка exFAT-образа |
| `make test-iso` | `tests/test_iso_qemu.py` | ISO/El Torito грузится с CD до shell; Joliet, `/programs` и `/programs/debug`, запуск `deltafstest.elf` и `posixtest.elf` с read-only CD (CD-only и CD+пустой HDD) |
| `make test-legacy` | `tests/test_legacy_qemu.py` | порядок маркеров `GMAPKC` на HDD- и ISO-путях (E820+RSDP) |
| `make test-uefi` | `tests/test_uefi_qemu.py` | маркеры `UFGXPKC`, GOP-консоль, GPT-диск по AHCI/SATA и загрузка UEFI ISO с SATA CD (`/programs`, `deltafstest.elf`) |
| `make test-status` | `tests/test_status_qemu.py` | панель задач WM (Start/окно/лоток/часы), RTC и shell в QEMU |
| `make test-printk` | `tests/printk_test.c` | host: форматтер printk, уровни, кольцо klog |
| `make test-printk-qemu` | `tests/test_printk_qemu.py` | printk-баннер и boot_info в debugcon после `K`/`C` |
| `make test-physmem` | `tests/test_physmem.c` | host: bitmap-аллокатор (alloc/free, дыры карты, исчерпание) |
| `make test-physmem-qemu` | `tests/test_physmem_qemu.py` | маркеры `GMAPKCY` на HDD- и ISO-путях |
| `make test-vmem` | `tests/test_vmem.c` | host: таблицы страниц, map/unmap, CoW/fork, откаты при NOMEM |
| `make test-vmem-qemu` | `tests/test_vmem_qemu.py` | маркеры `GMAPKCYV` и строка `[vmem] paging on` на HDD- и ISO-путях |
| `make test-heap` | `tests/test_heap.c` | host: классы, переиспользование объектов, крупные аллокации, krealloc, пулы, статистика |
| `make test-heap-qemu` | `tests/test_heap_qemu.py` | маркеры `GMAPKCYVH` и строка `[heap] slab allocator on` на HDD- и ISO-путях |
| `make test-exceptions` | `tests/test_exceptions.c` | host: имена векторов, декодирование #PF/#GP, guard/canary/ESP стека, dispatch CoW-#PF и фатальных исключений |
| `make test-exceptions-qemu` | `tests/test_exceptions_qemu.py` | QEMU: маркеры `GMAPKCYVEHI`, shell `fault div0|gp|pf` дампит #DE/#GP/#PF-stack-overflow в debugcon |
| `make test-iso9660` | `tests/test_iso9660.c` | host: ISO9660/Joliet драйвер (mount/list/stat/read, multi-extent, чередование монтов) |
| `make test-cdrom` | `tests/test_cdrom_qemu.py` | QEMU: CD `sr0` (`lsblk`, `ls sr0:/`, read-only), загрузка только с CD и CD+HDD |
| `make test-usb-qemu` | `tests/test_usb_keyboard_qemu.py` | QEMU: UHCI, USB HID boot-клавиатура на корневом порту и через USB-хаб, автоповтор |
| `make test-acpi-qemu` | `tests/test_acpi_qemu.py` | QEMU: внешний ACPI/AML-драйвер, таблицы/методы, claim в ядро, ACPI powerdown |
| `make test-shell-commands-qemu` | `tests/test_shell_commands_qemu.py` | QEMU: help, `lsblk`/`lsusb`, `cp`/`mv`/`rename`, полный `dmesg` и удалённая `acpi info` |
| `make test-dtty-qemu` | `tests/test_dtty_qemu.py` | QEMU: цепочка deltaInit → meteoritd/WM → cmd.elf (dtty) → deltaos_comand_line_interpretator.elf, `/etc/dtty.conf`, центрированное окно с кнопками, prompt/история и команды shell |
| `make test-mouse-cursor` | `tests/test_mouse_cursor.py` | host: генератор SVG-курсора и актуальность `drivers/video/mouse_cursor.h` |
| `make test-mouse-qemu` | `tests/test_mouse_qemu.py` | QEMU: PS/2 мышь, движение, кнопки, отрисовка SVG-курсора и восстановление фона |
| `make test-mc-qemu` | `tests/test_mc_qemu.py` | QEMU: mc — две панели, выбор мышью, курсор, просмотр файла, F3/ESC/F10 |
| `make test-btop-qemu` | `tests/test_btop_qemu.py` | QEMU: btop — RGB-UI CPU/Mem/Disks/Net/Proc, мышь, пресеты, помощь, опции/тема, сортировка, дерево, фильтр, детали, пауза, kill-диалог, выход |
| `make test-sched` | `tests/test_sched.c` | host: PCB, кадры, MLFQ-очереди 0–139, выбор приоритета, demotion, aging, SMP per-CPU/affinity/balance |
| `make test-sched-qemu` | `tests/test_sched_qemu.py` | QEMU: `sched`, `./testmenu.elf schedtest|mlfqtest`, преемпция, приоритеты, demotion/aging и отзывчивость shell |
| `make test-testmenu-qemu` | `tests/test_testmenu_qemu.py` | QEMU: удаление тестовых команд из shell, интерактивное меню `testmenu.elf` (выбор теста, возврат в меню, выход `q`) |
| `make test-smp` | `tests/test_smp.c` | host: разбор ACPI MADT (enabled/disabled CPU, LAPIC override, BSP), счётчики топологии |
| `make test-smp-qemu` | `tests/test_smp_qemu.py` | QEMU `-smp 2`: `smp` (MADT, 2 CPU), `./testmenu.elf smptest` (affinity/load balance), `./testmenu.elf schedtest` |
| `make test-process` | `tests/test_process.c` | host: fork/exec/wait/exit, зомби, переподчинение, группы процессов, task binding |
| `make test-process-qemu` | `tests/test_process_qemu.py` | QEMU: `proc`, `./testmenu.elf proctest` ×2, очистка таблицы и `./testmenu.elf schedtest` после процессов |
| `make test-userfork-qemu` | `tests/test_userfork_qemu.py` | QEMU: изоляция ELF (глобалы после fork), user `fork`/`exec`/`wait`, очистка процессов и `./testmenu.elf schedtest` |
| `make test-threads` | `tests/test_threads.c` | host: таблица потоков, kernel threads, TLS, mutex/semaphore и handle-API |
| `make test-threads-qemu` | `tests/test_threads_qemu.py` | QEMU: `./testmenu.elf kthreadtest` + `./testmenu.elf threads` (pthreads/TLS/mutex/semaphore), `proc` и `./testmenu.elf schedtest` |
| `make test-ipc` | `tests/test_ipc.c` | host: pipes/EOF, signals, shared memory, message queues, zero-copy IPC-сообщения (shm-дескрипторы, hold/detach), SQ/CQ-кольцо (pending RECV_ZC, async CQE) и очистка процесса |
| `make test-ipc-qemu` | `tests/test_ipc_qemu.py` | QEMU: `./testmenu.elf iptest` (pipes/signals/shm/mq), очистка `proc` и `./testmenu.elf schedtest` |
| `make test-deltaipc` | `tests/test_deltaipc.c` | host: протокол DeltaIPC, сериализация, D-Bus адаптер и реестр имён |
| `make test-deltaipc-qemu` | `tests/test_deltaipc_qemu.py` | QEMU: `./testmenu.elf deltaipctest` (inline, SHM, D-Bus, fork-сценарий), `proc` и `./testmenu.elf schedtest` |
| `make test-wayland` | `tests/test_wayland.c` | host: Wayland wire-кодек, registry/globals, surface/shm/xdg, `wl_drm`, seat/input, decoration и gtk_shell на мок-backend |
| `make test-wayland-qemu` | `tests/test_wayland_qemu.py` | QEMU: `./testmenu.elf waylandtest` ×2 (SHM/DRM, xdg_shell, decorations, input, gtk_shell) и `drmtest wmrestore` |
| `make test-dinput` | `tests/test_dinput.c` | host: keymap EN/RU, Shift/Caps, Ctrl+Shift, IME dead keys, UTF-8, маршрутизация и два seat-а (91 checks) |
| `make test-dsys` | `tests/test_dsys.c` | host: разбор `.dsys` (валидный/ошибочные поля, реальный `compositor.dsys`) (26 checks) |
| `make test-input-evdev-qemu` | `tests/test_input_evdev_qemu.py` | QEMU: `/system/services/compositor` (`.elf/.dsys/.drv`), `compositor.elf`/`driver`, `testmenu.elf evdevtest` (evdev/touch/devfs/seat1/клавиатура) |
| `make test-vfs` | `tests/vfs_host_test.c` | host (FAT16/FAT32): VFS stat/list, типы объектов, `object_info_t`, тома, монтирования, `/dev`-фикстура |
| `make test-vfs-qemu` | `tests/test_vfs_qemu.py` | QEMU: `/programs/debug/testmenu.elf vfstest` (`delta_stat`/`delta_get_type`), `proc` и `./testmenu.elf schedtest` |
| `make test-deltafs` | `tests/deltafs_host_test.c` | host: superblock, inode table, CoW on/off, журнал/replay, VFS-адаптер DeltaFS, файловые операции, ACL, xattr, AES-256-XTS, операции с директориями/cwd/рекурсия (279 checks) |
| `make test-deltafs-qemu` | `tests/test_deltafs_qemu.py` | QEMU: `./testmenu.elf deltafstest` (superblock/inode/CoW/journal + файлы/ACL/xattr/crypto + директории/cwd/рекурсия), `proc` и `./testmenu.elf schedtest` |
| `make test-devfs` | `tests/devfs_host_test.c` | host: `/disks`, `/dev`, `blockdev_info_t`, device/blockdev API, read-only ATAPI, границы и 16 слотов, динамические узлы (126 checks) |
| `make test-devfs-qemu` | `tests/test_devfs_qemu.py` | QEMU: `./testmenu.elf devtest` (sda/sr1, `/dev`, blockdev/device API), `proc` и `./testmenu.elf schedtest` |
| `make test-hal` | `tests/hal_host_test.c` | host: реестр устройств HAL, встроенные `/dev/null` и `/dev/zero`, devfs-мост и fallback, `open/read/write/ioctl/close`, лимиты таблиц, регистрация кастомного устройства (72 checks) |
| `make test-usrdrv-qemu` | `tests/test_usrdrv_qemu.py` | QEMU: `/programs/debug/testmenu.elf usrdrvtest` — версии/ABI, load/unload `udrv.elf`, sandbox-отказы, crash recovery (`max_restarts=2`, `crashes=3`, `restarts=2`, `last_status=42`), `proc` и `schedtest` |
| `make test-lcompat` | `tests/lcompat_host_test.c`, `tests/run_lcompat_test.sh` | host: транслятор Linux API → HAL, адаптер ops → `hal_device_ops_t`, таблица символов, зависимости/циклы/импорты, load/unload/poll (87 checks) |
| `make test-lcompat-types` | `tests/lcompat_types_host_test.c`, `tests/run_lcompat_types_test.sh` | host: input-события, DRM/KMS режимы и page flip/DPMS, ALSA PCM и `sndnull`, netdev и loopback `lo` (107 checks) |
| `make test-driver-dirs` | `tests/test_driver_dirs.py` | host: канонические каталоги `drivers/{input,block,net,gpu,audio,usb,virt}`, README, существующие драйверы и legacy-пути (60 checks) |
| `make test-driver-pkg` | `tests/driverpkg_parse_test.c`, `tests/run_driverpkg_parse_test.sh` | host: разбор `driver_manifest.json` внешних драйверов (27 checks) |
| `make test-driver-entry` | `tests/driver_entry_test.c`, `tests/run_driver_entry_test.sh` | host: `driver_entry.c`, init/exit, ожидание `USRDRV_MSG_UNLOAD`, макрос `DELTA_DRIVER_REGISTER` (13 checks) |
| `make test-driverpkg-qemu` | `tests/test_driverpkg_qemu.py` | QEMU: `/system/drivers/<name>/` — системные `qemu-vga`/`qemu-ac97` + `okdrv`/`badcall`/`crashdrv`, legacy `manifest.json`, BSOD `0xC0`/`0xC1`/`0xC2`, shell без внешних драйверов (7 сценариев) |
| `make test-video-audio-qemu` | `tests/test_video_audio_qemu.py` | QEMU: `qemu-vga` Bochs VBE 1024x768x32 + MMIO write test, `qemu-ac97` DMA PCM Out 48 кГц и ненулевой WAV; сценарий без AC'97 |
| `make test-audio-drivers` | `tests/test_audio_drivers_qemu.py` | QEMU: `intel-hda` (`hda-output`, 48 кГц, WAV), `ES1370` (ветка `es1371`, 44.1 кГц, WAV) и `sb16` (8-bit DMA, WAV) |
| `make test-vbox-drivers` | `tests/test_vbox_drivers.py` | QEMU без устройств VirtualBox (`vboxguest`/`vboxvideo` → `device not present`) и реальная VirtualBox VM: маркеры `VBOXGUEST ready` и `VBOXVIDEO ready ... set=ok mode=1280x1024 bpp=32` |
| `make test-lxcompat-qemu` | `tests/test_lxcompat_qemu.py` | QEMU: `/programs/debug/testmenu.elf lxmodtest` загружает `lxbase → lxmid → lxtop` (`lxdrv.elf`), проверяет импорты, порядок, отказ выгрузки, перезагрузку, `proc` и `schedtest` |
| `make test-lxtypes-qemu` | `tests/test_lxtypes_qemu.py` | QEMU: `/programs/debug/testmenu.elf lxtypetest` регистрирует/загружает модули `tinput/tdrm/talsa/tnet`, проверяет `driver_type`, маркеры `lxdrv`, `proc` и `schedtest` |
| `make meteoritd-test` | `tests/test_meteoritd.c` | host: ядро meteoritd — scene graph/z-order, damage (partial/occlusion), triple buffering, `QUEUE_FULL`-backpressure, cursor/implicit grab, modeset, title, resize, IPC-кодек v3, generation/ACL/валидация/fuzz |
| `make test-meteorit-lifecycle-qemu` | `tests/test_meteorit_lifecycle_qemu.py` | QEMU: убийство клиента во время COMMIT, `SurfaceLost`, освобождение слотов и повторный вход |
| `make test-meteorit-swapchain-qemu` | `tests/test_meteorit_swapchain_qemu.py` | QEMU: 3-буферный swapchain, acquire/release fences, frame callback, частичный damage (без full-screen), buffer age, порядок frame, resize и screendump окна |
| `make test-meteorit-memory` | `tests/test_meteorit_memory.c` | host: DeltaMemObject — pitch/выравнивание, жизненный цикл, домены/права, fence/sync, cmd_queue и backpressure |
| `make test-meteorit-compute` | `tests/test_compute_skeleton.c` | host: Vulkan/OpenCL-заделы на DeltaMemObject, очереди/fence, `org.deltaos.Compute` |
| `make test-gpu-contract` | `tests/test_gpu_contract.c` | host: общий ABI/caps GPU-драйверов, DRM lease/fence caps, 2D fill/copy/blit, software cursor plane (BO 64x64 ARGB/hotspot), vblank-пейсер |
| `make test-meteoritd-qemu` | `tests/test_meteoritd_qemu.py` | QEMU: автозапуск meteoritd/WM, pid-файл, DRM page flips, отсутствие software-cursor plane (`DRM-KMS: ... cursor=0 ...`, курсор рисует композитор) и vblank, центрированное окно dtty с заголовком/кнопками и работа deltaos_comand_line_interpretator.elf; perf-гейт `drmperf` и счётчик `scroll_us` после `help` + PageUp/PageDown (damage только по строкам); 9.6.3: p95 COMMIT < 1 мс, `copy_back_us=0` и `glcube 256x192` FPS >= 2x baseline после прогрева TCG JIT |
| `make test-meteorit-ipc` | `tests/test_meteorit_ipc.c` | host: конверт DeltaIPC, fast-path сообщения, ACL/generation, очередь коммитов и SurfaceLost |
| `make test-meteorit-ipc-qemu` | `tests/test_meteorit_ipc_qemu.py` | QEMU: `org.deltaos.*`, control/data plane, `SurfaceLost` при завершении клиента |
| `make test-drm-qemu` | `tests/test_drm_qemu.py` | QEMU: DRM/KMS card0 — режимы и caps, пул VRAM-буферов, прямой map-доступ, modeset 800x600→1280x1024 по screendump, page flip зелёного VRAM-буфера и возврат консоли |
| `make test-scrollback-qemu` | `tests/test_scrollback_qemu.py` | QEMU: прокрутка истории консоли TUI (`cmd.elf`/`dtty`) PgUp/PgDn (общий `vga_scrollback` с колесом мыши) и возврат к живому виду |
| `make test-shell-gl-qemu` | `tests/test_shell_gl_qemu.py` | QEMU: TUI/GL-рендер активного окна shell — панель задач WM, глифы, инвертированный курсор TUI и прокрутка PageUp/PageDown |

Все тесты — только stdlib Python; `QEMU`/`QEMU_X64` и `TIMEOUT_SCALE`
берутся из окружения, сборка идёт во временный `BUILD_DIR`.

- [Внешние драйверы CD/DVD и USB (2.3.6)](2.3.6-usb-and-cd-drivers.md)

- [Внешние драйверы файловых систем (2.3.7)](2.3.7-fs-drivers.md)

- [4.4. Графическая подсистема Meteorit и OpenGL/MGL](4.4-opengl.md)
- [4.5. Meteorit — этап 0: диагностика и baseline (METEORIT_PERF)](4.5-meteorit-baseline.md)
- [4.5. Meteorit — этап 1: эксклюзивный DRM-lease, fence и DriverEvent](4.5-meteorit-lock.md)
- [4.5. Meteorit — этап 2: шина D-Bus / DeltaIPC](4.5-meteorit-ipc.md)
- [4.5. Meteorit — этап 3: композитор meteoritd](4.5-meteoritd.md)
- [4.5. Meteorit — этап 4: DeltaMemObject и слой памяти](4.5-meteorit-memory.md)
- [4.5. Meteorit — этап 5: клиентский SDK libmeteorit](4.5-meteorit-sdk.md)
- [4.5. Meteorit — этап 7: расширение GPU-бэкендов](4.5-meteorit-gpu.md)
- [TODO: план переработки графической подсистемы Meteorit и DeltaIPC](../DeltaOS_TODO_Meteorit.md)

## Пункт 10.1.1 «Границы слоёв и ABI-версии»

- [ABI kernel↔userspace, handle/generation, права](abi.md) — `abi.h`,
  `kernel/meteorit_abi.{h,c}`, `SYS_METEORIT_ABI`, копирование структур
  без сырых указателей, единый `meteorit_status_t`.
- [Версионированный протокол client↔meteoritd](wire-protocol.md) — wire v2
  с явной схемой атрибутов, legacy-v[6] shim, `ABI_INFO`/`STATS_V2`.
- [Стабильный C API libmeteorit и backend](api.md) — `backend.h`/
  `backend.c`, таблица версий vtable, контекстный API без глобалов.
- Host-тест: `make test-abi` (`tests/test_abi.c`).

## Пункт 10.1.2 «Системный реестр DeltaMemObject»

- [Системный реестр DeltaMemObject](delta-memobject.md) — `SYS_DELTA_MEM=233`,
  глобальные `mem_id`/handle/generation, права/домены, placement,
  `ipc_shm`/KMS BO, экспорт в `md_buffer_t`/`wl_buffer`/внутренний dmabuf,
  учёт памяти и exit-очистка.
- Host-тест: `make test-meteorit-registry` (`tests/test_delta_mem_registry.c`).

## Пункт 10.1.3 «Единый набор форматов и цветовых пространств»

- [Канонические форматы и конверсии](delta-formats.md) — `delta_fmt.h`:
  8 форматов, явные байтовые раскладки, alpha straight/ignore/premult,
  RGB565-репликация, A8/RGB8/RGBA8888, задел NV12, legacy-алиасы
  MD_FMT/DMEM_FMT и миграция DGL `format=1`.
- Host-тест: `make test-delta-fmt` (`tests/test_delta_fmt.c`).
