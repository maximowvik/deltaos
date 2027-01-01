# Обязательная регрессионная матрица DeltaOS (TEST-003)

**Регрессионная матрица** — это таблица, которая связывает важные требования
к системе с конкретными проверками: что именно запустить и по какому
признаку считать, что всё работает. Она нужна, чтобы после изменений в коде
не забыть проверить критичные подсистемы (загрузку, память, файлы, ввод) и
чтобы любой разработчик мог повторить проверку одинаково.

Документ фиксирует обязательную регрессионную матрицу из
`Documents/fix_problem/DeltaOS_Fixes_and_TODO.md` (пункт TEST-003):
какой пункт каким тестом/целью Makefile проверяется, какую команду
запускать, что считается доказательством прохождения и что осталось
ручной проверкой на реальном оборудовании. `TEST-003` — идентификатор
задачи в плане исправлений.

Общая инфраструктура запуска и полная матрица всех test-целей описаны в
`Documents/TESTING.md` (`tests/test_matrix.py`, `tests/run_tests.py`).
Две матрицы не должны противоречить друг другу: здесь перечислены
обязательные пункты приёмки и ручной чек-лист для физического компьютера,
а в `TESTING.md` — все автоматические тесты Makefile.

Краткая расшифровка сокращений в таблице: **Host** — тест выполняется на
обычном компьютере (без эмулятора), **QEMU** — в эмуляторе DeltaOS,
**UEFI/BIOS** — режимы загрузки, **CoW** — копирование страницы при записи,
**PTE** — запись таблицы страниц, **NX** — запрет исполнения страницы,
**SMP** — многопроцессорная работа, **W^X** — страница не может быть
одновременно записываемой и исполняемой.

## Матрица

| Пункт TEST-003 | Тест / цель Makefile | Команда | Что подтверждает | Тип | Статус на 2026-12-30 |
|:---------------|:---------------------|:--------|:-----------------|:----|:---------------------|
| Boot: QEMU BIOS | `test-boot` (`tests/test_boot_fat32_qemu.py`), boot smoke `tests/ci_boot_smoke.py --hdd` | `make test-boot`; `python3 tests/ci_boot_smoke.py --hdd distr/simple_disk.img` | MBR/exFAT VBR, загрузка BIOS-HDD до `DeltaOS Shell v1.0`, ошибки без `BOOT.BIN`/`KERNEL.BIN`; boot smoke — маркер `BOOT SELF-TEST: PASS` | QEMU | Покрыт; boot smoke HDD — `PASS` |
| Boot: QEMU UEFI, если поддерживается | `test-uefi` (`tests/test_uefi_qemu.py`) | `make test-uefi` | OVMF → `BOOTX64.EFI` → `KERNEL.BIN`, маркеры `UFGXPKC`, GOP-консоль и shell prompt; нужны OVMF и `clang`/`lld-link`/`parted`/`mkfs.fat`/`mcopy` | QEMU/UEFI | Цель покрывает пункт (зависимости на машине присутствуют) |
| Boot: ISO на реальном оборудовании | `test-iso` + `ci_boot_smoke.py --iso` (QEMU), ручной чек-лист ниже | `make iso`; `make test-iso`; запись ISO на USB/CD и загрузка на железе | ISO9660/El Torito, `/programs`, загрузка ISO в QEMU; на реальном оборудовании — см. чек-лист ниже | QEMU + manual | **Не выполнено для реального железа** (нет физического оборудования); чекбокс в TODO оставлен `[ ]` |
| Memory: alloc/free и границы физической памяти | `test-physmem` (`tests/test_physmem.c`), `test-physmem-qemu` (`tests/test_physmem_qemu.py`) | `make test-physmem test-physmem-qemu` | alloc/free, holes/reserved, исчерпание, double/bogus free, clamp bitmap; QEMU-маркеры `GMAPKCY` | host + QEMU | `test-physmem` — `PASS` |
| VM: user/kernel mapping и права страниц | `test-vmem` (`tests/test_vmem.c`), `test-page-protection-qemu`, `test-vmem-qemu` | `make test-vmem test-page-protection-qemu test-vmem-qemu` | map/unmap, canonical/64-бит диапазоны, права user/RO/NX, ring3 `#PF` на RO/NX, paging-маркеры `GMAPKCYV` | host + QEMU | `test-vmem` — `PASS` |
| VM: CoW и fork | `test-vmem` (`test_cow_fork_and_faults`), `test-process` (`tests/test_process.c`) | `make test-vmem test-process` | CoW после `vm_space_fork`, page fault resolve, rollback/overflow refcount, fork/exec/wait/exit | host | `PASS` |
| ELF: корректные и повреждённые образы | `test-elf` (`tests/test_elf.c`, `tests/test_elf_load.c`) | `make test-elf` | Валидный ELF64; битые заголовки/сегменты, overlap, alignment, W^X, entry вне executable segment, переполнения; загрузка, права, fault-injection очистка, NX fallback, сохранность старого адресного пространства | host | `PASS` |
| Syscalls: корректные и некорректные user pointers | `test-syscall` (`tests/test_syscall_safe_copy.c`), `test-syscall-qemu` (`tests/test_syscall_abi_qemu.py`) | `make test-syscall test-syscall-qemu` | copy через границу страниц, unmapped/RO/COW, некорректные/переполняющиеся длины, лимит и частичное копирование, pipe, файловые read/write; ring3 SYSCALL/SYSRETQ ABI и ошибки аргументов/указателей без падения ядра | host + QEMU | `test-syscall` — `PASS` (включая новые FS-тесты) |
| FS: чтение/запись с границами страниц | `test-syscall` (`test_fs_read_write_page_boundary`), `test-fs`/`test-vfs`/`test-devfs`/`test-fs-qemu` | `make test-syscall test-fs test-vfs test-fs-qemu` | `sys_fd_open/read/write/close`: чтение и запись через границу двух страниц, отклонение unmapped/read-only приёмника, отсутствие сдвига/сохранения при ошибке; пути/VFS и FS-команды в QEMU | host + QEMU | `test-syscall` — `PASS` |
| Interrupts: timer, keyboard и page fault | `test-exceptions`, `test-page-protection-qemu`, `test-keyinput`, `test-shell-qemu`, `test-sched`/`test-smp-qemu` | `make test-exceptions test-keyinput test-sched`; QEMU-цели по матрице | `#PF/#DE/#GP`, стек/guard/NMI/#DF; ring3 `#PF` RO/NX; маппинг клавиш; ввод в QEMU shell; таймер/LAPIC timer | host + QEMU | `test-exceptions` — `PASS`; QEMU-цели в матрице |
| SMP: после AP startup — 1/2/N CPU | `test-smp-qemu` (`tests/test_smp_qemu.py`), `test-smp`, `test-percpu`, `test-sched` | `make test-smp-qemu` (или `SMP_QEMU_IMAGE=... SMP_QEMU_SKIP_PARTIAL=1 make test-smp-qemu`); host-цели | 1 CPU BSP-only; 2 CPU (включая x2APIC); 4 CPU (AP1..AP3 online); IPI/TLB/LAPIC timer/IOAPIC, migration/live-migration, heap stress; опционально частичный отказ AP | QEMU + host | QEMU `smp1`, `smp2`, `smp2-x2apic`, `smp4` — `PASS` |

