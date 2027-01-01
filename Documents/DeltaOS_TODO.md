# 📋 DeltaOS: список задач (TODO)

Этот документ — пошаговый план развития учебной 64-битной операционной системы
DeltaOS: от базового ядра и драйверов до графики, сети и пользовательских
приложений. Структура простая: фазы идут по порядку (ядро → драйверы → сеть →
графика → пользовательские программы → дополнительные подсистемы), а каждая
задача отмечена флажком: `[x]` — выполнено, `[ ]` — ещё предстоит сделать.
Номера пунктов (например, 1.2.3) нужны для ссылок из тестов и документации.

**Версия:** 2.0
**Дата:** 12 декабря 2026
**Автор:** Виктор Максимов

**План переработки графической подсистемы Meteorit:** [Documents/fix_problem/DeltaOS_TODO_Meteorit.md](fix_problem/DeltaOS_TODO_Meteorit.md)

## Короткий словарь сокращений

- **ОС** — операционная система; **ELF** — формат исполняемого файла Linux/Unix;
  **ABI** — двоичный интерфейс взаимодействия программ и ядра.
- **IPC** — межпроцессное взаимодействие; **VFS** — виртуальная файловая система.
- **HAL** — слой абстракции от оборудования; **SMP** — многопроцессорная система.
- **CoW** — копирование страницы памяти при записи (copy-on-write).
- **IRQ** — аппаратное прерывание; **MMIO** — доступ к регистрам устройств
  через адреса памяти; **DMA** — прямой доступ устройств к памяти.
- **BIOS/UEFI** — старые и современные прошивки загрузки; **ACPI** — таблицы
  описания оборудования; **DRM/KMS** — подсистема вывода изображения в ядре;
  **GPU** — графический процессор.
- **POSIX** — стандарт интерфейсов Unix-подобных систем; **Wayland** — протокол
  графического сервера; **TUI** — текстовый (символьный) интерфейс.

---

## Фаза 1: Ядро (3 месяца)

### 1.1 Базовое ядро (2 недели)

- [x] **1.1.1** Настроить среду разработки

  - [x] Установить компилятор (GCC/Clang)
  - [x] Настроить сборочную систему (Make/CMake)
  - [x] Создать структуру проекта
  - [x] Настроить отладчик (GDB)


- [x] **1.1.2** Реализовать загрузчик (Bootloader)

  - [x] Написать UEFI bootloader
  - [x] Добавить загрузчик через legacy режим (BIOS)
    - [x] Проверить передачу boot_info в legacy-пути (magic, fb.*, total_memory, rsdp)
    - [x] Добавить ACPI RSDP detection в legacy-грузчики (bootloader.asm, iso_boot.asm)
    - [x] Проверить, что kernel читает fb_format от legacy-пути (VBE 32/8 bpp)
    - [x] Добавить/расширить тест загрузки legacy (test-boot) на debugcon-метки
    - [x] Документация legacy-пути и поля fb_format в Documents/os/1.1.2-legacy-bootloader.md (+ индекс Documents/os/README.md)
    - [x] Собрать и прогнать test-boot + test-iso (регрессия UEFI)
  - [x] Реализовать переход в защищенный режим
  - [x] Настроить GDT (Global Descriptor Table)
  - [x] Инициализировать IDT (Interrupt Descriptor Table)
  - [x] Тесты загрузки (test-legacy, test-uefi) и документация по коду в Documents/os/


- [x] **1.1.3** Базовая инициализация

   - [x] Настроить стеки для ядра (стек из _stack_end, размещённый в .bss)
   - [x] Инициализировать BSS секцию (entry.asm обнуляет по символам _bss_start/_bss_end)
   - [x] Настроить early printk для отладки (debugcon на порт 0xE9; void panic() выводит в debugcon и останавливает CPU)
   - [x] Реализовать panic() функцию

### Тесты по пункту 1.1.3

- [x] **1.1.3.T1** Host-тест для panic() (tests/test_panic.c: вывод в debugcon, halt-вызов)
- [x] **1.1.3.T2** Host-тест: panic('') и panic с переводом строки


- [x] **1.1.4** Ранний вывод ядра и журнал сообщений (early printk / klog)

  - [x] **1.1.4.1** Форматирующее ядро `kernel/printk.{h,c}`: `kvsnprintf()`/`ksnprintf()`
    без libc и кучи (конверсии `%c %s %d %i %u %x %X %p %%`, флаги `-`/`0`,
    ширина, модификаторы длины `l`/`ll`/`z` для чисел; семантика возврата и
    усечения — как у snprintf; неизвестные конверсии выводятся буквально)
  - [x] **1.1.4.2** Ранний вывод в debugcon (порт `0xE9`): `kputc()`/`kputs()`/`kprintk()`
    через заменяемый backend `klog_putchar()` (по умолчанию — `outb`, работает до
    VGA); уровни `KLOG_EMERG`..`KLOG_DEBUG` и фильтр `klog_print()`/`klog_set_min_level()`
  - [x] **1.1.4.3** Кольцевой журнал klog в BSS (4 КиБ, перезапись старых байт):
    `klog_init()`/`klog_len()`/`klog_copy()`/`klog_dump()`/`klog_dropped()` и
    команда shell `dmesg` для просмотра журнала
  - [x] **1.1.4.4** Интеграция в ядро: `panic()` и обработчик исключений IDT — через
    printk (без собственных `dbg_putc`/`dbg_hex32`); `kernel.c` в начале `main()`
    логирует баннер и сводку `boot_info` (magic, total_memory, framebuffer, RSDP)

### Тесты по пункту 1.1.4

- [x] **1.1.4.T1** Host-тест форматтера (tests/printk_test.c): конверсии, ширина,
  zero-pad, left-justify, усечение, NULL-строки, INT_MIN, неизвестные спецификаторы
- [x] **1.1.4.T2** Host-тест журнала и уровней: захват backend'a, фильтр по уровню,
  кольцевой буфер при переполнении (порядок, счётчик потерянного), copy/dump
- [x] **1.1.4.T3** Host-регрессия panic() (tests/test_panic.c): линковка настоящих
  `panic.c`+`printk.c` с подменой backend/halt, в т.ч. panic(NULL)
- [x] **1.1.4.T4** QEMU-тест debugcon: после маркеров `K`/`C` в выводе есть баннер
  printk и сводка boot_info (tests/test_printk_qemu.py, `make test-printk-qemu`)


### 1.2 Управление памятью (3 недели)

- [x] **1.2.1** Физическая память

  - [x] Расширить протокол загрузки: `mem_region_t` и поля `memmap_addr/count/version`
    в хвосте `boot_info_t` (офсеты 76/80/84, sizeof 88; нормализованная карта —
    по `MEMMAP_ADDR` 0x6000, до 128 записей, type 1 = usable RAM)
  - [x] UEFI: сохранять нормализованную карту памяти из `GetMemoryMap` по
    `MEMMAP_ADDR` (usable — только `EFI_CONVENTIONAL_MEMORY`) и заполнять
    `kernel_mem_start/end` (`boot/efi/main.c`)
  - [x] Legacy BIOS: сохранять Е820-записи таблицей `mem_region_t` по
    `MEMMAP_ADDR` (`boot/biosinfo.asm`, паритет с UEFI)
  - [x] Bitmap-аллокатор `kernel/physmem.{h,c}`: ядро `physmem_init_regions()`
    без обращений к железу (хост-тестируемо); управляется память от 1 MiB,
    bitmap кладётся в конец верхнего usable-региона, образ ядра и сам bitmap
    резервируются
  - [x] `physmem_init()` из `boot_info` (fallback по `total_memory`, если карты нет)
  - [x] `alloc_page()`/`free_page()` и `alloc_pages()`/`free_pages()` + статистика
    (total/free/used страниц)
  - [x] Подключение в `kernel/kernel.c`: инициализация при старте, пробная
    аллокация/освобождение, метка `Y` в debugcon, статистика страниц на консоли

### Тесты по пункту 1.2.1

- [x] **1.2.1.T1** Host-тест аллокатора (tests/test_physmem.c, `make test-physmem`):
  alloc/free и переиспользование, дыры/reserved-регионы карты, исчерпание,
  двойной и мусорный free, переинициализация, малый буфер bitmap
- [x] **1.2.1.T2** QEMU-тест загрузки (tests/test_physmem_qemu.py,
  `make test-physmem-qemu`): маркеры `GMAPKCY` на FAT32-HDD и ISO-путях


