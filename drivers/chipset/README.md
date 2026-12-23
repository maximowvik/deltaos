# Драйверы чипсетов (`drivers/chipset/`)

Внешние пакеты класса `generic` для платформенных устройств чипсета.
Реализации адаптированы по логике Linux-драйверов (`arch/x86/pci`,
`drivers/mfd/lpc_ich.c`, `drivers/i2c/busses/i2c-piix4.c`,
`drivers/i2c/busses/i2c-i801.c`), но работают через HAL DeltaOS
`SYS_DRV_PCI_*` и `SYS_DRV_IO_*` как постоянные процессы
`delta-driver.elf`.

- `intel-host/` — northbridge/host bridge Intel i440FX (`8086:1237`) и
  Q35 MCH (`8086:29C0`): идентификация, command/status, class/revision.
- `intel-lpc/` — ISA/LPC bridge PIIX3/PIIX4 и ICH2..ICH10
  (`8086:7000`, `7110`, `2440`, `24D0`, `27B8`, `2918`, `3A18`):
  включение I/O+memory decode, чтение ACPI/PM base.
- `piix4-smbus/` — SMBus PIIX4 (`8086:7113`): SMBBA из config 0x90,
  включение SMBus I/O decode и бита SMBHSTCFG, чтение статуса.
- `i801-smbus/` — Intel ICH SMBus (`8086:2413..2930`): выбор I/O BAR
  (BAR4/BAR0), включение I/O decode, чтение статуса хоста.

Автозагрузка задаётся в `etc/drivers.conf` и встроенных политиках
`programs/delta-driver/main.c`. Документация: `Documents/os/2.3.9-chipset-drivers.md`.
