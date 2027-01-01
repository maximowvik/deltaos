# BSOD, диагностика исключений и ACPI-выключение

Синий экран смерти (BSOD, Blue Screen of Death) показывает последний
отчёт о фатальной ошибке и позволяет перезагрузиться или выключить
машину. Ниже описаны его содержимое, триггеры и связанные функции ACPI.

## Синий экран смерти (BSOD)

Реализация: `kernel/bsod.{h,c}`.

`bsod_fatal(code, detail, frame, cr2)` вызывается из:

- `panic()` (`kernel/panic.c`) — STOP-код `0x00000001` (`KERNEL_PANIC`);
- фатальных CPU-исключений из ring0 — STOP-код `0x00000100 | vector`
  (`kernel/exceptions.c`);
- системного вызова `SYS_BSOD` (номер 127) — код передаёт вызывающая
  сторона;
- фатальных ошибок пакетов/загрузки драйверов (`0xC0`/`0xC1`/`0xC2`).

Отчёт рисуется через `vga_put_cell` (работает в VGA text и framebuffer)
и дублируется в COM1 строками с маркером `DELTAOS_BSOD`:

- заголовок `DeltaOS ... | Kernel ...`, дата/время RTC (часы реального
  времени), `DeltaOS :(`, `STOP CODE`, `WHAT FAILED`, `DETAIL`, `NOTE`,
  `DIAG`;
- 64-битные регистры: `RIP` с кольцом (`[ring0]`/`[ring3]`), `CS`,
  `RFLAGS`, `RAX/RBX/RCX`, `RDX/RSI/RDI`, `RBP`, `RSP`, `CR2`;
- `CPU ERROR: 0x...` — аппаратный error code (`frame[17]`) с расшифровкой
  (`idx=N GDT/LDT idt= ext=`, для `#PF` — present/write/user/instr/reserved);
- `DIAG: ...` — короткий автоматический диагноз, включая `#GP на IRET`
  по байтам инструкции `iretq` по адресу RIP;
- `TASK: pid=... "имя" состояние CPU=... task=...`;
- `#GP` на `wrmsr` MTRR (`kernel/cache.c:mtrr_emit_range()`): на экране
  `WHAT FAILED: general-protection`, `CPU ERROR: 0x00000000` и
  `DIAG: GP: privileged instruction or non-canonical address`; `RIP`
  указывает на инструкцию `wrmsr` (`0f 30`). Причина — маска
  `IA32_MTRR_PHYSMASK` содержит биты выше `MAXPHYADDR` CPU
  (`CPUID.80000008H`), что на KVM/реальном железе даёт `#GP`, хотя на TCG
  QEMU могло не проверяться. Исправление: использовать
  `cpu_phys_addr_bits()` и обрезать base/mask/диапазоны по допустимым
  физическим битам (`kernel/cache.c`, `kernel/cpu.c`).
- для `#GP` на `iretq` из ring0 — строка `IRET-> RIP/CS/RFLAGS` и
  `RSP/SS` с содержимым возвратного кадра, который пытался применить CPU
  (читается с проверкой границ kernel-стека текущей задачи).

Регистры и stack trace (INT-002):

- для CPU-исключений регистры берутся из кадра `idt_common_stub`
  (`RIP`, `CS`, `RFLAGS`, `RAX..RDI`, `RBP`, `RSP`, `CR2`);
- при программном останове (`panic()`, `SYS_BSOD`, ошибки драйверов;
  `frame == NULL`) регистры снимаются на входе `bsod_fatal()`
  (`RAX`, `RBX`, `RCX`, `RDX`, `RSI`, `RDI`, `RBP`, `RSP`, `RFLAGS`,
  `RIP` = адрес возврата в вызывающего); часть GP-регистров может
  содержать аргументы вызова `bsod_fatal()`, в отчёте выводится
  `CPU ERROR: none`;
- stack trace — ограниченный скан kernel-стека
  (`exc_stack_low()..exc_stack_high()`) с фильтром адресов в диапазоне
  `[_start, _code_end)` (символ `_code_end` добавлен в `kernel.ld` сразу
  после `.text`); выводятся до 8 кандидатов строкой `STACK: #N 0x...`
  на экране (строка 22, если не занята `IRET->`) и в COM1; если границы
  стека не заданы или адресов нет — `STACK: unavailable`. Точный unwind
  не поддерживается: ядро собирается с `-fomit-frame-pointer` и
  `-fno-asynchronous-unwind-tables`, поэтому это эвристический скан.

Fallback консоли:

- весь текстовый отчёт (заголовок, дата/время, центрированные строки,
  `TECHNICAL INFORMATION`, `STACK`, нижняя строка) всегда дублируется в
  COM1, поэтому при недоступной VGA/framebuffer-консоли
  (`vga_fallback_com1()` или нулевой размер экрана) диагностика остаётся
  полной; вызовы `vga_put_cell` при этом безопасны (no-op или нулевые
  циклы);
