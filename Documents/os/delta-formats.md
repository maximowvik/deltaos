# Пункт 10.1.3 — единый набор пиксельных форматов и цветовых пространств

Документ описывает, как в DeltaOS представлен цвет одного пикселя в памяти.
Для новичка: изображение в памяти — это последовательность байтов, и нужно
чётко знать, в каком порядке идут красный, зелёный, синий и альфа-каналы
(прозрачность). Если порядок перепутать, красный станет синим, поэтому все
подсистемы используют один общий набор констант. В этом документе
**LE** (little-endian) означает порядок байтов, при котором младший байт
идёт первым.

Канонический заголовок — `drivers/gpu/delta_fmt.h` (единственный источник
правды). Он подключается из `kernel/syscall.h`, поэтому доступен и ядру,
и драйверам, и программам, и host-тестам без копирования таблиц.

## Форматы (значения и раскладка байт в памяти)

**Bpp** (bits per pixel) — число бит на один пиксель; ниже в таблице для
наглядности указано число байт на пиксель.

| Формат | Значение | Байт/пиксель | Раскладка в памяти / слово | Альфа |
|---|---:|---:|---|---|
| `DELTA_FMT_XRGB8888_LE` | 0 | 4 | `B,G,R,X`; слово `0x00RRGGBB` | IGNORE |
| `DELTA_FMT_XBGR8888_LE` | 1 | 4 | `R,G,B,X`; слово `0x00BBGGRR` | IGNORE |
| `DELTA_FMT_ARGB8888_LE` | 2 | 4 | `B,G,R,A`; слово `0xAARRGGBB` | STRAIGHT |
| `DELTA_FMT_RGB565_LE` | 3 | 2 | 2 байта LE: `(R5<<11)\|(G6<<5)\|B5` | IGNORE |
| `DELTA_FMT_A8` | 4 | 1 | alpha-байт; RGB=0 при расширении | STRAIGHT |
| `DELTA_FMT_RGB8` | 5 | 3 | `R,G,B`; слово LE `R \| G<<8 \| B<<16` | IGNORE |
| `DELTA_FMT_RGBA8888_LE` | 6 | 4 | `R,G,B,A`; слово `0xAABBGGRR` | STRAIGHT |
| `DELTA_FMT_NV12` | 7 | 0 (planar, 12 bpp) | Y-плоскость + интерлив U,V (4:2:0) | IGNORE |

- Значения 0..3 не изменены: они совпадают с уже развёрнутыми
  `DELTA_FMT_*`/`DELTA_PIXEL_FORMAT_*` и legacy-номерами
  `MD_FMT_RGB/BGR/ARGB`, `DMEM_FMT_RGB/BGR/ARGB`.
- `DELTA_FMT_INVALID = 0xFFFFFFFF`, `DELTA_FMT_COUNT = 8`.
- Синонимы: `DELTA_PIXEL_FORMAT_*` для всех 8 форматов, `DELTA_FMT_RGBA8888`
  (`= RGBA8888_LE`), `DELTA_FMT_YUV420SP_NV12` (`= NV12`).

## Альфа-канал

**Альфа-канал** задаёт непрозрачность пикселя. В режиме **straight**
(не premultiplied) цветовые каналы хранятся без умножения на альфу, в
режиме **premultiplied** — уже умноженными на неё; это важно при
наложении изображений.

- `DELTA_ALPHA_IGNORE`: байт альфы отсутствует или игнорируется, при
  расширении `A = 0xFF` (XRGB/XBGR/RGB565/RGB8/NV12).
- `DELTA_ALPHA_STRAIGHT`: RGB не умножен на альфу (ARGB/RGBA/A8).
- `DELTA_ALPHA_PREMULTIPLIED`: задаётся флагом поверхности
  `DELTA_ALPHA_FLAG_PREMULTIPLIED`; формат при этом остаётся ARGB/RGBA/A8.
  Конверсия premultiplied-источника в формат без альфы возвращает
  `DELTA_FMT_CONV_PREMULT_LOSS`, чтобы данные не терялись молча.

