# USB-драйверы (`drivers/usb/`)

Реализация USB-подсистемы DeltaOS для контроллеров USB 1.0–3.2.

## Встроенный fallback (USB 1.1 UHCI)

- `uhci.c` / `usb.h` — встроенный (fallback) UHCI-хост-контроллер,
  перечисление устройств и хабов; работает, пока контроллер не забрал
  внешний драйвер;
- `usb_keyboard.c` / `usb_keyboard.h` — встроенный HID boot-декодер
  клавиатуры с автоповтором (fallback).

Встроенная реализация работает в polled-режиме. Первый захват контроллера
внешним HCD (`SYS_DRV_USB_CLAIM`) отключает встроенный опрос UHCI, чтобы не
было двойного перечисления.

## Внешние HCD-пакеты

- `usb-uhci/` — USB 1.1 UHCI (`pci-class:0c0300`, `usb-uhci.drv`);
- `usb-ohci/` — USB 1.0/1.1 OHCI (`pci-class:0c0310`, `usb-ohci.drv`);
- `usb-ehci/` — USB 2.0 EHCI (`pci-class:0c0320`, `usb-ehci.drv`);
- `usb-xhci/` — USB 3.0–3.2 xHCI (`pci-class:0c0330`, `usb-xhci.drv`).

`usb-ohci`, `usb-ehci` и `usb-xhci` используют общий user-space USB-core
`usb_core.c` / `usb_core.h` (подключается через `extra_sources.txt` пакета):
перечисление и дескрипторы устройств, дерево хабов, HID boot-клавиатура и
polled-передачи через callback HCD. `usb-uhci/` сохраняет собственную
реализацию перечисления/HID, но участвует в той же мульти-HCD маршрутизации.

## Мульти-HCD маршрутизация

- `SYS_DRV_USB_CLAIM` возвращает id внешнего HCD (`1..USB_RPC_MAX_HCD`;
  `0` — встроенный UHCI). Каждый HCD получает свой id и обслуживает устройства
  своего контроллера.
- HCD публикует устройства через `SYS_DRV_USB_DEVICE_ADD2`; общий `usb_core`
  автоматически заполняет `reserved[0]` идентификатором HCD.
  `SYS_DRV_USB_DEV_INFO` возвращает этот id в `sys_usb_dev_info.reserved[0]`.
- Class-драйверы передают id в `sys_usb_xfer.reserved`; ядро
  (`usb_bridge_xfer`) направляет RPC тому HCD, которому принадлежит
  устройство (при `reserved == 0` — fallback на `usb-uhci`).
- Пакеты HCD загружаются через `etc/drivers.conf` и правила `delta-driver`
  по `pci-class`.

## Внешние USB class-драйверы

- `usb-hub/` — класс USB-хабов (descriptor/status через `SYS_DRV_USB_XFER`);
- `../block/usb-storage/` — USB Mass Storage Bulk-Only Transport и внешний
  блочный диск (`sdb`...);
- `../input/usb-mouse/` — HID boot mouse, события через
  `SYS_DRV_USB_MOUSE_EVENT`;
- `../audio/usb-audio/` — USB Audio Class 1 playback (48 кГц S16).

Class-драйверы не привязаны к конкретному HCD (не имеют жёсткой зависимости
от `usb-uhci`) и работают с любым загруженным HCD через id в
`sys_usb_xfer.reserved`; устройства, перечисленные после автозагрузки,
подхватывает фоновый `DELTA-HOTPLUG`.

## Проверка

- `make test-usb-qemu` — QEMU-тест UHCI/OHCI/EHCI/xHCI, USB-хаба, HID
  boot-клавиатуры и автоповтора;
- `python3 tests/test_driver_dirs.py` — проверка структуры `drivers/`.
