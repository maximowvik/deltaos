# `/programs/debug`, тестовые программы и BSOD

## Раскладка отладочных программ

Верхний `Makefile` делит собранные ELF на приложения и тесты:

- **приложения** (`APP_PROGRAM_ELFS`) остаются в `/programs/*.elf`:
  `cfdisk.elf`, `hello.elf`, `mc.elf`, `nano.elf`, `shell.elf`;
- **тестовые/отладочные** (`TEST_PROGRAM_NAMES`) раскладываются в
  `/programs/debug/*.elf` на FAT32-диске, ESP и ISO:
  `deltafstest`, `deltaipctest`, `deltatest`, `devtest`, `execchild`,
  `inputtest`, `iptest`, `msgchild`, `posixtest`, `syscalltest`, `threads`,
  `userfork`, `vfstest`, `bsod`.

Исходники остаются в `programs/<имя>/`; меняется только место на образах.
`tools/make_iso.py` поддерживает `--debug-program` и создаёт вложенный
каталог `/programs/debug` в PVD и Joliet. Тесты запускают отладочные
программы как `cd /programs/debug && ./<имя>.elf`.

## Тестирование на read-only носителе

CD/DVD (`sr0:`) доступен только для чтения. Раньше `posixtest`,
`syscalltest` и `deltatest` пытались создавать временные файлы относительно
текущего каталога `/programs`, из-за чего падали при запуске с ISO.
Теперь в `programs/common/testfs.h` есть:

- `testfs_find_writable(prefix, cap)` — перебирает физические диски
  (`block_present`, `block_kind != ATAPI`, `block_name`/`block_part_name`) и
  через `delta_stat_into("<том>:")` выбирает том без `VFS_OBJ_FLAG_READONLY`
  и с `VFS_PERM_WRITE`; возвращает префикс вида `sda:/`;
- `testfs_join(dst, cap, prefix, name)` — склеивает путь;
- `testfs_try_volume()` — проверяет конкретный том.

Если writable-тома нет, `posixtest`, `syscalltest` и `deltatest` печатают
`NOTE: read-only media: ... checks skipped` и пропускают файловые проверки,
но по-прежнему проверяют `mmap`, `ioctl`, `fork/execv`, устройства и IPC.
`vfstest` использует `/KERNEL.BIN` и первый доступный том, поэтому работает
и с HDD, и с CD. `kernel/process.c` перед `spawn`/`exec` тихо проверяет
существование файла (`fs_stat_path`), чтобы отсутствие ELF не печатало
лишнюю ошибку загрузчика.

`tests/test_iso_qemu.py` проверяет структуру ISO (`/programs` и
`/programs/debug`) и запускает `deltafstest.elf` и `posixtest.elf` с CD
в двух конфигурациях: только CD и CD + пустой HDD.

## Синий экран смерти (BSOD)

Реализация: `kernel/bsod.{h,c}`.

- `bsod_fatal(code, detail, frame, cr2)` очищает экран и рисует отчёт через
  `vga_put_cell` (работает в VGA text и framebuffer): заголовок
  `DeltaOS ... | Kernel ...`, дату/время RTC, `DeltaOS :(`, STOP CODE,
  имя и описание ошибки, при наличии — регистры (`EIP/CS/EFLAGS/EAX/EBX/
  ECX/EDX/ESI/EDI/EBP/ESP/CR2`), pid/CPU/версию, подсказку о перезагрузке.
- Отчёт дублируется в COM1 строками:
  `DELTAOS_BSOD: code=0x%08X name=%s`, `STOP CODE: ...`,
  `WHAT FAILED: ...`, `DETAIL: ...`.
- После отрисовки CPU остаётся в цикле опроса (с `cli`), а не в
  безусловном `hlt`: это позволяет выйти из BSOD без сброса питания:
  * **Ctrl+Alt+Del** — PS/2-скан-коды set 1 и set 2 (`Ctrl`, `Alt`,
    `Delete` в том числе extended `E0 53`/`E0 71`). Выводится маркер
    `DELTAOS_BSOD: Ctrl+Alt+Del reboot`, затем `acpi_reboot()` (FADT reset
    register, порт `0xCF9`, KBC reset) и triple-fault fallback;
  * **ACPI power button** — опрос `PM1a_EVT`/`PM1b_EVT` (PWRBTN_STS);
    выводится `DELTAOS_BSOD: power button -> poweroff` и выполняется S5
    `acpi_poweroff()`.

