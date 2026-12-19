# ACPI-драйверы (`drivers/acpi/`)

Встроенный ранний fallback:

- `acpi.c` / `acpi.h` — минимальный ACPI для этапа загрузки ядра, самотеста,
  `kernel/smp.c`, SCI IRQ и BSOD: поиск RSDP/RSDT/XSDT/FADT, вход в ACPI-режим
  через `SMI_CMD/ACPI_ENABLE`, разбор DSDT/SSDT `_S5`, PM1a/b, SCI и reset
  register, poweroff/S3/reboot, обработка кнопки питания.

Полноценный внешний пакет:

- `acpi/` — `acpi.drv` (`drivers/acpi/acpi/`), тип `generic`, внешний
  user-space драйвер ACPI/AML, автозагружается по `SYS_HW_MATCH acpi`
  (`acpi` в `etc/drivers.conf` и `programs/delta-driver/main.c`).
- Драйвер сам находит RSDP (через `boot_info` и скан EBDA/BIOS-области),
  читает XSDT/RSDT/FADT/DSDT/SSDT через `SYS_DRV_MMIO_MAP`, проверяет
  контрольные суммы, собирает каталог таблиц и загружает DSDT/SSDT в
  AML-пространство имён (`acpi_aml.c`).
- AML-интерпретатор поддерживает пространства имён/области, `Name`,
  `Method`, `Scope`, `Device`, `Processor`, `ThermalZone`, `PowerResource`,
  `OperationRegion`, `Field`/`IndexField`/`BankField`, `Alias`, `External`,
  пакеты/буферы/строки, арифметику/логику/сравнения/преобразования,
  `If`/`Else`/`While`/`Return`, вызовы методов и `OperationRegion`
  `SystemMemory`/`SystemIO`/`EmbeddedControl`. Вычисляются `\_S5_`, `\_S3_`,
  `_LID`, `_BST`/`_BIF`/`_BIX` и `_TMP`.
- Найденное состояние (PM1-блоки, SCI IRQ, SMI/ACPI_ENABLE, S5/S3 SLP_TYP,
  reset register, число таблиц/объектов/методов) передаётся в ядро через
  `SYS_DRV_ACPI_CLAIM` (`struct sys_acpi_state` из `kernel/acpi_bridge.h`).
  Ядро использует его для `acpi_poweroff()`/`acpi_sleep()`/`acpi_reboot()`
  (с сохранением встроенного fallback). События крышки/батареи/термозоны
  передаются через `SYS_DRV_ACPI_NOTIFY` и попадают в klog.
- Драйвер работает в polled-режиме (`delta_driver_service()`, опрос раз в
  секунду); SCI и кнопка питания по-прежнему обслуживаются ядром.

Проверка:

- `make test-acpi-qemu` — QEMU-тест автозагрузки `acpi.drv`, разбора
  таблиц/AML (`tables`, `objects`, `methods`, `_S5`, `_S3`), claim в ядро,
  списка `testmenu drivers` и ACPI powerdown.
- `make test-bsod-qemu` — регрессия ACPI SCI/кнопки питания и BSOD.