## Правила конверсии

- Функции `delta_fmt_pack` и `delta_fmt_unpack` работают в рамках явных
  раскладок выше. RGB565 расширяется репликацией старших бит (`31 -> 255`,
  `63 -> 255`), а не сдвигом.
- `delta_fmt_convert_pixel(src_fmt, src_px, dst_fmt, &dst_px, surface_flags)`
  возвращает `DELTA_FMT_CONV_OK`, `DELTA_FMT_CONV_UNSUPPORTED` или
  `DELTA_FMT_CONV_PREMULT_LOSS`:
  - XRGB↔XBGR меняют порядок R/B;
  - XRGB→ARGB/RGBA добавляет `A=0xFF`; ARGB/RGBA→XRGB/RGB565/RGB8
    отбрасывают альфу;
  - ARGB↔RGBA меняют порядок байт, сохраняя A;
  - A8→ARGB/RGBA даёт `RGB=0`, `A=байт`; ARGB→A8 берёт альфу;
  - NV12 в обоих направлениях пока `UNSUPPORTED` (путь YUV оставлен как
    задел под будущее видео; фиктивной конверсии нет).
- `delta_fmt_convert_row` выполняет построчную конверсию packed-форматов
  без planar NV12.
- `delta_fmt_plane_bytes`/`delta_fmt_plane_count` задают размеры Y- и
  UV-плоскостей NV12: `Y=width*height`, `UV=ceil(width/2)*ceil(height/2)*2`.

## Миграция и устранение путаницы

- `kernel/syscall.h` больше не дублирует константы — включает
  `drivers/gpu/delta_fmt.h`.
- `system/meteoritd/meteoritd.h`: `MD_FMT_RGB/BGR/ARGB` — совместимые
  алиасы `DELTA_FMT_XRGB8888_LE/XBGR8888_LE/ARGB8888_LE`; внутренний код
  `meteoritd` и тесты используют канонические значения.
- `system/meteorit/include/meteorit/memobj.h`: `DMEM_FMT_RGB/BGR/ARGB`
  — алиасы `DELTA_FMT_*`, `DMEM_FMT_COUNT = DELTA_FMT_COUNT` (реестр
  `DeltaMemObject` принимает все 8 форматов).
- DGL (`GL/dgl.h`, `dgl.c`): `format=1` заменён на явный
  `DELTA_FMT_XBGR8888_LE`; комментарии `meteorit.h` и `dgl.h` больше не
  называют формат «DRM BGR» без канонического имени.
- Остальные магические `format == 1u` в `meteorit.c`, `accel.h`,
  `drivers/video/vga.c`, `deltaway_drm.c`, `meteorit_tui.c` заменены на
  `DELTA_FMT_XBGR8888_LE`.

## Тесты

- `make test-delta-fmt` (`tests/test_delta_fmt.c`): значения и алиасы,
  bytes/px и bpp, размеры плоскостей NV12, режимы альфы и premult-флаг,
  pack/unpack всех форматов, байтовая раскладка в памяти, конверсии
  пикселей и строк, отказ от NV12 и premult-потери — PASS.
- `test-gpu-contract` обновлён под явное RGB565-расширение с репликацией —
  PASS.
- Host-тесты: `test-dgl-host`, `test-meteorit-memory`, `test-meteorit-registry`,
  `test-meteorit-compute`, `test-abi`, `test-meteorit-sdk`,
  `meteoritd-test`, `test-wayland` — PASS.
- QEMU TCG `make BUILD_DIR=/tmp/gigatool/s1013-build test-meteoritd-qemu` —
  PASS (`frame_us_avg=21495`, `input p95=277338`, `commit_p95=32`,
  `glcube_fps_x10=427`).