- [x] **1.2.2** Виртуальная память

  - [x] **1.2.2.1** Ядро таблиц страниц без железа (`kernel/vmem.{h,c}`):
    4-уровневый каталог x86_64 (PML4/PDPT/PD/PT по 512 записей,
    большие 2-MiB страницы PS), флаги PTE
    (present/writable/user/cache/accessed/dirty), обход и translate
    виртуальный → физический адрес; аллокация кадров и доступ к ним —
    через callback'и (в ядре — `alloc_page()` и identity-указатели, в
    хост-тестах — фейковая RAM), счётчики ссылок кадров (refcount,
    `uint16_t`) — внешним буфером, как bitmap в 1.2.1
  - [x] **1.2.2.2** `map_memory()`/`unmap_memory()` (+ варианты на диапазон):
    создание/удаление таблиц страниц при map/unmap, проверка выравнивания
    и «уже замаплено», откат диапазона при ошибке, `invlpg` в ядре;
    `unmap_memory()` освобождает кадр по нулевому refcount'у и удаляет
    опустевшую таблицу страниц
  - [x] **1.2.2.3** Включение paging: полная identity-карта `[0, 4 GiB)`
    (RAM от `physmem` кэшируема, всё выше — MMIO/framebuffer/ACPI с PCD;
    иначе драйверы, писавшиеся под `phys == virt`, падают с #PF уже на
    `acpi_init()` в shell); загрузка CR3, биты CR0.PG|WP; при отсутствии
    `physmem` ядро продолжает работу без paging (метка `V`/`v` в
    debugcon после `Y`)
  - [x] **1.2.2.4** Copy-on-write: fork адресного пространства с общими
    страницами (writable PTE обеих копий → read-only + бит CoW, refcount++),
    разрешение записи по page fault (refcount==1 — вернуть writable на
    месте, refcount>1 — копировать страницу в новый кадр), обработчик
    вектора #PF в `idt.c` (не-CoW неисправности остаются фатальными)
  - [x] **1.2.2.5** Наблюдаемость и документация: команда shell `vmem`
    (статус paging, PD, число замапленных страниц), описание в
    `Documents/os/1.2.2-vmem.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.2.2

- [x] **1.2.2.T1** Host-тест (tests/test_vmem.c, `make test-vmem`): создание
  пространства, map/unmap и их диапазоны, translate и флаги, уже
  замапленные/невыровненные адреса, создание и освобождение таблиц страниц,
  исчерпание кадров с откатом
- [x] **1.2.2.T2** Host-тест CoW (tests/test_vmem.c): fork с общими
  страницами, понижение writable→RO+CoW в обеих копиях, разрешение записи
  при refcount>1 (копия, изоляция данных) и refcount==1 (на месте),
  отказ `vm_handle_page_fault()` для чтений/не-CoW/отсутствующих страниц,
  освобождение кадров при unmap/destroy ребёнка
- [x] **1.2.2.T3** QEMU-тест (tests/test_vmem_qemu.py,
  `make test-vmem-qemu`): маркеры `GMAPKCYV` и строка журнала о включённом
  paging на FAT32-HDD и ISO-путях; ядерный пробный тест при старте также
  проверяет настоящий page fault с копированием CoW


- [x] **1.2.3** Kernel heap
  - [x] **1.2.3.1** Реализовать slab allocator: размерные классы
    16–1024 байт (по 1 странице 4 KiB на slab, заголовок в начале,
    свободные объекты в intrusive-списке), крупные аллокации страницами
    (>1024 байт), поиск заголовка по маске страницы в `kfree()` — O(1)
  - [x] **1.2.3.2** Написать kmalloc(), kfree(): `kmalloc/kzalloc/krealloc/
    kfree`, `heap_object_size()`, повторное использование freed-объектов;
    мост к `physmem` через `heap_ops_t` (identity-карта)
  - [x] **1.2.3.3** Memory pools: `kmem_cache_create/destroy/alloc/free`
    для кэшей фиксированного размера, не смешиваемых с общими классами;
    пулы из статического массива, destroy возвращает страницы аллокатору
  - [x] **1.2.3.4** Оптимизация производительности: кэши с
    `active`-slab'ом (типичный alloc/free O(1), без обхода списка),
    intrusive free-list без выделений, `krealloc()` без копирования при
    достаточной ёмкости; slab'ы-запас свободных объектов
  - [x] **1.2.3.5** Наблюдаемость и документация: метка `H`/`h` и
    строка `[heap] ...` при старте, команда shell `heap` со статистикой,
    описание в `Documents/os/1.2.3-heap.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.2.3

- [x] **1.2.3.T1** Host-тест (tests/test_heap.c, `make test-heap`):
  отклонение неполных ops, классы и выравнивание, переиспользование
  freed-объектов, рост числа slab'ов, крупные аллокации и возврат страниц,
  `kzalloc`/`krealloc` (рост/копия/`0`), memory pools (создание/alloc/free/
  destroy, отказ для слишком большого пула), согласованность статистики
- [x] **1.2.3.T2** QEMU-тест (tests/test_heap_qemu.py,
  `make test-heap-qemu`): маркеры `GMAPKCYVH` и строка журнала
  `[heap] slab allocator on` на FAT32-HDD и ISO-путях; ядерная проба при
  старте проверяет kmalloc/kzalloc/krealloc/kfree и memory pool

### 1.3 Прерывания и исключения (2 недели)

- [x] **1.3.1** Обработчики прерываний

  - [x] Написать ISR (Interrupt Service Routines): общие
    assembly-стабы IDT в `kernel/idt_asm.S` ведут все векторы
    через `idt_common_stub` в `idt_exception_handler`
  - [x] Реализовать IRQ handlers: `kernel/irq.{h,c}` — таблица
    обработчиков на 16 IRQ, `irq_register_handler()`,
    `irq_dispatch()`, `irq_handler_entry()` и обработчик по
    умолчанию с EOI и записью в klog; в `kernel/idt.c` векторы
    `>= 32` диспетчеризируются как IRQ `vector - 32`
  - [x] Настроить PIC/APIC: реализован 8259A PIC в
    `kernel/pic.{h,c}` (master `0x20/0x21`, база векторов
    `0x20`; slave `0xA0/0xA1`, база `0x28`; каскад на IRQ2;
    все IRQ после инициализации замаскированы;
    `pic_enable_irq()`/`pic_send_eoi()`); APIC не задействован
  - [x] Добавить timer interrupt: РІТ-канал 0 в режиме 3 на
    ~1000 Гц (`kernel/timer.{h,c}`); обработчик IRQ0 увеличивает
    `tick_count` и отправляет EOI
  - [x] Подключение и документация: `pic_init()`/`timer_init()`,
    `sti` и отладочный маркер `I` в debugcon в `kernel/kernel.c`
    после инициализации кучи и перед `keyboard_init()`;
    описание в `Documents/os/1.3.1-interrupts.md` и индексе
    `Documents/os/README.md`

### Тесты по пункту 1.3.1

- [x] **1.3.1.T1** Host-тест (tests/test_interrupts_host.py,
  `make test-interrupts-host`): наличие файлов и правил сборки,
  порты и ICW PIC, настройка PIT, IRQ-диспетчеризация,
  диспетчеризация векторов `>= 32` в IDT и вызовы
  `pic_init()`/`timer_init()`/`sti` в `kernel.c`
- [x] **1.3.1.T2** QEMU-тест (tests/test_interrupts_qemu.py,
  `make test-interrupts-qemu`): проверка исходной интеграции
  прерываний и сборка/запуск образа в QEMU; полная цепочка
  маркеров `GMAPKCYVHI` зависит от прохождения более ранних
  стадий загрузки ядра (`Y`/`V`/`H`)


