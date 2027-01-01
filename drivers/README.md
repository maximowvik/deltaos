# Драйверы DeltaOS

Исходники драйверов сгруппированы по классам устройств. Канонические каталоги
классов (пункт 2.3.1):

## Каталоги классов

| Каталог | Класс | Текущее состояние |
|---|---|---|
| `drivers/input/` | Ввод: клавиатуры, мыши, touchscreen | PS/2-клавиатура (`keyboard/`), PS/2-мышь (`mouse/`), внешний USB HID boot mouse (`usb-mouse/`) |
| `drivers/block/` | Блочные устройства: SATA/AHCI, NVMe, USB storage | Каталог класса; существующие реализации ATA/ATAPI, AHCI и floppy пока находятся в `drivers/storage/` |
| `drivers/net/` | Сетевые устройства: Ethernet, Wi-Fi, Bluetooth | Каталог класса; встроенный loopback `lo` пока находится в `kernel/lcompat_types.c` |
| `drivers/gpu/` | Графика: DRM/KMS-драйверы GPU | `qemu-vga/` — внешний драйвер QEMU std VGA (Bochs VBE); `amd-gpu/` — AMD/ATI GPU (firmware framebuffer, software 2D/cursor/vblank); `amd-stoney/` — каркас KMD Stoney Ridge; `vboxvideo/` — VirtualBox VBoxVideo и VMware SVGA II; `stdvga/` — fallback-драйвер видеоадаптера; `virtio-gpu/` — VirtIO GPU; `drm-kms/` — внешний DRM/KMS-сервис (режимы, page flip, VRAM-буферы); VGA/framebuffer-бэкенд ядра пока в `drivers/video/` |
| `drivers/audio/` | Звук: HDA, USB Audio | `qemu-ac97/`, `intel-hda/` (универсальный HDA), `es1371/` (ES1370/1371/1373), `sb16/`; встроенный `sndnull` в `kernel/lcompat_types.c` |
| `drivers/usb/` | USB-контроллеры и устройства | Встроенный UHCI-хост и HID boot-клавиатура (fallback); внешние HCD-пакеты `usb-uhci/`, `usb-ohci/`, `usb-ehci/`, `usb-xhci/` (общий `usb_core.c` для OHCI/EHCI/xHCI) и class-пакеты `usb-hub/` |
| `drivers/virt/` | Виртуальные устройства гипервизоров | `vboxguest/` — внешний драйвер Oracle VirtualBox VMMDev (`80EE:CAFE`) |
| `drivers/chipset/` | Чипсет: host bridge, LPC/ISA, SMBus | `intel-host/`, `intel-lpc/`, `piix4-smbus/`, `i801-smbus/` — внешние драйверы Intel i440FX/Q35/PIIX/ICH; `amd-host/`, `amd-lpc/`, `amd-smbus/` — AMD host/LPC/SMBus |
| `drivers/fs/` | Файловые системы (внешние пакеты) | `exfat/` (exFAT на FatFs, чтение/запись), `ntfs/` (NTFS, read-only), `ext/` (ext2/ext3/ext4, read-only) |
| `drivers/acpi/` | ACPI | ранний встроенный fallback (`acpi.c`) и внешний пакет `acpi/` (`acpi.drv`, ACPI/AML) |

Вспомогательные подсистемы и существующие пути:

- `drivers/storage/` — текущие реализации блочных драйверов (`ata.c`, `ahci.c`,
  `floppy.c`), сохраняются как legacy-путь до отдельной миграции в
  `drivers/block/`;
- `drivers/video/` — текущий VGA/framebuffer-вывод и шрифт, сохраняется как
  legacy-путь до миграции в `drivers/gpu/`;
- `drivers/bus/`, `drivers/acpi/`, `drivers/rtc/`, `drivers/system/`,
  `drivers/filesystem/` — шины, платформенные драйверы и файловые системы;
  в `drivers/acpi/` находится ранний встроенный ACPI-fallback и внешний
  пакет `acpi/` (`acpi.drv`, ACPI/AML-драйвер).

Новые драйверы класса следует размещать в соответствующем каноническом
каталоге; README каждого каталога фиксирует назначение и текущее наполнение.
Проверка структуры: `make test-driver-dirs`.

## Внешние пакеты драйверов

Пакет драйвера собирается из `drivers/<class>/<name>/` (рядом с
`driver_manifest.json` и исходниками `*.c`, с SDK `drivers/common/driver_entry.{h,c}`) в ELF64-файл `<name>.drv` командой
`make drivers` и укладывается на системный диск в
`/system/drivers/<name>/` вместе с `driver_manifest.json`, `*.conf` и
вспомогательными файлами. При загрузке ядро сканирует `/system/drivers/`,
проверяет пакеты и загружает их через `lcompat`/`usrdrv`; ошибки пакета,
sandbox-нарушения и падения драйверов приводят к BSOD. Пустой
`/system/drivers/` — штатный режим работы shell на встроенных драйверах.
Системные внешние драйверы: `qemu-vga` (`drivers/gpu/qemu-vga/`), `drm-kms` (`drivers/gpu/drm-kms/`),
`qemu-ac97` (`drivers/audio/qemu-ac97/`), `vboxguest`
(`drivers/virt/vboxguest/`), `vboxvideo` (`drivers/gpu/vboxvideo/`),
`intel-hda` (`drivers/audio/intel-hda/`), `es1371`
(`drivers/audio/es1371/`), `sb16` (`drivers/audio/sb16/`) и HCD-пакеты
`usb-uhci` (`drivers/usb/usb-uhci/`), `usb-ohci`
(`drivers/usb/usb-ohci/`), `usb-ehci` (`drivers/usb/usb-ehci/`),
`usb-xhci` (`drivers/usb/usb-xhci/`).
Подробности: `Documents/os/2.3.2-driver-packages.md`,
`Documents/os/2.3.3-qemu-drivers.md`,
`Documents/os/2.3.4-vbox-drivers.md`,
`Documents/os/2.3.5-audio-drivers.md`.

Дополнительно (2.3.6): `cd-dvd` (`drivers/block/cd-dvd/`), `usb-hub`
(`drivers/usb/usb-hub/`), `usb-storage` (`drivers/block/usb-storage/`),
`usb-audio` (`drivers/audio/usb-audio/`), `usb-mouse`
(`drivers/input/usb-mouse/`).

Дополнительно (6.3.1): `acpi` (`drivers/acpi/acpi/`) — внешний
ACPI/AML-драйвер с ранним встроенным fallback в `drivers/acpi/acpi.c`.

AMD-пакеты (2.3.10): `amd-gpu` (`drivers/gpu/amd-gpu/`), `amd-host`
(`drivers/chipset/amd-host/`), `amd-lpc` (`drivers/chipset/amd-lpc/`),
`amd-smbus` (`drivers/chipset/amd-smbus/`). Подробности:
`Documents/os/2.3.10-amd-drivers.md`.

Файловые системы: `drivers/fs/exfat/`, `drivers/fs/ntfs/`, `drivers/fs/ext/` (2.3.7).