- если UART не отвечает (таймаут ожидания `THRE` в LSR COM1), вывод
  переключается на debugcon (порт `0xE9`), без бесконечного ожидания.

После отрисовки CPU остаётся в цикле опроса (с `cli`), а не в
безусловном `hlt`, чтобы можно было выйти без сброса питания:

- **Ctrl+Alt+Del** — PS/2-скан-коды set 1 и set 2 (`Ctrl`, `Alt`,
  `Delete`, включая extended `E0 53`/`E0 71`); выводится
  `DELTAOS_BSOD: Ctrl+Alt+Del reboot`, затем `acpi_reboot()` (FADT reset,
  порт `0xCF9`, KBC reset и triple-fault fallback);
- **ACPI power button** — опрос `PM1a_EVT`/`PM1b_EVT` (`PWRBTN_STS`);
  выводится `DELTAOS_BSOD: power button -> poweroff` и выполняется S5
  `acpi_poweroff()`.

## Триггеры и отладочные команды

- `panic()` — программная паника ядра (на x86_64 вызывает `bsod_fatal()`
  со STOP-кодом `KERNEL_PANIC`, раньше вызов был отключён проверкой
  `__i386__`).
- Фатальное исключение в ring0 (например, shell-команды `fault div0`,
  `fault gp`, `fault pf`) — дамп регистров, `CPU ERROR`, `DIAG`,
  stack trace, BSOD.
- `SYS_BSOD` (127) — управляемый STOP-код из kernel-контекста.
- Ошибки загрузчика драйверов: невалидный пакет (`0xC0`), Sandbox-нарушение
  (`0xC1`), падение user-space драйвера (`0xC2`).

## ACPI, SCI и сигналы виртуальной машины

- `acpi_init()` вызывается в ранней инициализации ядра до `sti`: находит
  RSDP (ACPI 1.0/2.0 с проверкой extended checksum), предпочитает XSDT и
  при необходимости откатывается на RSDT, разбирает FADT (`PM1a_CNT`/
  `PM1a_EVT`, `PM1b_*`, `SCI_INT`, reset register, `SMI_CMD`,
  `ACPI_ENABLE/ACPI_DISABLE`), сканирует `_S5` в DSDT/SSDT (SLP_TYP с
  fallback 5 и 0) и пишет диагностику в klog.
- Вход в ACPI-режим выполняется по образцу Linux `acpi_hw_set_mode()`:
  при `PM1a_CNT.SCI_EN=0` в `FADT.SMI_CMD` пишется `ACPI_ENABLE`, затем с
  таймаутом опрашивается `SCI_EN`; без этого VirtualBox не доставляет
  `PWRBTN`. После входа очищаются старые статусы и включается `PWRBTN_EN`
  в `PM1a_EN`/`PM1b_EN`.
- `acpi_install_irq()` настраивает SCI (обычно IRQ9) как level-triggered
  через ELCR, регистрирует обработчик и разрешает IRQ в PIC (включая
  каскад IRQ2 для IRQ 8..15). Обработчик читает и очищает `PM1_STS`, при
  `PWRBTN_STS` печатает `DELTAOS_ACPI: power button -> poweroff`,
  отправляет EOI и вызывает `acpi_poweroff()`.
- `acpi_poweroff()`/`acpi_sleep()` сохраняют остальные биты `PM1a_CNT` и
  выполняют двухфазную запись: сначала SLP_TYP с `SLP_EN=0`, затем с
  `SLP_EN=1`; `acpi_reboot()` — reset register из FADT, затем `0xCF9` и
  KBC reset.

## Тесты

- `make test-exceptions` — host-тесты `kernel/exceptions.c`: имена и
  декодирование исключений, CoW `#PF`, guard/canary, фатальные `#PF`/`#DE`/`#GP`.
- `make test-panic` — host-тест `kernel/panic.c`.
- `make test-bsod` — host-тест `kernel/bsod.c` + `kernel/panic.c`:
  кадр исключения (`#PF`) с регистрами, `CPU ERROR`, `DIAG`, `TASK`,
  stack trace и отрисовкой на экране; fallback при нулевом размере экрана
  (полный отчёт в COM1, без вызовов `vga_put_cell`); программный останов
  (`CPU ERROR: none`, register dump); таймаут UART и переключение на
  debugcon `0xE9`; вызов `bsod_fatal()` из `panic()`.
- QEMU-проверки загрузки (BIOS/ISO/UEFI) проверяют отсутствие
  неожиданных `PANIC`/`BSOD` и корректный вывод boot-самотеста;
  отдельной утилиты `/programs/debug/bsod.elf` или `testmenu.elf`
  в поставке нет.
