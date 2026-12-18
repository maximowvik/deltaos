# USB-драйверы (`drivers/usb/`)

Реализация USB-подсистемы:

- `uhci.c` / `usb.h` — встроенный (fallback) UHCI-хост-контроллер,
  перечисление устройств и хабов; работает, пока контроллер не забрал
  внешний драйвер;
- `usb_keyboard.c` / `usb_keyboard.h` — встроенный HID boot-декодер
  клавиатуры с автоповтором (fallback);
- `usb-uhci/` — внешний пакет драйвера UHCI + HID boot-клавиатура
  (`usb-uhci.drv`, тип `input`), порт встроенного UHCI и раскладки HID в
  пользовательский драйвер. Загружается при наличии UHCI
  (`pci-class:0c0300`) через `etc/drivers.conf`/`delta-driver`, забирает
  контроллер через `SYS_DRV_USB_CLAIM` и доставляет устройства и клавиши в
  ядро через `SYS_DRV_USB_DEVICE_ADD`/`SYS_DRV_USB_KEY_EVENT`.

Встроенная USB-реализация работает в polled-режиме. Внешний пакет
использует тот же polled-цикл (`delta_driver_service`), а его загрузка
отключает встроенный опрос UHCI, чтобы не было двойного перечисления.

Новые внешние USB class-драйверы (2.3.6):

- `usb-hub/` — класс USB-хабов (descriptor/status через `SYS_DRV_USB_XFER`);
- `../block/usb-storage/` — USB Mass Storage Bulk-Only Transport и внешний
  блочный диск (`sdb`...);
- `../input/usb-mouse/` — HID boot mouse, события через
  `SYS_DRV_USB_MOUSE_EVENT`;
- `../audio/usb-audio/` — USB Audio Class 1 playback (48 кГц S16).
