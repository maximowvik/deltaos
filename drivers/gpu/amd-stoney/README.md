# amd-stoney — каркас KMD Stoney Ridge

Пакет для кастомного KMD DeltaOS под Stoney Ridge (A9-9420, iGPU Radeon R5,
PCI `1002:98e4`). Сейчас это **безопасный каркас**: драйвер находит
устройство, включает PCI command bits, мапит BAR0 256 KiB, но **не пишет**
в регистры DCE/MC/vi_common.

Файлы:

- `entry.c` — `DELTA_DRIVER_REGISTER("amd-stoney", ...)`, probe 1002:98e4,
  PCI config, map BAR0 и TODO-чек-лист milestone 1.
- `reg.c` — прямые `stoney_reg_read32/write32` и заготовка
  непрямого `MM_INDEX/MM_DATA` (смещения намеренно не угаданы).
- `amd_stoney.h` — общие определения и API каркаса.

## Чек-лист milestone 1 (TODO)

1. PCI: Bus Master + Memory Space, BAR0.
2. `reg.c`: прямые регистры и `MM_INDEX/MM_DATA` после сверки с
   `include/asic_reg/vi/vi.h` / `dce_11_0_d.h`.
3. `vi_common`: тактирование DCE и отключение power gating.
4. `gmc_v8_0`: aperture, `MC_SHARED_CHMAP`, UMA carve-out.
5. Загрузчик `stoney_*.bin` из `/system/firmware/amdgpu/`.
6. `dce_v11_0`: golden registers, VGA off, CRTC init.
7. Первый скан-аут: подхват GOP-режима.
8. Page flip (`CRTC_UPDATE_LOCK`/`GRPH_UPDATE`) и polling vblank.

Политика загрузки: `amd-stoney pci:1002:98e4 manual` — пакет собирается,
но не подменяет рабочий `amd-gpu` до завершения реализации.
