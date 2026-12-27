# `/programs/debug`, тестовые программы и BSOD

## Раскладка отладочных программ

Верхний `Makefile` делит собранные ELF на приложения и тесты:

- **приложения** (`APP_PROGRAM_ELFS`) остаются в `/programs/*.elf`:
  `cfdisk.elf`, `hello.elf`, `mc.elf`, `nano.elf`, `deltaos_comand_line_interpretator.elf`;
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
`vfstest` использует `/system/KERNEL.BIN` и первый доступный том, поэтому работает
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
  ECX/EDX/ESI/EDI/EBP/ESP/CR2`), pid/имя/состояние процесса и
  CPU/задачу планировщика (`TASK: pid=... "имя" состояние CPU=... task=...`),
  подсказку о перезагрузке.
- `EIP` печатается вместе с кольцом (`[ring0]`/`[ring3]`), `ESP` — реальный
  RSP исключения (для ring3 из кадра `frame[21]`, для ring0 — из
  сохранённого стабом `frame[3]`), `CR2` — только осмыслен для `#PF`.
- `CPU ERROR: 0x...` — аппаратный error code (`frame[17]`) с расшифровкой:
  для `#GP/#SS/#NP/#TS` — `sel/index/GDT|LDT/idt/ext` (0 — привилегированная
  инструкция или неканонический адрес), для `#PF` — `present/not-present`,
  `read/write`, `kernel/user`, `instr`, `reserved`.
- `DIAG: ...` — короткий автоматический диагноз, в том числе распознавание
  `#GP` на `IRET` (`GP on IRET: bad return frame (CS/SS/RFLAGS/RSP)`) по
  байтам инструкции по `EIP`.
- Отчёт дублируется в COM1 строками:
  `DELTAOS_BSOD: code=0x%08X name=%s`, `STOP CODE: ...`,
  `WHAT FAILED: ...`, `DETAIL: ...`, а также строками `TASK`, `CPU ERROR`,
  `DIAG`.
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
  `shell_boot()`): находит RSDP (ACPI 1.0/2.0, с проверкой extended
  checksum), предпочитает XSDT и при необходимости откатывается на RSDT,
  разбирает FADT (`PM1a_CNT/PM1a_EVT`, `PM1b_*`, `SCI_INT`, reset
  register, `SMI_CMD`, `ACPI_ENABLE/ACPI_DISABLE`), сканирует `_S5` в DSDT
  и SSDT (SLP_TYP, с fallback 5 и 0) и пишет диагностику в klog:
  `[acpi] FADT: ...`, `[acpi] S5 SLP_TYP=...`, `[acpi] ACPI mode enabled`.
- Вход в ACPI-режим выполняется по образцу Linux `acpi_hw_set_mode()`:
  если `PM1a_CNT.SCI_EN=0`, в порт `FADT.SMI_CMD` пишется
  `FADT.ACPI_ENABLE`, затем с таймаутом опрашивается `SCI_EN`. Без этого
  VirtualBox считает, что гость не поддерживает ACPI powerdown, и не
  доставляет PWRBTN. После входа в ACPI-режим очищаются старые статусы и
  включается `PWRBTN_EN` в `PM1a_EN`/`PM1b_EN`.
- `acpi_install_irq()` настраивает триггер SCI (IRQ9) как
  level-triggered через ELCR (`pic_set_irq_trigger()`), регистрирует
  обработчик и разрешает IRQ в PIC; `pic_enable_irq()` для IRQ 8..15 также
  открывает каскад IRQ2 на master PIC. Обработчик читает/очищает PM1_STS,
  при `PWRBTN_STS` пишет маркер `DELTAOS_ACPI: power button -> poweroff`,
  отправляет EOI и вызывает `acpi_poweroff()`.
- `acpi_poweroff()`/`acpi_sleep()` сохраняют остальные биты `PM1a_CNT` и
  выполняют двухфазную запись как Linux `acpi_hw_set_sleep()`: сначала
  SLP_TYP с `SLP_EN=0`, затем SLP_TYP с `SLP_EN=1`; `acpi_reboot()` —
  reset register из FADT, затем `0xCF9` и KBC reset.
- Проверено в QEMU (`test_bsod_qemu.py`, включая dmesg FADT/S5/SCI) и в
  VirtualBox: `VBoxManage controlvm ... acpipowerbutton` завершает VM,
  в `VBox.log` появляется `ACPI: Entering S5 power state (power down)`,
  в serial — `DELTAOS_ACPI: power button -> poweroff`. Сообщение
  VirtualBox «не удалось отправить сигнал выключения или перезапуска»
  больше не должно возникать: кнопка питания/ACPI-выключение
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

Исходник: `programs/testmenu/suites/bsod.c`; запуск `./testmenu.elf bsod [code]`
(на диске `/programs/debug/testmenu.elf`).

```text
cd /programs/debug
./testmenu.elf bsod                 # код по умолчанию 0x00000003 (DEBUG_TRIGGER)
./testmenu.elf bsod 0x00000050      # hex-код
./testmenu.elf bsod 80              # десятичный код (0x50)
```

Аргумент разбирается как hex (`0x...`) или десятичное число; при
некорректном аргументе печатается usage. Вызов идёт через `delta_bsod(code)`
→ `SYS_BSOD=127`.

## Тесты

- `make test-bsod-qemu` (`tests/test_bsod_qemu.py`) — запускает
  `/programs/debug/testmenu.elf bsod 0x00000003` в QEMU и проверяет:
  1) serial-маркеры `DELTAOS_BSOD`, `STOP CODE`, `WHAT FAILED`, синий фон
     и светлый текст на скриншоте;
  2) Ctrl+Alt+Del на BSOD (маркер `DELTAOS_BSOD: Ctrl+Alt+Del reboot` и
     выход QEMU по reset);
  3) ACPI power button (`system_powerdown`) на BSOD;
  4) ACPI power button во время обычной работы shell (SCI/IRQ9).
- `make test-iso` — структура ISO и запуск `deltafstest.elf`/`posixtest.elf`
  с read-only CD.
- Остальные QEMU-тесты обновлены на `cd /programs/debug`.