## Команды запуска

```sh
# Матрица и её проверка
python3 tests/run_tests.py --check
make test-matrix-check
make static-check

# Обязательные host-проверки (с логами и exit code)
python3 tests/run_tests.py --type unit --type host --strict

# Точечные host-цели матрицы
make test-elf test-vmem test-process test-physmem test-exceptions \
     test-syscall test-fs test-vfs test-devfs test-smp test-percpu test-sched

# QEMU-проверки
make test-boot test-iso test-uefi test-physmem-qemu test-vmem-qemu \
     test-page-protection-qemu test-syscall-qemu test-smp-qemu
python3 tests/ci_boot_smoke.py --hdd distr/simple_disk.img \
    --iso distr/deltaos.iso --log-dir distr/test-logs/ci-boot-smoke
```

Наличие цели без запуска не считается доказательством: для раннера
сохраняются `distr/test-logs/<run-id>/<target>.log` и `summary.json`/`summary.md`,
для boot smoke — `distr/test-logs/ci-boot-smoke/*.serial.log`, `*.debug.log`,
`*.qemu.log`.

## Ручная проверка ISO на реальном оборудовании

Автоматически в этой среде не выполняется (нужно физическое железо).

1. Собрать образ: `make iso`; убедиться, что `distr/deltaos.iso` непустой.
2. Проверить структуру и загрузку в QEMU: `make test-iso` или
   `python3 tests/ci_boot_smoke.py --iso distr/deltaos.iso`.
3. Записать ISO на USB-накопитель или CD/DVD (например, для USB:
   `dd if=distr/deltaos.iso of=/dev/sdX bs=4M conv=fsync status=progress`,
   где `/dev/sdX` — именно целевой накопитель; данные на нём будут
   перезаписаны) или использовать образ в VirtualBox/VMware/другом
   гипервизоре с пробросом CD.
4. Загрузить целевую машину с этого носителя в BIOS (и, если доступно,
   в UEFI) режиме; зафиксировать модель машины/прошивку.
5. Ожидаемый результат: проходит boot-самотест, в VGA/COM1 появляется
   `BOOT SELF-TEST: PASS`, затем shell/графическая оболочка; нет паники,
   triple fault и самопроизвольной перезагрузки.
6. Сохранить serial/VGA-лог и результат проверки в отчёте; после
   успешного прогона на реальном оборудовании отметить пункт в TODO как
   `[x]`.
