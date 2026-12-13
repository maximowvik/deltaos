# DeltaOS — документация по коду

Документация по фактической реализации (не по дизайн-документам):
каждый файл — подпункту TODO и описывает конкретные файлы кода,
контракты между загрузчиком и ядром и отладочные метки.

## Пункт 1.1.2 «Реализовать загрузчик»

- [UEFI bootloader](1.1.2-uefi-bootloader.md) — `boot/efi/main.c`,
  `efi.h`, `pm32.S`; загрузка `KERNEL.BIN` из ESP, GOP, ExitBootServices.
- [Legacy BIOS bootloader](1.1.2-legacy-bootloader.md) — MBR→VBR→FAT32
  и El Torito ISO; VBE (`boot/vbe.asm`) и E820/RSDP (`boot/biosinfo.asm`).
- [Переход в защищённый режим](1.1.2-protected-mode.md) — `mov_to_pm`
  на BIOS-пути и `uefi_enter_pm32` на UEFI-пути; контракт `entry.asm`.
- [GDT](1.1.2-gdt.md) — `boot/gdt.asm`, селекторы `0x08/0x10`.
- [IDT](1.1.2-idt.md) — временная `boot/idt.asm` и полная
  `kernel/idt.c`/`idt_asm.S`, вектор `0x80`.

## Пункт 1.1.4 «Ранний вывод и журнал сообщений»

- [Early printk / klog](1.1.4-printk.md) — `kernel/printk.{h,c}`:
  форматирование без libc, вывод в debugcon до VGA, кольцевой журнал
  4 КиБ (shell `dmesg`), уровни `KLOG_*`; `panic()` и обработчик
  исключений IDT — через printk.

## Пункт 1.2.1 «Физическая память»

- [Physical memory allocator](1.2.1-physmem.md) — `kernel/physmem.c`;
  нормализованная карта памяти от загрузчиков (`memmap_*` в `boot_info`,
  таблица по `MEMMAP_ADDR` 0x6000), bitmap-аллокатор страниц от 1 MiB,
  метка `Y` в debugcon при успешной инициализации.

## Пункт 1.2.2 «Виртуальная память»

- [Virtual memory / paging / CoW](1.2.2-vmem.md) — `kernel/vmem.c`;
  двухуровневые таблицы 4 KiB без железа (хост-тестируемо), полная
  identity-карта 4 GiB + CR3/CR0.PG|WP в ядре, refcount'ы кадров, метка `V` в debugcon
  после `Y` (`v` — paging недоступен), обработчик #PF разрешает только
  CoW-записи, команда shell `vmem`.

## Пункт 1.2.3 «Куча ядра»

- [Kernel heap / slab allocator](1.2.3-heap.md) — `kernel/heap.c`;
  slab-классы 16–1024 байт по одной странице, крупные аллокации
  страницами, `kmalloc/kzalloc/krealloc/kfree`, memory pools
  (`kmem_cache_*`), статистика и команда shell `heap`, метка `H` в
  debugcon после `V`.

## Пользовательские программы

- [PROGRAMS.md](../PROGRAMS.md) — руководство разработчика программ:
  контракт ELF-загрузки (`kernel/elf.c`, точка входа `delta_main`),
  системные вызовы `int 0x80` (`kernel/syscall.h`), библиотека
  `programs/common/libdelta.*` и унифицированная сборка каталогов
  `programs/<имя>/` верхним Makefile (включая готовые ELF без исходников).

## Общий контракт boot_info

Загрузчик любого пути оставляет `boot_info_t` (`boot/bootinfo.h`)
по физическому `0x5000`; валидность — проверка `magic == 0x53724572`.
Графика: `fb.addr==0` или невалидный magic → текстовый режим 80×25.
Ядро (`kernel/kernel.c`) включает framebuffer при `bpp` 8 (VBE) или
32 (UEFI GOP); `fb_format` читается только для 32 bpp.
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
ядро работает без него. Далее `H` — куча ядра (slab-аллокатор) готова
(проба kmalloc/pool), `h` — недоступна. Ошибка загрузчика — метка `!`.

## Тесты загрузки

| Цель Makefile | Файл теста | Что проверяет |
|---|---|---|
| `make test-boot` | `tests/test_boot_fat32_qemu.py` | FAT32: фрагментированные файлы, многокластерный корень |
| `make test-iso` | `tests/test_iso_qemu.py` | ISO/El Torito грузится с CD до shell |
| `make test-legacy` | `tests/test_legacy_qemu.py` | порядок маркеров `GMAPKC` на HDD- и ISO-путях (E820+RSDP) |
| `make test-uefi` | `tests/test_uefi_qemu.py` | маркеры `UFGXPKC` + скриндамп GOP-консоли |
| `make test-status` | `tests/test_status_qemu.py` | статус-бар/RTC и shell в QEMU |
| `make test-printk` | `tests/printk_test.c` | host: форматтер printk, уровни, кольцо klog |
| `make test-printk-qemu` | `tests/test_printk_qemu.py` | printk-баннер и boot_info в debugcon после `K`/`C` |
| `make test-physmem` | `tests/test_physmem.c` | host: bitmap-аллокатор (alloc/free, дыры карты, исчерпание) |
| `make test-physmem-qemu` | `tests/test_physmem_qemu.py` | маркеры `GMAPKCY` на HDD- и ISO-путях |
| `make test-vmem` | `tests/test_vmem.c` | host: таблицы страниц, map/unmap, CoW/fork, откаты при NOMEM |
| `make test-vmem-qemu` | `tests/test_vmem_qemu.py` | маркеры `GMAPKCYV` и строка `[vmem] paging on` на HDD- и ISO-путях |
| `make test-heap` | `tests/test_heap.c` | host: классы, переиспользование объектов, крупные аллокации, krealloc, пулы, статистика |
| `make test-heap-qemu` | `tests/test_heap_qemu.py` | маркеры `GMAPKCYVH` и строка `[heap] slab allocator on` на HDD- и ISO-путях |

Все тесты — только stdlib Python; `QEMU`/`QEMU_X64` и `TIMEOUT_SCALE`
берутся из окружения, сборка идёт во временный `BUILD_DIR`.