## ACPI, SCI и сигналы виртуальной машины

- `acpi_init()` вызывается в `kernel/main` до `sti` (а не только из
  `shell_boot()`): разбирает FADT (`PM1a_CNT/PM1a_EVT`, `PM1b_*`, `SCI_INT`,
  reset register), DSDT `_S5` для SLP_TYP и включает `PWRBTN_EN` в
  `PM1a_EN`/`PM1b_EN` с очисткой старых статусов. Без `PWRBTN_EN`
  гипервизор (QEMU/VirtualBox) не поднимает SCI, и «отправить сигнал
  выключения» остаётся без эффекта.
- `acpi_install_irq()` регистрирует обработчик SCI (`sci_int`, обычно IRQ9)
  и разрешает IRQ в PIC; `pic_enable_irq()` для IRQ 8..15 теперь также
  открывает каскад IRQ2 на master PIC. Обработчик читает/очищает PM1_STS,
  при `PWRBTN_STS` пишет маркер `DELTAOS_ACPI: power button -> poweroff`,
  отправляет EOI и вызывает `acpi_poweroff()`.
- `acpi_poweroff()` использует SLP_TYP из DSDT `_S5` (с fallback 5 и 0),
  `acpi_reboot()` — reset register из FADT, затем `0xCF9` и KBC reset.
- Это исправляет сообщение VirtualBox «не удалось отправить сигнал
  выключения или перезапуска»: кнопка питания/ACPI-выключение теперь
  обрабатывается и в обычном режиме (SCI), и на BSOD (опрос PM1_EVT).

Точки входа:

| Источник | STOP-код | Имя |
|---|---|---|
| `panic()` в `kernel/panic.c` | `0x00000001` | `KERNEL_PANIC` |
| `bsod.elf` / `SYS_BSOD` без кода | `0x00000003` | `DEBUG_TRIGGER` |
| Фатальное исключение (вектор `v`) | `0x00000100 \| v` | имя из `exception_name(v)` |
| `SYS_BSOD` из программы | переданный `code` | по таблице или `UNKNOWN_STOP_CODE` |

Таблица известных кодов: `KERNEL_PANIC`, `ASSERTION_FAILED`,
`DEBUG_TRIGGER`, `PAGE_FAULT_IN_NONPAGED_AREA`,
`DRIVER_IRQL_NOT_LESS_OR_EQUAL`, `IRQL_NOT_LESS_OR_EQUAL`,
`DEBUG_STOP`. Неизвестные коды показываются как `UNKNOWN_STOP_CODE`.

## Программа `bsod.elf`

Исходник: `programs/bsod/main.c`; на диске:
`/programs/debug/bsod.elf`.

```text
cd /programs/debug
./bsod.elf                 # код по умолчанию 0x00000003 (DEBUG_TRIGGER)
./bsod.elf 0x00000050      # hex-код
./bsod.elf 80              # десятичный код (0x50)
```

Аргумент разбирается как hex (`0x...`) или десятичное число; при
некорректном аргументе печатается usage. Вызов идёт через `delta_bsod(code)`
→ `SYS_BSOD=127`.

## Тесты

- `make test-bsod-qemu` (`tests/test_bsod_qemu.py`) — запускает
  `/programs/debug/bsod.elf 0x00000003` в QEMU и проверяет:
  1) serial-маркеры `DELTAOS_BSOD`, `STOP CODE`, `WHAT FAILED`, синий фон
     и светлый текст на скриншоте;
  2) Ctrl+Alt+Del на BSOD (маркер `DELTAOS_BSOD: Ctrl+Alt+Del reboot` и
     выход QEMU по reset);
  3) ACPI power button (`system_powerdown`) на BSOD;
  4) ACPI power button во время обычной работы shell (SCI/IRQ9).
- `make test-iso` — структура ISO и запуск `deltafstest.elf`/`posixtest.elf`
  с read-only CD.
- Остальные QEMU-тесты обновлены на `cd /programs/debug`.