- [x] **1.3.2** Обработка исключений

  - [x] **1.3.2.1** Каркас и диагностика (`kernel/exceptions.{h,c}`, host-тестируемое
    переносимое ядро без asm): имена векторов 0..31, дамп кадра
    64-битный кадр прерывания 23 qword (16 GP-регистров, RIP/CS/RFLAGS/RSP/SS)
    в klog на
    `KLOG_EMERG`, статистика по векторам и последнее исключение;
    `exc_dispatch()` — точка входа векторов 0..31 из `kernel/idt.c`
    (IRQ 32..47 по-прежнему в `kernel/irq.c`), возврат/resume — только
    для разрешимых неисправностей, иначе дамп и `exc_halt()`
  - [x] **1.3.2.2** Page fault handler (#PF, вектор 14): декодирование
    кода ошибки (present/write/user/reserved/instruction-fetch/PK/CET),
    разрешение CoW-записей из 1.2.2 (`vm_handle_page_fault()` → iret
    повторяет инструкцию, без EMERG-шума), фатальные пути с причиной
    (not-present / protection / reserved-bit / instruction-fetch) и
    классификация CR2 в guard-странице стека как stack-overflow
  - [x] **1.3.2.3** Divide by zero handler (#DE, вектор 0): отдельный
    фатальный путь с дампом регистров (инструкция не может выполниться
    повторно в ядре)
  - [x] **1.3.2.4** General protection fault handler (#GP, вектор 13):
    декодирование селекторного кода ошибки (селектор, индекс, TI/IDT/EXT);
    тот же разбор для #SS/#NP/#TS, отдельный путь для #DF, общий
    именованный фатальный путь для остальных векторов 0..31
  - [x] **1.3.2.5** Stack overflow detection: guard-страница под стеком
    (линкер выравнивает низ стека на страницу, `_stack_guard_start`;
    страница снимается с карты после включения paging), canary-слово
    по низу стека, проверки ESP (вне стека — в диспетчере исключений,
    критический запас 8 KiB — в каждом timer tick IRQ0) и #SS
  - [x] **1.3.2.6** Подключение и наблюдаемость: `exc_init()` после
    `klog_init()`, `exc_init_kernel_stack()` после vmem в
    `kernel/kernel.c` (метка `E` в debugcon после `V`, строка
    `[exc] stack ... guard=...(on/off)`), команды shell `exc`
    (статистика и стек) и `fault div0|gp|pf` (намеренные исключения
    для отладки/QEMU-теста); описание в
    `Documents/os/1.3.2-exceptions.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.3.2

- [x] **1.3.2.T1** Host-тест (tests/test_exceptions.c, `make test-exceptions`):
  имена векторов, декодирование #PF/#GP, границы стека/guard/canary,
  CoW-#PF resumed, фатальные #PF/#DE/#GP/#SS, ESP вне стека, NULL-кадр
- [x] **1.3.2.T2** QEMU-тест (tests/test_exceptions_qemu.py,
  `make test-exceptions-qemu`): маркеры `GMAPKCYVEHI` и `[exc] stack ...`
  при загрузке; shell `fault div0|gp|pf` в отдельных загрузках даёт
  дампы #DE/#GP/#PF-guard-page в debugcon

### 1.4 Планировщик задач (3 недели)

- [x] **1.4.1** Базовый планировщик

  - [x] **1.4.1.1** Реализовать структуру процесса (PCB)
  - [x] **1.4.1.2** Написать context switch
  - [x] **1.4.1.3** Реализовать preemptive scheduling
  - [x] **1.4.1.4** Добавить timer-based preemption
  - [x] **1.4.1.5** Интеграция и наблюдаемость: `sched_init()` до
    включения прерываний, сисколлы `SYS_GETPID`/`SYS_YIELD`, shell-команда
    `sched` и `./testmenu.elf schedtest`; описание в
    `Documents/os/1.4.1-scheduler.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.4.1

- [x] **1.4.1.T1** Host-тест (`tests/test_sched.c`, `make test-sched`):
  инициализация PCB, создание задач и начальные кадры, round-robin и
  таймерная преемпция, кооперативный yield, переиспользование
  завершённого слота/стека, исчерпание слотов
- [x] **1.4.1.T2** QEMU-тест (`tests/test_sched_qemu.py`,
  `make test-sched-qemu`): `sched`, `./testmenu.elf schedtest`, `preempts > 0`,
  два запуска worker’ов и отзывчивость shell после них


- [x] **1.4.2** Многоуровневые очереди (MLFQ)

  - [x] **1.4.2.1** Реализовать приоритеты (0–139) и 140 очередей READY
  - [x] **1.4.2.2** Написать queue management (`sched_ready_push/remove/pop_highest`, `sched_queue_depth`, `sched_highest_ready_priority`)
  - [x] **1.4.2.3** Добавить dynamic priority adjustment: demotion на 10 при исчерпании кванта, `sched_set_priority()`
  - [x] **1.4.2.4** Реализовать aging (8 тиков ожидания → повышение на 20, предотвращение starvation)
  - [x] **1.4.2.5** Интеграция и наблюдаемость: `sched` показывает `prio/base/wait/prom/dem/aging`, добавлена программа `./testmenu.elf mlfqtest`; описание в `Documents/os/1.4.2-mlfq.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.4.2

- [x] **1.4.2.T1** Host-тест (`tests/test_sched.c`, `make test-sched`):
  приоритетные очереди 0–139, выбор наивысшего приоритета, ограничение
  диапазона, `sched_set_priority()`/перемещение очереди, demotion при
  исчерпании кванта, отсутствие demotion у одиночной задачи, aging и
  гарантированное получение CPU низкоприоритетной задачей
- [x] **1.4.2.T2** QEMU-тест (`tests/test_sched_qemu.py`,
  `make test-sched-qemu`): начальный `sched` с `prio=120 base=120`,
  `./testmenu.elf schedtest` ×2, `./testmenu.elf mlfqtest` (`MLFQ TEST: PASS first=1 ...`, рост
  dem/prom/aging), отзывчивость shell


- [x] **1.4.3** SMP-поддержка

  - [x] **1.4.3.1** Инициализировать CPU/ per-CPU контексты: `kernel/smp.{h,c}` — обнаружение по ACPI MADT (RSDT/XSDT) с fallback CPUID/`boot_info->num_cpu`, `smp_cpu_t`, счётчики `present/online/hw`, `SMP_MAX_CPUS=8` (аппаратный SIPI/LAPIC bring-up AP не входит в итерацию, см. `1.4.3-smp.md`)
  - [x] **1.4.3.2** Per-CPU scheduling: в `kernel/sched.c` отдельные очереди MLFQ, текущая задача и статистика на CPU; `sched_tick_cpu()`/`sched_yield_cpu()` для логических CPU, путь BSP сохраняет `sched_switch_esp`
  - [x] **1.4.3.3** CPU affinity: `sched_set_affinity()`/`sched_get_affinity()`, `affinity_mask`/`migrate_pending`, немедленная миграция READY-задач и отложенная для RUNNING
  - [x] **1.4.3.4** Load balancing: `sched_balance()` (порог разницы load > 1, учёт affinity), периодический вызов каждые 16 тиков, счётчик `sched_balance_count()`
  - [x] **1.4.3.5** Интеграция и наблюдаемость: `smp_init()`/`sched_configure_cpus()`/`sched_init()` в `kernel/kernel.c`, default affinity CPU 0, shell-команда `smp` и `./testmenu.elf smptest`, поля `cpus`/`cpu`/`aff` в `sched`; описание в `Documents/os/1.4.3-smp.md` и индексе `Documents/os/README.md`

### Тесты по пункту 1.4.3

- [x] **1.4.3.T1** Host-тест топологии (`tests/test_smp.c`, `make test-smp`):
  ACPI MADT (enabled/disabled CPU, LAPIC override), BSP/дубликаты,
  счётчики present/online/hw, отказ на обрезанной таблице/неверной сигнатуре
- [x] **1.4.3.T2** Host-тест планировщика (`tests/test_sched.c`, `make test-sched`):
  per-CPU размещение и независимые tick/yield, отсутствие влияния на
  `sched_switch_esp`, `sched_set_affinity()`/миграция, `sched_balance()`
- [x] **1.4.3.T3** QEMU-тест (`tests/test_smp_qemu.py`, `make test-smp-qemu`):
  загрузка с `-smp 2`, `smp` (MADT, 2 CPU, hw=1), `./testmenu.elf smptest`
  (migrated и load balance), `sched`, `./testmenu.elf schedtest`


### 1.5 Процессы и потоки (2 недели)

- [x] **1.5.1** Управление процессами

  - [x] **1.5.1.1** Реализовать `fork()`: `kernel/process.{h,c}` — `proc_fork()` клонирует PCB/образ процесса (`pid`, `ppid`, `pgid`, имя, entry/arg, приоритет), потомок READY с новым `pid`
  - [x] **1.5.1.2** Написать `exec()`: `proc_exec()` заменяет имя/entry/arg READY-процесса без задачи, сохраняя `pid/ppid/pgid`, сбрасывает `exit_code`
  - [x] **1.5.1.3** Добавить `wait()` и `exit()`: `proc_exit()` → ZOMBIE + код возврата + переподчинение детей init; `proc_wait()` (any/pid/группа, неблокирующий) пожинает зомби; `proc_start()` запускает kernel-процесс задачей планировщика
  - [x] **1.5.1.4** Реализовать группы процессов: `proc_setpgid()`/`proc_getpgid()`/`proc_group_count()`, создание/вход в группу, запрет для не-потомков и зомби, `proc_wait()` с отрицательным `pgid`
  - [x] **1.5.1.5** Интеграция и наблюдаемость: `proc_init()` после `sched_init()`; syscall `SYS_GETPPID`/`SYS_GETPGID`/`SYS_SETPGID` и код выхода `SYS_EXIT` (crt0 передаёт статус); shell `proc` и `./testmenu.elf proctest`; описание в `Documents/os/1.5.1-processes.md` и индексе `Documents/os/README.md`
  - [x] **1.5.1.6** Изоляция запуска ELF и user-space fork/exec: `vm_user_space_create()`/`vm_user_ensure_page()` (собственный PDE index 1, shared kernel PDE), per-task `vm_space`/`page_dir` и переключение CR3 в `idt_asm.S`, `elf_load_into_space()`, `proc_spawn_elf()`, user `fork/exec/wait` (`SYS_FORK=50`, `SYS_EXEC=51`, `SYS_WAIT=52`), `user_resume_ctx`, `libdelta` wrappers, `programs/userfork` и `programs/execchild`; ограничение: ring 0 без привилегированной изоляции, user fork — eager copy

### Тесты по пункту 1.5.1

- [x] **1.5.1.T1** Host-тест (`tests/test_process.c`, `make test-process`):
  init, fork и переполнение таблицы, exec, exit/zombie, wait
  (any/pid/группа), переподчинение детей, группы процессов, task binding,
  `proc_exit_current`/`last_exit`
- [x] **1.5.1.T2** QEMU-тест (`tests/test_process_qemu.py`, `make test-process-qemu`):
  `proc` до/после, два прогона `./testmenu.elf proctest`, очистка таблицы и `./testmenu.elf schedtest`
- [x] **1.5.1.T3** `tests/test_syscall_qemu.py`: проверка `getpid`,
  `getpid >= 2`, `getppid`, `getpgid`, `setpgid` из пользовательского ELF
- [x] **1.5.1.T4** QEMU-тест (`tests/test_userfork_qemu.py`, `make test-userfork-qemu`):
  `./userfork.elf` — изоляция глобалов после `fork`, `wait`/код возврата,
  `exec("/programs/debug/execchild.elf")`, очистка таблицы процессов и
  `./testmenu.elf schedtest` после возврата в shell


- [x] **1.5.2** Потоки (threads)

  - [x] **1.5.2.1** Реализовать kernel threads: `kernel/thread.{h,c}` — таблица `thread_t` (до 32), `kthread_create/join/exit/self`, trampoline и привязка к задачам планировщика
  - [x] **1.5.2.2** Написать user threads (pthreads-совместимые): `proc_user_thread_create()`, отдельные стеки в PDE index 1, `__delta_thread_start`, `programs/common/pthread.h`, `pthread_create/join/detach/self/equal/exit`, syscall `SYS_THREAD_*`
  - [x] **1.5.2.3** Добавить thread-local storage (TLS): per-thread слоты `THREAD_TLS_SLOTS=16`, `SYS_TLS_GET/SET`, `delta_tls_get/set`, `pthread_key_create/getspecific/setspecific`, kernel `kthread_tls_get/set`
  - [x] **1.5.2.4** Реализовать synchronization primitives (mutex, semaphore): `thread_mutex_*`/`thread_sem_*`, kernel-handles и syscall `SYS_MUTEX_*`/`SYS_SEM_*`, обёртки `pthread_mutex_*`/`sem_*`, `./testmenu.elf kthreadtest`

### Тесты по пункту 1.5.2

- [x] **1.5.2.T1** Host-тест (`tests/test_threads.c`, `make test-threads`): таблица потоков, kernel thread create/join, TLS, mutex/semaphore и handle-API
- [x] **1.5.2.T2** QEMU-тест (`tests/test_threads_qemu.py`, `make test-threads-qemu`): `./testmenu.elf kthreadtest`, `./threads.elf` (pthreads/TLS/mutex/semaphore), очистка процессов и `./testmenu.elf schedtest`
- [x] **1.5.2.5** Документация: `Documents/os/1.5.2-threads.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`

### 1.6 IPC (Inter-Process Communication) (2 недели)

- [x] **1.6.1** Базовые механизмы

  - [x] Реализовать pipes: `kernel/ipc.c` — до 16 pipes с буфером 512 байт и блокирующим yield; syscall `SYS_PIPE=82` и интеграция fd в `syscall.c`
  - [x] Написать signals: таблица по pid, pending-маска, `SYS_SIGNAL=83`/`SYS_KILL=84`, синхронная доставка обработчика на возврате syscall
  - [x] Добавить shared memory: сегменты до 16 страниц, `SYS_SHM_CREATE/ATTACH/DETACH/DESTROY=85..88`, маппинг PDE1 через `proc_user_map_shared()` и `VM_PAGE_NO_REF`, отложенное освобождение
  - [x] Реализовать message queues: до 16 очередей по 8 сообщений (64 байта), фильтр по типу, `SYS_MQ_CREATE/SEND/RECV/DESTROY=89..92`
  - [x] Интеграция и наблюдаемость: `ipc_init()` в `kernel/kernel.c`, `ipc_process_exit()` при reap процесса, `libdelta` API, программа `programs/iptest/iptest.elf`

### Тесты по пункту 1.6.1

- [x] **1.6.1.T1** Host-тест (`tests/test_ipc.c`, `make test-ipc`): pipes/EOF, signals set/send/take/cleanup, shared memory (key lookup, attach, отложенное удаление), message queues (типы, лимиты, очистка владельца)
- [x] **1.6.1.T2** QEMU-тест (`tests/test_ipc_qemu.py`, `make test-ipc-qemu`): `./iptest.elf` — pipe, signals self/child, shared memory между процессами, message queues, очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.6.1.T3** Документация: `Documents/os/1.6.1-ipc.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`


- [x] **1.6.2** DeltaIPC

  - [x] Разработать бинарный протокол: `programs/common/deltaipc.{h,c}` — 16-байтовый заголовок `DIPC` (version/type/flags/serial/name/body_len), inline-кадры до 48 байт и SHM-дескриптор для больших тел
  - [x] Написать сериализацию/десериализацию: `dip_writer_t`/`dip_reader_t` (u8/u16/u32/i32/bool/str/bytes) с проверкой границ, строки и байты с 16-битной длиной
  - [x] Реализовать D-Bus адаптер: `dip_dbus_message_t` (CALL/RETURN/SIGNAL/ERROR, path/interface/member/destination/serial/args), `dip_dbus_encode/decode`, реестр well-known имён `dip_name_table_t`
  - [x] Добавить тесты IPC: host `tests/test_deltaipc.c`, QEMU `tests/test_deltaipc_qemu.py` и программа `programs/deltaipctest/deltaipctest.elf`
  - [x] Транспорт: `dip_send`/`dip_recv` поверх message queues и shared memory 1.6.1 без новых syscall; inline и SHM-маршрутизация, очистка SHM при ошибках приёма

### Тесты по пункту 1.6.2

- [x] **1.6.2.T1** Host-тест (`tests/test_deltaipc.c`, `make test-deltaipc`): сериализация/десериализация, заголовок и inline/SHM-упаковка, D-Bus encode/decode всех типов и реестр имён
- [x] **1.6.2.T2** QEMU-тест (`tests/test_deltaipc_qemu.py`, `make test-deltaipc-qemu`): `./deltaipctest.elf` — MQ inline, MQ+SHM, D-Bus, межпроцессный fork-сценарий, очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.6.2.T3** Документация: `Documents/os/1.6.2-deltaipc.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`

### 1.7 Файловая система (4 недели)

- [x] **1.7.1** VFS (Virtual File System)

  - [x] Реализовать VFS layer: `drivers/filesystem/vfs.{h,c}` — таблица точек монтирования (`VFS_MAX_MOUNTS=16`), `vfs_ops_t` (`stat`/`list`), root-бэкенд `deltafs` поверх `fs.c`, `vfs_init/mount/unmount/stat/list_dir/get_type`
  - [x] Написать типизированную модель объектов: `object_type_t` (`UNKNOWN/FILE/DIRECTORY/VOLUME/DEVICE/BLOCKDEV/SOCKET/PIPE`), флаги `VFS_OBJ_FLAG_*`, права `VFS_PERM_*`, алиасы `OBJ_*`
  - [x] Добавить object\_info\_t структуру: POD-структура 104 байта (`type/flags/size/permissions/uid/gid/created/modified/accessed/reserved/name[64]`), `vfs_object_info_init()`; драйверный слой `fs_stat_detailed()`/`fs_volume_stat()`
  - [x] Реализовать delta\_stat(), delta\_get\_type(): syscall `SYS_DELTA_STAT=98`/`SYS_DELTA_GET_TYPE=99`, обёртки `delta_stat`/`delta_stat_into`/`delta_get_type`/`delta_is_*`; `vfs_init()` в `kernel/kernel.c`; программа `programs/vfstest/`

### Тесты по пункту 1.7.1

- [x] **1.7.1.T1** Host-тест (`tests/vfs_host_test.c`, `tests/run_vfs_test.sh`, `make test-vfs`): FAT16/FAT32 — `vfs_stat` файла/каталога, права/флаги/время/`reserved`, `vfs_get_type`, `vfs_list_dir`, том `0:`, ошибки томов, фиктивные `/dev` (`DEVICE/BLOCKDEV/PIPE/SOCKET`), монтирование/размонтирование и переполнение таблицы
- [x] **1.7.1.T2** QEMU-тест (`tests/test_vfs_qemu.py`, `make test-vfs-qemu`): `./vfstest.elf` — `delta_stat`/`delta_get_type`/`delta_is_*` для файлов, каталогов, томов и отсутствующих путей, очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.7.1.T3** Документация: `Documents/os/1.7.1-vfs.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`


- [x] **1.7.2** DeltaFS

  - [x] Разработать структуру суперблока: `drivers/filesystem/deltafs.{h,c}` — блок 4096 байт, superblock `DFS1` с CRC32 и геометрией (bitmap/inode/journal/data), inode 128 байт, раскладка образа до 2048 блоков
  - [x] Реализовать inode table: 32 inode на блок (до 64), inode 1 — корневой каталог, поиск свободного inode, каталоги с записями 32 байта (имя/ino/type), `deltafs_get_inode/create/lookup/lookup_path/readdir/read/write`
  - [x] Написать block allocation (CoW): bitmap свободных блоков, `DFS_FLAG_COW`, перезапись через новый блок с копированием и отложенным освобождением старого, overwrite-режим при выключенном CoW
  - [x] Добавить journaling: redo-журнал с header-блоком `DFSJRNL1` и 15 кольцевыми слотами записей `DFSREC01` с CRC32, транзакции `PREPARE/DEFER/FULL`, replay при mount, checkpoint и `deltafs_sync()`
  - [x] VFS-адаптер `drivers/filesystem/deltafs_vfs.{h,c}` (`deltafs_vfs_ops`, `stat`/`list` через `object_info_t`)

### Тесты по пункту 1.7.2

- [x] **1.7.2.T1** Host-тест (`tests/deltafs_host_test.c`, `tests/run_deltafs_test.sh`, `make test-deltafs`): superblock/probe/повреждения, inode table и каталоги, чтение/запись 32 KiB, разреженные блоки, CoW on/off, bitmap, журнал PREPARE/DEFER/FULL/replay/sync, VFS-адаптер (98 checks)
- [x] **1.7.2.T2** QEMU-тест (`tests/test_deltafs_qemu.py`, `make test-deltafs-qemu`): `/programs/debug/deltafstest.elf` проверяет superblock, inode table, CoW и journal replay в 32-битном freestanding окружении; очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.7.2.T3** Документация: `Documents/os/1.7.2-deltafs.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`


- [x] **1.7.3** Операции c файлами

  - [x] Реализовать delta\_file\_open/read/write/close() — `delta_file_open` (флаги `O_RDONLY/WRONLY/RDWR/CREAT/TRUNC/EXCL/ENCRYPT`, разбор пути, таблица открытых файлов), `delta_file_read/write/close/seek/tell` в `drivers/filesystem/deltafs.c`
  - [x] Написать delta\_file\_create/delete/truncate() — создание через `DFS_O_CREAT`, `delta_file_delete` (отложенное освобождение при открытом файле), `delta_file_truncate` (освобождение блоков, зануление хвоста, разреженное расширение)
  - [x] Добавить поддержку ACL и xattr — ACL в inode (`acl`@64, `deltafs_acl_set/get/check`), xattr-блок на файл (`xattr_block`@66, `deltafs_xattr_set/get/remove/list`)
  - [x] Реализовать шифрование (AES-256-XTS) — `drivers/filesystem/deltafs_crypt.{h,c}` (AES-256 + XTS IEEE 1619), `DFS_DFLAG_ENCRYPTED`, ключ 64 байта в RAM, шифрование блоков данных

### Тесты по пункту 1.7.3

- [x] **1.7.3.T1** Host-тест (`tests/deltafs_host_test.c`, `tests/run_deltafs_test.sh`, `make test-deltafs`): open/create/read/write/seek/tell/close, права доступа, truncate вниз/вверх/0, delete закрытого и открытого файла, ACL owner/group/other/mask и fallback, xattr set/get/list/replace/remove/освобождение блока, AES-256 KAT, шифрованный roundtrip, отсутствие открытого текста в образе, NOKEY без ключа, неверный ключ, remount (189 checks)
- [x] **1.7.3.T2** QEMU-тест (`tests/test_deltafs_qemu.py`, `make test-deltafs-qemu`): `/programs/debug/deltafstest.elf` дополнительно проверяет файловые операции, ACL, xattr и AES-256-XTS; очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.7.3.T3** Документация: `Documents/os/1.7.3-files.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`


- [x] **1.7.4** Операции с директориями

  - [x] Реализовать delta\_dir\_create/delete() — `delta_dir_create` (обёртка над `deltafs_create`, проверка имени), `delta_dir_delete` (только пустой каталог, `DFS_ERR_NOTEMPTY`), `delta_dir_is_empty`
  - [x] Написать delta\_dir\_list() — `delta_dir_list` с `delta_dirent_t` (ino/type/name), `deltafs_resolve_path` (абсолютные/относительные пути, `.`/`..`), cwd в `deltafs_t` (`delta_dir_cwd`/`delta_dir_cwd_path`)
  - [x] Добавить delta\_dir\_change() (cd) — смена cwd с проверкой каталога, поддержкой относительных путей и `.`/`..`, ошибки не меняют cwd
  - [x] Реализовать рекурсивные операции — `delta_dir_create_recursive` (mkdir -p), `delta_dir_delete_recursive` (rm -r с учётом `open_slots`/`DFS_DFLAG_DELETED` и ремонтом cwd), `delta_dir_walk` (итеративный обход с лимитом глубины)

### Тесты по пункту 1.7.4

- [x] **1.7.4.T1** Host-тест (`tests/deltafs_host_test.c`, `tests/run_deltafs_test.sh`, `make test-deltafs`): создание/дубликаты/некорректные имена, list/empty, удаление только пустого, cwd и `cd` (`.`/`..`/относительные), `resolve_path`, рекурсивное создание, `walk` и остановка, рекурсивное удаление с открытым файлом, относительное удаление, ремонт cwd и remount (279 checks)
- [x] **1.7.4.T2** QEMU-тест (`tests/test_deltafs_qemu.py`, `make test-deltafs-qemu`): `/programs/debug/deltafstest.elf` дополнительно проверяет каталоги, cwd, рекурсивные создание/удаление и обход (`DELTAFS TEST: PASS ... dir=1`), очистку `proc` и `./testmenu.elf schedtest`
- [x] **1.7.4.T3** Документация: `Documents/os/1.7.4-dirs.md`, индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`


- [x] **1.7.5** Устройства

  - [x] Read-only CD/DVD: ISO9660/Joliet поверх ATAPI (drivers/filesystem/iso9660.c)
    - [x] АТАРІ-детект и пакетные чтения (READ CAPACITY, READ(10)) в drivers/storage/ata.c; регистрация srN в блочном слое без DOS-буквы
    - [x] Пробирование FSK_ISO9660 (CD001), mount/list/stat/read в fs.c; запись и mkfs запрещены
    - [x] Тесты: make test-iso9660 (host), make test-cdrom (QEMU); документация Documents/os/1.7.5-iso9660.md
  - [x] Реализовать delta\_device\_open/read/write/ioctl() — `drivers/filesystem/devfs.{h,c}`: VFS `/disks` и `/dev`, статические дескрипторы, `syscalls 100–104`, обёртки `libdelta`, программа `programs/devtest/`
  - [x] Написать delta\_blockdev\_open/read/write() — `delta_blockdev_open/read/write/flush/close` (позиционные 512-байтные блоки, 64-битный offset, read-only ATAPI), `syscalls 105–109`
  - [x] Добавить blockdev\_info\_t — `drivers/filesystem/block.h` (`total_blocks/block_size/free_blocks/model/serial`), `delta_blockdev_info_into`/`delta_blockdev_info`, `SYS_DELTA_BLOCKDEV_INFO=110`
  - [x] Реализовать точки монтирования (/disks/) — VFS-бэкенды `/disks` (`OBJ_TYPE_BLOCKDEV`, имена `block_name()`, алиас `slotN`) и `/dev` (`null`/`zero`, `OBJ_TYPE_DEVICE`), `devfs_init()` после `vfs_init()`
  - [x] Самодостаточный загрузочный ISO — `tools/make_iso.py`: Joliet SVD `%/E` и `/programs/*.elf` (все `ALL_PROGRAM_ELFS`), запуск shell и программ/чтение файлов с CD

### Тесты по пункту 1.7.5

- [x] **1.7.5.T1** Host-тест (`tests/devfs_host_test.c`, `tests/run_devfs_test.sh`, `make test-devfs`): `/disks`, `/dev`, `blockdev_info_t`, device/blockdev API, read-only ATAPI, границы и 64-bit offset, ioctl, исчерпание 16 слотов (101 checks)
- [x] **1.7.5.T2** QEMU-тест (`tests/test_devfs_qemu.py`, `make test-devfs-qemu`): `/programs/debug/devtest.elf` проверяет `/disks` (sda/sr1), `/dev`, `blockdev_info_t` и device/blockdev API; `test-iso` проверяет Joliet, `/programs` и запуск `./deltafstest.elf` с CD как без HDD, так и с пустым HDD (primary master HDD, secondary master CD); очистка `proc` и `./testmenu.elf schedtest`
- [x] **1.7.5.T3** Документация: `Documents/os/1.7.5-devices.md` (и `1.7.5-iso9660.md`), индекс `Documents/os/README.md`, `Documents/PROGRAMS.md` и `README.md`

### 1.8 Системные вызовы (1 неделя)

- [x] **1.8.1** POSIX-совместимые вызовы

  - [x] Реализовать open(), close(), read(), write()
  - [x] Написать fork(), exec(), wait(), exit()
  - [x] Добавить mmap(), munmap()
  - [x] Реализовать ioctl()
  - [x] Тесты (`test-posix-qemu`, регрессия) и документация (`Documents/os/1.8.1-posix.md`)


- [x] **1.8.2** DeltaOS-специфичные вызовы

  - [x] Написать delta_spawn(), delta_yield()
  - [x] Реализовать delta_ipc_send()
  - [x] Добавить delta_create_file/directory/device/blockdev()
  - [x] Написать delta_driver_load/unload()
  - [x] Тесты (`test-deltatest-qemu`, host `test-devfs`/`test-ipc`) и документация (`Documents/os/1.8.2-deltaos.md`)

- [x] **Отладочные программы и BSOD**

  - [x] Перенести все тестовые ELF в `/programs/debug/*` (HDD, ESP, ISO)
  - [x] Исправить файловые проверки на read-only CD (`programs/common/testfs.h`, `test-iso` с `posixtest`)
  - [x] Добавить информативный BSOD (`kernel/bsod.{h,c}`, `SYS_BSOD=127`) и debug-программу `programs/bsod` (`/programs/debug/bsod.elf`)
  - [x] Тест `test-bsod-qemu`, обновление `test-*_qemu.py` и документация (`Documents/os/bsod-debug.md`)
  - [x] Ctrl+Alt+Del на BSOD и АСРІ-кнопка питания/SCI (PWRBTN_EN, IRQ9, каскад PIC, DSDT `_S5`, ACPI reset reg)

---

## Фаза 2: HAL и драйверы (2 месяца)

### 2.1 HAL (Hardware Abstraction Layer) (3 недели)

- [x] **2.1.1** Базовый HAL

  - [x] Разработать HAL API (`kernel/hal.h`, `kernel/hal.c`)
  - [x] Реализовать `hal_device_open/close()` и `hal_device_open_flags()`
  - [x] Написать `hal_device_ioctl()` (+ `hal_device_read/write()`)
  - [x] Добавить device registration (`hal_register_device()`/`hal_unregister_device()`)

### Тесты по пункту 2.1.1

- [x] **2.1.1.T1** Host-тест HAL (`tests/hal_host_test.c`, `make test-hal`):
  реестр, встроенные `/dev/null` и `/dev/zero`, devfs-мост и fallback,
  open/read/write/ioctl/close, ограничения таблиц, кастомный драйвер
- [x] **2.1.1.T2** Boot-проверка в QEMU: этап `devfs` в `boot_selftest_run()`
  проверяет HAL, `test_status_text_qemu.py` и `test_devfs_qemu.py` проходят


- [x] **2.1.2** User-space драйверы

  - [x] Реализовать driver loading mechanism (`kernel/usrdrv.{h,c}`,
    `proc_spawn_elf_driver()`, syscalls 130–133)
  - [x] Написать driver isolation (sandbox): allowlist syscall и учёт
    `sandbox_denials` в `kernel/syscall.c`/`kernel/usrdrv.c`
  - [x] Добавить crash recovery: `proc_exit` → `usrdrv_on_process_exit()`,
    `usrdrv_poll()`, перезапуск до `max_restarts` и состояние `FAILED`
  - [x] Реализовать driver versioning: `major.minor[.patch]`, проверка ABI,
    запрет отката/обновления запущенного драйвера

### Тесты по пункту 2.1.2

- [x] **2.1.2.T1** QEMU-тест `tests/test_usrdrv_qemu.py`
  (`make test-usrdrv-qemu`): регистрация/версии, load/unload демо-драйвера
  `programs/udrv`, sandbox-отказы, crash recovery с `max_restarts=2`,
  очистка процессов (`proc` → `count=1 current=1`) и `schedtest`
- [x] **2.1.2.T2** Документация `Documents/os/2.1.2-usrdrv.md` и обновление
  README/списка тестов

### 2.2 Linux Driver Compatibility Layer (3 недели)

- [x] **2.2.1** Транслятор API (Linux Driver Compatibility Layer)

  - [x] Разработать kernel API → HAL API конвертер: `linuxk_open/close/
    read/write/ioctl` над `hal_device_*` и адаптер
    `linuxk_file_operations_t` → `hal_device_ops_t` (`linuxk_register_device`)
  - [x] Реализовать module loading в user-space: `lcompat_load_module()`
    через `usrdrv_register/load/unload/info`, ELF-модули `programs/lxdrv`,
    syscalls 134–137 и `delta_lxmod_*`
  - [x] Написать dependency resolution: DFS-порядок загрузки, отказ при
    отсутствующей зависимости/цикле, проверка импортов до запуска ELF,
    отказ выгрузки используемой зависимости
  - [x] Добавить symbol table management: встроенные экспорты `linuxk_*`,
    экспорты/импорты модулей, владение и очистка при выгрузке/остановке

### Тесты по пункту 2.2.1

- [x] **2.2.1.T1** Host-тест `tests/lcompat_host_test.c`
  (`make test-lcompat`): транслятор Linux API → HAL, адаптер ops,
  таблица символов, зависимости/циклы/импорты, загрузка/выгрузка/poll
  (87 checks)
- [x] **2.2.1.T2** QEMU-тест `tests/test_lxcompat_qemu.py`
  (`make test-lxcompat-qemu`): `/programs/lxmodtest.elf` загружает
  `lxbase → lxmid → lxtop` через `/programs/lxdrv.elf`, проверяет
  порядок, импорты, отказы выгрузки, перезагрузку, `proc` и `schedtest`;
  документация `Documents/os/2.2.1-linux-compat.md`


- [x] **2.2.2** Поддержка типов драйверов

  - [x] Адаптировать DRM/KMS драйверы: `linuxk_drm_*`, режимы,
    `mode_set`/`page_flip`/`dpms`, реестр и info (`kernel/lcompat_types.{h,c}`)
  - [x] Настроить ALSA драйверы: `linuxk_alsa_*`, РСМ-параметры
    `S16_LE`/rate/channels/period/buffer, read/write/trigger и
    встроенный `sndnull`
  - [x] Реализовать input драйверы: `linuxk_input_*`, очередь событий
    `EV_KEY/EV_REL/EV_ABS`, `set_led`, open/close/info
  - [x] Добавить network драйверы: `linuxk_netdev_*`, MAC/MTU, TX/RX,
    статистика и встроенный loopback `lo`; тип модуля `driver_type`

### Тесты по пункту 2.2.2

- [x] **2.2.2.T1** Host-тест `tests/lcompat_types_host_test.c`
  (`make test-lcompat-types`): input, DRM/KMS, ALSA PCM и netdev,
  включая встроенные `sndnull`/`lo` (107 checks)
- [x] **2.2.2.T2** QEMU-тест `tests/test_lxtypes_qemu.py`
  (`make test-lxtypes-qemu`, `programs/lxtypetest/`): модули
  `tinput/tdrm/talsa/tnet`, проверка `driver_type`, загрузка/выгрузка,
  `proc` и `schedtest`; документация `Documents/os/2.2.2-driver-types.md`

### 2.3 Директория /drivers/ (2 недели)

- [x] **2.3.1** Структура директории

  - [x] Создать /drivers/input/
  - [x] Создать /drivers/block/
  - [x] Создать /drivers/net/
  - [x] Создать /drivers/gpu/
  - [x] Создать /drivers/audio/
  - [x] Создать /drivers/usb/ (UHCI + HID boot-клавиатура)

### Тесты по пункту 2.3.1

- [x] **2.3.1.T1** Host-тест `tests/test_driver_dirs.py`
  (`make test-driver-dirs`): проверка канонических каталогов
  `drivers/{input,block,net,gpu,audio,usb,virt}`, README-описаний, сохранности
  существующих драйверов и legacy-путей `drivers/storage`/`drivers/video`
  (60 checks); документация `Documents/os/2.3.1-driver-dirs.md`

### Внешние пакеты драйверов `/system/drivers/` (расширение 2.3.1/2.3.2)

- [x] **2.3.1.E1** Формат пакета `/system/drivers/<name>/`:
  `driver_manifest.json` (fallback `manifest.json`), ELF64 `<name>.drv`, необязательные `*.conf` и
  вспомогательные файлы; строгий парсер `kernel/driverpkg_parse.{h,c}`
- [x] **2.3.1.E2** Сборка пакетов: `drivers/<class>/<name>/` и
  `tests/drivers/<name>/` → `*.drv` через Makefile, копирование
  манифеста/`*.conf`/доп. файлов; укладка в FAT32/ESP
  `/system/drivers/<name>/` (`tools/install_drivers.sh`)
- [x] **2.3.1.E3** Загрузчик `kernel/driverpkg.{h,c}`: скан и сортировка
  `/system/drivers/`, проверка манифеста/имени/файлов, регистрация в
  `lcompat`, загрузка через `usrdrv`; ошибка пакета → BSOD `0xC0`
- [x] **2.3.1.E4** Критические драйверы (`usrdrv_set_critical`):
  sandbox-нарушение → BSOD `0xC1`, аварийное завершение → BSOD `0xC2`;
  встроенный shell работает при пустом `/system/drivers/`, команда shell
  `drivers` показывает загруженные пакеты
- [x] **2.3.1.E5** Тесты: host-тест парсера `tests/driverpkg_parse_test.c`
  (`make test-driver-pkg`, 27 checks), тестовые пакеты
  `tests/drivers/{okdrv,badcall,crashdrv}`, QEMU-тест
  `tests/test_driverpkg_qemu.py` (`make test-driverpkg-qemu`, 7 сценариев);
  документация `Documents/os/2.3.2-driver-packages.md`

- [x] **2.3.2** Формат драйверов

  - [x] Разработать driver\_manifest.json (канонический манифест пакета,
    формат `format=1`, fallback `manifest.json`; строгий парсер
    `kernel/driverpkg_parse.{h,c}`)
  - [x] Реализовать driver\_entry.c шаблон (`drivers/common/driver_entry.{h,c}`:
    стандартный `delta_main()`, init/exit, ожидание `USRDRV_MSG_UNLOAD`)
  - [x] Написать DELTA\_DRIVER\_REGISTER макрос (`driver_entry.h`;
    регистрация имени/версии/типа и init/exit колбэков)
  - [x] Добавить документацию формата (`Documents/os/2.3.2-driver-packages.md`)

### Тесты по пункту 2.3.2

- [x] **2.3.2.T1** Host-тест `tests/driverpkg_parse_test.c`
  (`make test-driver-pkg`, 27 checks): строгий разбор `driver_manifest.json`
- [x] **2.3.2.T2** Host-тест `tests/driver_entry_test.c`
  (`make test-driver-entry`, 13 checks): `driver_entry.c`, init/exit,
  ожидание `USRDRV_MSG_UNLOAD`, макрос `DELTA_DRIVER_REGISTER`
- [x] **2.3.2.T3** QEMU-тест `tests/test_driverpkg_qemu.py`
  (`make test-driverpkg-qemu`, 7 сценариев): пакеты `okdrv`/`badcall`/`crashdrv`
  собраны с `driver_manifest.json` и SDK `driver_entry.c`; проверка
  загрузки, `drivers`, legacy `manifest.json`, BSOD `0xC0`/`0xC1`/`0xC2`

### Внешние драйверы QEMU: видео и аудио

- [x] **2.3.3** Внешние драйверы QEMU (видео и аудио)

  - [x] Добавить драйверные syscall `SYS_DRV_PCI_FIND/READ/WRITE`,
    `SYS_DRV_IO_READ/WRITE`, `SYS_DRV_MMIO_MAP`, `SYS_DRV_DMA_ALLOC`,
    `SYS_DRV_FB_GET/SET` (только `driver_id > 0`), обёртки `delta_drv_*`
  - [x] Портировать QEMU std VGA / Bochs VBE как внешний пакет
    `drivers/gpu/qemu-vga/` (1024x768x32, framebuffer ММІО-проверка,
    `SYS_DRV_FB_SET`, UEFI GOP fallback)
  - [x] Портировать QEMU AC'97 / Intel 82801AA как внешний пакет
    `drivers/audio/qemu-ac97/` (PCI bus master, PCM Out на `NABM+0x10`,
    48 кГц stereo S16 DMA, тестовый тон)
  - [x] Исправить `driver_entry.c` (`delta_yield` в ожидании unload) и
    гонку регистрации pid/state в `usrdrv_load`/`usrdrv_poll`
  - [x] Обновить `tests/test_driverpkg_qemu.py` под системные драйверы и
    добавить `tests/test_video_audio_qemu.py` (проверка WAV и кадра)
  - [x] Документация `Documents/os/2.3.3-qemu-drivers.md`

### Тесты по пункту 2.3.3

- [x] **2.3.3.T1** QEMU-тест `tests/test_video_audio_qemu.py`
  (`make test-video-audio-qemu`): `qemu-vga` (маркеры, `drivers`,
  скриншот 1024x768) и `qemu-ac97` (WAV с ненулевыми РСМ-данными), плюс
  сценарий без AC'97
- [x] **2.3.3.T2** Регрессии: `make test-driver-pkg` (27 checks),
  `make test-driver-entry` (13 checks), `make test-driver-dirs`
  (60 checks), `make test-driverpkg-qemu` (7 сценариев),
  `make test-status-qemu`, `make test-shell-qemu`

### Внешние драйверы VirtualBox (VMMDev и VBoxVideo)

- [x] **2.3.4** Внешние драйверы Oracle VirtualBox

  - [x] Портировать VMMDev / VBoxGuest (`80EE:CAFE`) как внешний пакет
    `drivers/virt/vboxguest/`: BAR0 I/O, BAR1 MMIO `vmmdev_memory`
    (`version=1`, `size>31`), `VMMDEVREQ_GET_HOST_VERSION`
  - [x] Портировать VBoxVideo (`80EE:BEEF`) как внешний пакет
    `drivers/gpu/vboxvideo/`: BAR0 framebuffer, VBE 1024x768x32,
    `SYS_DRV_FB_SET`
  - [x] Условная инициализация: при отсутствии РСІ-устройства драйверы
    сообщают `device not present` и завершают init успешно
  - [x] Добавить `tests/test_vbox_drivers.py` (`make test-vbox-drivers`):
    QEMU-сценарий отсутствия и реальная VirtualBox VM с `vboxvga`
  - [x] Обновить `tests/test_video_audio_qemu.py`, `tests/test_driverpkg_qemu.py`
    и `tests/test_driver_dirs.py` под новые системные драйверы
  - [x] Документация `Documents/os/2.3.4-vbox-drivers.md`

### Внешние аудиодрайверы ВМ и универсальный Intel HDA

- [x] **2.3.5** Внешние аудиодрайверы (ВМ и ноутбуки/матплаты)

  - [x] Добавить `SYS_DRV_PCI_FIND_CLASS` (147), разрешить в sandbox,
    обёртка `delta_drv_pci_find_class`
  - [x] Портировать универсальный Intel HDA (`drivers/audio/intel-hda/`):
    поиск по классу `0403`, CORB/RIRB, обход codec-виджетов DAC→mixer/
    selector→pin, D0/amp/EAPD/pin control, BDL DMA 48 кГц stereo S16
  - [x] Портировать Ensoniq ES1370/ES1371/ES1373 (`drivers/audio/es1371/`):
    DAC1 44.1 кГц stereo S16, ES1370 WTSRSEL и ES1371 SRC+AC97
  - [x] Портировать Sound Blaster 16 (`drivers/audio/sb16/`): ISA `0x220`,
    DSP reset/version, 8-bit mono 22.05 кГц через auto-init DMA 8237 ch1
  - [x] Условная инициализация: `device not present` при отсутствии
    устройств; ошибки probe не блокируют загрузку
  - [x] Поднять лимиты загрузки драйверов: `SCHED_MAX_TASKS=32`,
    `PROC_MAX=32`, `USRDRV_MAX=16`, `DRIVERPKG_MAX=16`,
    `LCOMPAT_MODULE_MAX=16`
  - [x] Добавить `tests/test_audio_drivers_qemu.py` (`make test-audio-drivers`)
    и обновить QEMU-регрессии под 7 системных драйверов (позже + `drm-kms` = 8)
  - [x] Документация `Documents/os/2.3.5-audio-drivers.md`

### 2.4 Управление драйверами (2 недели)

- [x] **2.4.1** Утилита delta-driver (`/system/bin/delta-driver.elf`)

  - [x] Реализовать load команду
  - [x] Написать unload команду
  - [x] Добавить list команду
  - [x] Реализовать info команду
  - [x] Написать enable/disable команды


- [x] **2.4.2** Автозагрузка

  - [x] Создать /etc/drivers.conf
  - [x] Реализовать auto-load при старте
  - [x] Добавить dependency ordering
  - [x] Написать hot-plug поддержку

---

## Фаза 3: Сеть (1 месяц)

### 3.1 Сетевой стек (3 недели)

- [ ] **3.1.1** Базовый стек

  - [ ] Реализовать network buffer management
  - [ ] Написать packet routing
  - [ ] Добавить network interfaces
  - [ ] Реализовать loopback interface


- [ ] **3.1.2** Протоколы

  - [ ] Реализовать ARP
  - [ ] Написать IPv4 stack
  - [ ] Добавить IPv6 stack
  - [ ] Реализовать ICMP


- [ ] **3.1.3** TCP/UDP

  - [ ] Реализовать UDP (простой)
  - [ ] Написать TCP state machine
  - [ ] Добавить congestion cοntrol
  - [ ] Реализовать zero-copy optimization

### 3.2 Wi-Fi поддержка (2 недели)

- [ ] **3.2.1** Драйверы

  - [ ] Адаптировать nl80211 интерфейс
  - [ ] Реализовать user-space Wi-Fi драйверы
  - [ ] Добавить scanning и association
  - [ ] Написать roaming support


- [ ] **3.2.2** Безопасность

  - [ ] Реализовать wpa\_supplicant-аналог
  - [ ] Написать WΡΑ2 поддержку
  - [ ] Добавить WPA3 поддержку
  - [ ] Реализовать 802.1X

### 3.3 Сетевые службы (1 неделя)

- [ ] **3.3.1** DHCP

  - [ ] Реализовать DHCP client
  - [ ] Написать lease management
  - [ ] Добавить auto-renewal


- [ ] **3.3.2** DNS

  - [ ] Реализовать DNS resolver
  - [ ] Написать caching
  - [ ] Добавить /etc/hosts поддержку


- [ ] **3.3.3** Firewall

  - [ ] Реализовать iptables-совместимый синтаксис
  - [ ] Написать packet filtering
  - [ ] Добавить NAT поддержку

---

## Фаза 4: Графика (2 месяца)

### 4.1 Compositor (4 недели)

- [x] **4.1.1** DRM/KMS драйвер

  - [x] Реализовать direct GPU ассеѕѕ
  - [x] Написать mode setting
  - [x] Добавить page flipping
  - [x] Реализовать buffer management
  - [x] Вынести DRM/KMS во внешний пакет `/system/drivers/drm-kms/`
        (`drivers/gpu/drm-kms/`, IPC-RPC `kernel/drm_rpc.h`,
        `make test-drm-qemu`)


- [x] **4.1.2** Рендеринг

  - [x] Реализовать window compositing
  - [x] Написать alpha blending
  - [x] Добавить scaling
  - [x] Реализовать GPU shaders для анимаций


- [x] **4.1.3** Управление окнами

  - [x] Реализовать window stacking
  - [x] Написать z-order management
  - [x] Добавить windοw decoratiοns
  - [x] Реализовать fullscreen mοde

### 4.2 Wayland Protocol Layer (3 недели)

- [x] **4.2.1** Базовые протоколы

  - [x] Реализовать wl\_display, wl\_registry
  - [x] Написать wl\_surface, wl\_buffer
  - [x] Добавить wl\_seat (input devices)
  - [x] Реализовать xdg\_shell


- [x] **4.2.2** Расширения

  - [x] Добавить wl\_shm (shared memory)
  - [x] Реализовать wl\_drm (GPU buffers)
  - [x] Написать xdg-decoration
  - [x] Добавить gtk-shell (для GNOME)

### 4.3 Input (1 неделя)

- [x] **4.3.1** Устройства ввода

  - [x] Реализовать evdev поддержку: `kernel/input.{h,c}` — evdev-события
        `struct sys_input_event` (SYN/KEY/REL/ABS), устройства
        `/dev/input/event0..2` (клавиатура PS/2+USB, мышь PS/2, виртуальный
        touch), виртуальные устройства (до 6 слотов), syscalls 177–182,
        VFS `/dev/input` в `devfs.c`, обёртки `delta_input_*`;
        `tests/test_input_evdev_qemu.py`
  - [x] Написать keybοard handling: `keyboard_poll_key()`, перевод в evdev
        keycode (`input_keycode_from_delta`), события модификаторов
        (Shift/Ctrl/Alt/CapsLock), press/release+SYN, devfs-чтение
  - [x] Добавить mouse/pointer support: `event1`, `REL_X/REL_Y/REL_WHEEL`,
        кнопки `BTN_LEFT/RIGHT/MIDDLE`
  - [x] Реализовать touch events: виртуальный `event2` с инъекцией
        `ABS_X/ABS_Y/BTN_TOUCH/SYN`, suite `evdevtest`


- [x] **4.3.2** Обработка ввода

  - [x] Реализовать key mapping: `programs/common/dinput.{h,c}` — раскладки
        EN/RU (ЙЦУКЕН), Shift/Caps, символы/цифры, переключение Ctrl+Shift,
        `ctrl_out`; host-тест `make test-dinput`
  - [x] Написать input event routing: `dinput_router_t` — raw key, text после
        keymap/IME, pointer/touch с координатами, layout-событие
  - [x] Добавить multi-seat support: до 4 seat-ov, назначение устройств
        (`dinput_router_assign`), независимые раскладки/IME/focus-клиент,
        виртуальный seat1 в `evdevtest`
  - [x] Реализовать input method (IME): простой dead-key compose
        (`` ` ``, `'`, `^`, `"`, `~`) и UTF-8-кодер
  - [x] Вынести композитора и связанные части в `/system/services/compositor/`:
        `compositor.elf` (`programs/compositor/main.c`), `compositor.dsys`
        (JSON-манифест, парсер `dsys_parse`), `compositor.drv`
        (`drivers/system/services/compositor/`, user-space драйвер через usrdrv);
        укладка на диск/ISO/ESP (`tools/install_compositor.sh`,
        `tools/make_iso.py --compositor-dir`); host-тест `make test-dsys` и
        QEMU-тест `make test-input-evdev-qemu`; документация
        `Documents/os/4.3.1-input-devices.md`,
        `4.3.2-input-processing.md`, `4.3-compositor.md`

### 4.4 Интеграция GTK4 (2 недели)

- [ ] **4.4.1** GΤK4 адаптация

  - [ ] Настроить GTK4 для Wayland
  - [ ] Реализовать theme engine
  - [ ] Добавить CSS стили
  - [ ] Написать Fluent тему


- [ ] **4.4.2** Тестирование

  - [ ] Проверить базовые GTK4 приложения
  - [ ] Протестировать рендеринг
  - [ ] Добавить производительность тесты
  - [ ] Исправить баги

---

## Фаза 5: Userland (2 месяца)

### 5.1 Custom GNOME Shell (4 недели)

- [ ] **5.1.1** Window Manager

  - [ ] Реализовать минимальный WM
  - [ ] Написать window management logic
  - [ ] Добавить keybindings
  - [ ] Реализовать workspace support


- [ ] **5.1.2** Panel

  - [ ] Создать верхнюю панель
  - [ ] Добавить часы и дату
  - [ ] Реализовать system status indicators
  - [ ] Написать application menu


- [ ] **5.1.3** Интеграция

  - [ ] Отключить лишние GΝΟΜΕ демоны
  - [ ] Настроить Mutter replacement
  - [ ] Добавить session management
  - [ ] Реализовать lοgin screen (GDM-аналог)

### 5.2 Приложения (4 недели)

- [ ] **5.2.1** Helium Browser

  - [ ] Интегрировать WebKitGTK
  - [ ] Реализовать минималистичный UI
  - [ ] Добавить встроенный ad-blocker
  - [ ] Написать WebExtensions поддержку


- [ ] **5.2.2** Nautilus (Files)

  - [ ] Адаптировать под DeltaFS
  - [ ] Реализовать snapshots UΙ
  - [ ] Добавить encryption UI
  - [ ] Написать search integration


- [ ] **5.2.3** GΝOME Τext Editor

  - [ ] Минимизировать функционал
  - [ ] Добавить syntax highlighting (50+ языков)
  - [ ] Реализовать Fluent темы
  - [ ] Написать auto-save


- [ ] **5.2.4** GΝOME Calculator

  - [ ] Реализовать Basic/Advanced/Programming режимы
  - [ ] Добавить историю вычислений
  - [ ] Написать конвертер валют/единиц
  - [ ] Интегрировать c системой

### 5.3 Installer (2 недели)

- [ ] **5.3.1** Graphical Installer

  - [ ] Создать GΤK4-based installer
  - [ ] Реализовать disk partitioning
  - [ ] Добавить encryption setup (LUKS)
  - [ ] Написать user creation wizard


- [ ] **5.3.2** Установка

  - [ ] Реализовать file copying
  - [ ] Написать bootloader installation
  - [ ] Добавить post-install configuration
  - [ ] Реализовать first-boot setup

---

## Фаза 6: Дополнительные системы (3 месяца)

### 6.1 Пакетный менеджер (4 недели)

- [ ] **6.1.1** Формат пакетов

  - [ ] Разработать .dpkg формат
  - [ ] Реализовать manifest.json
  - [ ] Написать signature verification (Ed25519)
  - [ ] Добавить zstd сжатие


- [ ] **6.1.2** Утилита delta-pkg

  - [ ] Реализовать install/remove команды
  - [ ] Написать update команду
  - [ ] Добавить search/info/list команды
  - [ ] Реализовать dependency resolution


- [ ] **6.1.3** Репозитории

  - [ ] Создать repo.deltaos.org
  - [ ] Написать package signing infrastructure
  - [ ] Добавить mirror support
  - [ ] Реализовать package metadata database

### 6.2 Система обновлений (3 недели)

- [ ] **6.2.1** Атомарные обновления

  - [ ] Реализовать atomic update mechanism
  - [ ] Написать rollback support
  - [ ] Добавить snapshot creation
  - [ ] Реализовать update verification


- [ ] **6.2.2** Delta-обновления

  - [ ] Разработать rsync-like алгоритм
  - [ ] Написать diff generation
  - [ ] Добавить patch application
  - [ ] Оптимизировать трафик


- [ ] **6.2.3** Утилита delta-update

  - [ ] Реализовать check/apply команды
  - [ ] Написать rollback команду
  - [ ] Добавить list команду
  - [ ] Реализовать scheduled updates

### 6.3 Power Management (3 недели)

- [x] **6.3.1** ACPI

  - [x] Реализовать ΑCΡΙ event handling
  - [x] Написать power button handler
  - [x] Добавить lid switch support
  - [x] Реализовать battery monitoring


- [ ] **6.3.2** CPU Scaling

  - [ ] Реализовать frequency governors
  - [ ] Написать profile switching
  - [ ] Добавить thermal throttling
  - [ ] Оптимизировать power consumption


- [ ] **6.3.3** Sleep/Hibernate

  - [ ] Реализовать suspend tο RΑΜ
  - [ ] Написать hibernate tο disk
  - [ ] Добавить hybrid sleep
  - [ ] Реализовать wake-up handlers

### 6.4 Логирование (2 недели)

- [ ] **6.4.1** Система логов

  - [ ] Реализовать ЈSON-based logging
  - [ ] Написать log levels (DEBUG, INFO, WARN, ERROR, CRITICAL)
  - [ ] Добавить structured logging
  - [ ] Реализовать context information


- [ ] **6.4.2** Управление логами

  - [ ] Реализовать log rotation (100 MB, 10 файлов)
  - [ ] Написать archivation (gzip)
  - [ ] Добавить auto-cleanup (старше 30 дней)
  - [ ] Оптимизировать производительность


- [ ] **6.4.3** Утилита delta-log

  - [ ] Реализовать view команду
  - [ ] Добавить фильтрацию (`--level`, `--module`)
  - [ ] Реализовать команду `export`
  - [ ] Написать команду `cleanup`

### 6.5 Конфигурация системы (2 недели)

- [ ] **6.5.1** Форматы и иерархия конфигураций

  - [ ] Интегрировать парсер TOML (и поддержку YAML)
  - [ ] Создать структуру `/etc/delta/` (`system.toml`, `network.toml`, `security.toml`, `drivers.toml`)
  - [ ] Создать структуру `~/.config/delta/` (`user.toml`, `desktop.toml`, `apps.toml`)
  - [ ] Добавить валидацию схем и значений по умолчанию


- [ ] **6.5.2** Утилита delta-config

  - [ ] Реализовать команды `get` и `set`
  - [ ] Написать команды `list` и `reset`
  - [ ] Добавить `import` и `export` конфигураций

### 6.6 Безопасность и аутентификация (2 недели)

- [ ] **6.6.1** Модель доступа и изоляция

  - [ ] Реализовать DAC (UNIX-права) и Capabilities (`CAP_NET_BIND`, `CAP_SYS_ADMIN` и др.)
  - [ ] Разработать и внедрить МАС-политики (аналог SELinux)
  - [ ] Настроить seccomp-аналог для фильтрации системных вызовов
  - [ ] Реализовать изоляцию через namespaces (PID, network, mount, user) и chroot


- [ ] **6.6.2** Аутентификация и роли

  - [ ] Реализовать РАМ-совместимый модуль `delta_pam`
  - [ ] Добавить поддержку паролей (Argon2id), SSN-ключей и FIDO2/WebAuthn
  - [ ] Настроить систему ролей (`root`, `admin`, `user`, `guest`, `service`)

### 6.7 Backup и восстановление (2 недели)

- [ ] **6.7.1** Локальный и удалённый backup

  - [ ] Настроить автоматические ежедневные снапшоты DeltaFS (до 10 штук)
  - [ ] Реализовать инкрементальный backup со сжатием Zstd и шифрованием AES-256
  - [ ] Добавить поддержку удалённых хранилищ (SSH, S3-compatible) и ротацию


- [ ] **6.7.2** Утилита delta-backup

  - [ ] Реализовать `snapshot create/list/restore`
  - [ ] Написать `create` и `restore` с указанием источника/назначения

### 6.8 Уведомления, мониторинг, криптография и время (2 недели)

- [ ] **6.8.1** Система уведомлений

  - [ ] Реализовать Notification Daemon (D-Bus, freedesktop.org) в стиле Fluent
  - [ ] Добавить поддержку уровней приоритета и историю (последние 100, очистка через 7 дней)


- [ ] **6.8.2** Мониторинг и диагностика

  - [ ] Разработать CLI-утилиты: `delta-top`, `delta-df`, `delta-netstat`, `delta-hwinfo`, `delta-uptime`, `delta-temp`
  - [ ] Создать графический монитор Delta Monitor (CPU, RAM, Disk, Network, Temperature, история за час)


- [ ] **6.8.3** Криптография и управление временем

  - [ ] Реализовать библиотеку `delta-crypto` (OpenSSL-совместимый API) и encrypted keyring
  - [ ] Настроить проверку подписей UEFI Secure Boot
  - [ ] Реализовать NTP-клиент, IANA tz database, синхронизацию RTC и утилиты `delta-time` / `delta-timezone`

### 6.9 SDK, контейнеры и миграция (опционально, 2 недели)

- [ ] **6.9.1** SDK для разработчиков

  - [ ] Подготовить документацию (MDBook \+ Doxygen)
  - [ ] Реализовать шаблоны `delta-dev new-app/new-driver/new-lib`
  - [ ] Адаптировать отладчики (GDB, perf-аналог, Valgrind-аналог, `delta-strace`)


- [ ] **6.9.2** Контейнеризация и миграция

  - [ ] Реализовать `delta-container`, `delta-sandbox` и интеграцию QEMU/KVM (`delta-vm`)
  - [ ] Разработать инструмент `delta-migrate` (импорт из Windows/Linux, конвертация INI/JSON → TOML)
  - [ ] Настроить dual-boot детекцию ОС (GRUB2-совместимый режим)

---

## Фаза 7: Персонализация (2 месяца)

### 7.1 Темы и иконки (3 недели)

- [ ] **7.1.1** GTK4 темы и шрифты

  - [ ] Разработать CSS-темы Fluent (Light, Dark, High Contrast)
  - [ ] Интегрировать шрифты Inter и JetBrains Mono (9pt–14pt)
  - [ ] Подготовить набор минималистичных 4К-обоев (PNG, JPG, WebP)


- [ ] **7.1.2** Иконки и курсоры

  - [ ] Создать набор масштабируемых SVG-иконок со скруглёнными углами (16×16 — 256×256)
  - [ ] Разработать анимированные Fluent-курсоры (XCursor \+ Wayland, 24px/32px/48px)

### 7.2 Локализация (i18n) (2 недели)

- [ ] **7.2.1** Инфраструктура gettext

  - [ ] Настроить поддержку PO/MO файлов (UTF-8) и плюральных форм
  - [ ] Реализовать полную поддержку RTL для арабского языка и иврита


- [ ] **7.2.2** Языковые пакеты и утилита delta-lang

  - [ ] Подготовить переводы для основных (EN, RU, DE, FR, ES) и дополнительных (ZH, JA, KO, AR) языков
  - [ ] Реализовать установку пакетов `lang-*` и команды `delta-lang set/list`

### 7.3 Accessibility (3 недели)

- [ ] **7.3.1** Screen Reader и навигация

  - [ ] Разработать Delta Speak с поддержкой AT-SPI2
  - [ ] Реализовать полную клавиатурную навигацию и видимые focus indicators


- [ ] **7.3.2** Контрастность и увеличение

  - [ ] Добавить High Contrast режимы (Black on White, White on Black, Yellow on Black) с переключением по `Super+H`
  - [ ] Реализовать экранную лупу Magnifier (до 16x, `Super++` / `Super+-`)

---

## Фаза 8: Тестирование (1 месяц)

### 8.1 Unit и Integration тесты (2 недели)

- [ ] **8.1.1** Unit-тестирование

  - [ ] Разработать фреймворк `delta-test`
  - [ ] Покрыть тестами ядро, драйверы и системные библиотеки
  - [ ] Настроить автоматический запуск при каждом коммите


- [ ] **8.1.2** Integration-тестирование

  - [ ] Написать сценарии в QEMU (загрузка, установка пакетов, работа приложений)
  - [ ] Настроить CI/CD-пайплайн для автоматического прогона

### 8.2 Performance Benchmarks (1 неделя)

- [ ] **8.2.1** Сбор метрик и отчёты
  - [ ] Измерить boot time, app launch, file I/O и network throughput
  - [ ] Настроить сравнение с предыдущими версиями и автогенерацию отчётов

### 8.3 Security Audit и Bug Fixing (1 неделя)

- [ ] **8.3.1** Security Fuzzing и аудит
  - [ ] Настроить еженедельный фаззинг (AFL, libFuzzer) для системных вызовов, парсеров и сетевых протоколов
  - [ ] Провести итоговый security audit и исправить найденные уязвимости и баги перед релизом
