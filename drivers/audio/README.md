# Звуковые драйверы (`drivers/audio/`)

Канонический каталог драйверов звуковых устройств: HDA, USB Audio и других
ALSA PCM-совместимых контроллеров.

ALSA PCM-адаптер и встроенный драйвер `sndnull` находятся в
`kernel/lcompat_types.c`. Реализации конкретных звуковых устройств следует
размещать в этом каталоге.

Внешние пакеты:

- `drivers/audio/qemu-ac97/` — QEMU/VirtualBox AC'97 / Intel 82801AA
  (`8086:2415`), PCI bus-master DMA PCM Out 48 кГц stereo S16.
  Документация: `Documents/os/2.3.3-qemu-drivers.md`.
- `drivers/audio/intel-hda/` — универсальный Intel High Definition Audio
  (класс PCI `0403`): QEMU `intel-hda`, VirtualBox HDA, VMware HDA и
  ноутбуки/матплаты (Intel/AMD/NVIDIA HDA); CORB/RIRB, обход codec-виджетов
  до DAC→pin, BDL DMA 48 кГц stereo S16.
- `drivers/audio/es1371/` — Ensoniq ES1370 (`1274:5000`, QEMU), ES1371
  (`1274:1371`, VMware) и ES1373 (`1274:5880`), DAC1 44.1 кГц stereo S16.
- `drivers/audio/sb16/` — Sound Blaster 16 (ISA `0x220`, QEMU/VirtualBox/Bochs):
  DSP reset/version, 8-bit mono 22.05 кГц через auto-init DMA 8237 ch1;
- `drivers/audio/usb-audio/` — USB Audio Class 1 (UAC1) playback.

Документация новых драйверов: `Documents/os/2.3.5-audio-drivers.md`.
