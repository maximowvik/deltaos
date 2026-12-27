# Драйверы ввода (`drivers/input/`)

Класс устройств ввода:

- `keyboard/` — PS/2-клавиатура (`ps2.c`, `keyboard.c`) и диспетчер событий;
- `mouse/` — PS/2-мышь (`ps2_mouse.c`), включая IntelliMouse-колесо.

USB HID boot-клавиатура реализована в `drivers/usb/usb_keyboard.c` и
передаёт события в общий поток клавиатуры. Новые input-драйверы следует
добавлять в этот каталог.

- `usb-mouse/` — внешний USB HID boot mouse драйвер (2.3.6);
- `usb-hid/` — внешний USB HID boot keyboard/mouse драйвер (2.3.2/2.3.6,
  пакетный формат): единый class-пакет для клавиатуры и мыши, порт
  HID-декодера клавиатуры из HCD-пакетов и mouse-логики из usb-mouse.
