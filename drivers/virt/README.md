# Виртуализация (`drivers/virt/`)

Каталог драйверов виртуальных устройств гипервизоров.

Внешние пакеты:

- `drivers/virt/vboxguest/` — Oracle VirtualBox VMMDev (`80EE:CAFE`):
  проверяет BAR0 (I/O) и BAR1 (MMIO), читает `vmmdev_memory`
  (`version=1`, `size>31`) и запрашивает версию хоста
  (`VMMDEVREQ_GET_HOST_VERSION`). Документация:
  `Documents/os/2.3.4-vbox-drivers.md`.
