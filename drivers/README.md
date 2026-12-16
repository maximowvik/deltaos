# Драйверы DeltaOS

Исходники драйверов сгруппированы по классам устройств. Канонические каталоги
классов (пункт 2.3.1):

| Каталог | Класс | Текущее состояние |
|---|---|---|
| `drivers/input/` | Ввод: клавиатуры, мыши, touchscreen | PS/2-клавиатура (`keyboard/`), PS/2-мышь (`mouse/`) |
| `drivers/block/` | Блочные устройства: SATA/AHCI, NVMe, USB storage | Каталог класса; существующие реализации ATA/ATAPI, AHCI и floppy пока находятся в `drivers/storage/` |
| `drivers/net/` | Сетевые устройства: Ethernet, Wi-Fi, Bluetooth | Каталог класса; встроенный loopback `lo` пока находится в `kernel/lcompat_types.c` |
| `drivers/gpu/` | Графика: DRM/KMS-драйверы GPU | Каталог класса; VGA/framebuffer-бэкенд пока находится в `drivers/video/` |
| `drivers/audio/` | Звук: HDA, USB Audio | Каталог класса; встроенный `sndnull` пока находится в `kernel/lcompat_types.c` |
| `drivers/usb/` | USB-контроллеры и устройства | UHCI-хост и HID boot-клавиатура (`usb_keyboard.c`) |

Вспомогательные подсистемы и существующие пути:

- `drivers/storage/` — текущие реализации блочных драйверов (`ata.c`, `ahci.c`,
  `floppy.c`), сохраняются как legacy-путь до отдельной миграции в
  `drivers/block/`;
- `drivers/video/` — текущий VGA/framebuffer-вывод и шрифт, сохраняется как
  legacy-путь до миграции в `drivers/gpu/`;
- `drivers/bus/`, `drivers/acpi/`, `drivers/rtc/`, `drivers/system/`,
  `drivers/filesystem/` — шины, платформенные драйверы и файловые системы.

Новые драйверы класса следует размещать в соответствующем каноническом
каталоге; README каждого каталога фиксирует назначение и текущее наполнение.
Проверка структуры: `make test-driver-dirs`.

### Внешние пакеты драйверов

Пакет драйвера собирается из `drivers/<class>/<name>/` (рядом с
`driver_manifest.json` и исходниками `*.c`, с SDK `drivers/common/driver_entry.{h,c}`) в ELF64-файл `<name>.drv` командой
`make drivers` и укладывается на системный диск в
`/system/drivers/<name>/` вместе с `driver_manifest.json`, `*.conf` и
вспомогательными файлами. При загрузке ядро сканирует `/system/drivers/`,
проверяет пакеты и загружает их через `lcompat`/`usrdrv`; ошибки пакета,
sandbox-нарушения и падения драйверов приводят к BSOD. Пустой
`/system/drivers/` — штатный режим работы shell на встроенных драйверах.
Подробности: `Documents/os/2.3.2-driver-packages.md`.
