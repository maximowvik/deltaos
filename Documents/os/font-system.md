# Система шрифтов DeltaOS

Реализация: `drivers/video/font.{h,c}`, `drivers/video/fbfont.h`,
`drivers/video/vga.c`, `drivers/video/vga.h`, `kernel/kernel.c`,
`kernel/syscall.{h,c}`, `kernel/shell.c`, `programs/common/libdelta.{h,c}`,
`assets/fonts/latin.dfnt`, `assets/fonts/cyrillic.dfnt`,
`assets/fonts/symbols.dfnt`, `programs/btop/btop.c`, `tools/make_font.c`, `tools/make_iso.py`, `Makefile`,
`tests/test_fonts_qemu.py`.

## Архитектура

- `fbfont.h` — встроенный Latin fallback (DejaVu Sans Mono, 12×24,
  8-битная alpha-маска, 95 глифов ASCII `0x20..0x7E`). Используется до
  загрузки файлов шрифтов и как резерв, если файл отсутствует.
- `drivers/video/font.c` — динамический реестр глифов Unicode BMP:
  - `font_init()` сбрасывает загруженные глифы;
  - `font_load_file(path)` читает `.dfnt`, проверяет заголовок/размер и
    вставляет/заменяет глифы в отсортированной таблице (таблица
    выделяется из кучи при первой загрузке);
  - `font_glyph(cp)` возвращает указатель на 8-битную маску
    `cell_w*cell_h` байт (сначала загруженные глифы, затем встроенный
    Latin, иначе `NULL`);
  - `font_utf8_decode()` декодирует UTF-8 (1–4 байта, с заменой
    некорректных последовательностей на `U+FFFD`).

## Формат `.dfnt`

Little-endian:

| Смещение | Размер | Поле |
|---|---|---|
| 0 | 4 | magic `DFNT` |
| 4 | 1 | версия (`1`) |
| 5 | 1 | ширина ячейки (`12`) |
| 6 | 1 | высота ячейки (`24`) |
| 7 | 1 | битность alpha (`8`) |
| 8 | 4 | число глифов |
| 12 | 4 | резерв (`0`) |
| 16 | ... | записи: `u32 codepoint` + `cell_w*cell_h` байт alpha (row-major) |

Генерация из TTF (FreeType):

```sh
gcc -O2 tools/make_font.c $(pkg-config --cflags --libs freetype2) -o make_font
./make_font /usr/share/fonts/TTF/DejaVuSansMono.ttf 12 24 20 \
    assets/fonts/latin.dfnt 0x20-0x7E 0xA0-0xFF
./make_font /usr/share/fonts/TTF/DejaVuSansMono.ttf 12 24 20 \
    assets/fonts/cyrillic.dfnt 0x0400-0x045F 0x0490-0x0491 \
    0x2013-0x2014 0x2026 0x2116
```

ASCII-глифы `latin.dfnt` пиксель-в-пиксель совпадают с `fbfont.h`;
`cyrillic.dfnt` содержит 102 глифа (русская/расширенная кириллица,
ё/Ё, №, тире, многоточие). `symbols.dfnt` (208 глифов) — рамки и
блочные элементы для TUI btop:

```sh
./make_font /usr/share/fonts/TTF/DejaVuSansMono.ttf 12 24 20 \
    assets/fonts/symbols.dfnt 0x2500-0x257F 0x2580-0x259F 0x25A0-0x25CF
```

## Консоль и UTF-8

- `fb_put_codepoint()` хранит в теневой сетке `u16` Unicode-кодовые
  точки (BMP) и рисует глиф через `font_glyph()`; для неизвестного
  символа используется `?`.
- `print_string()` декодирует UTF-8 и выводит кодовые точки через
  framebuffer; в VGA-текстовом fallback поддерживаются только
  ASCII/Latin-1, остальное заменяется на `?`.
- Добавлен syscall `SYS_PUT_CELL_CP` (153) и обёртка
  `vga_put_cell_cp(x, y, cp, fg, bg)` для TUI-программ.
- `vga_screen_save/restore`, scrollback и статусная строка также хранят
  Unicode-кодовые точки.

## Загрузка при старте

- Boot-этап `fonts` в `kernel/kernel.c` загружает
  `/system/fonts/latin.dfnt`, `/system/fonts/cyrillic.dfnt` и
  `/system/fonts/symbols.dfnt`; проба требует все три файла (при
  отсутствии этап получает `[fail]`).
- Образы FAT32/ESP/ISO содержат `/system/fonts/` (в ISO — вложенный
  каталог в PVD и Joliet): `latin.dfnt`, `cyrillic.dfnt`, `symbols.dfnt`.
- Команды shell:
  - `fonts` — `FONTS: builtin=... loaded=... files=... cell=12x24`;
  - `fonttest` — очищает экран, выводит UTF-8 образец
    `FONT TEST: Привет, мир! Ёжик №1` в строку 2 и в serial.

## Проверка

- `make test-fonts-qemu` — `tests/test_fonts_qemu.py`: boot-этап `fonts`,
  статистика `fonts`, листинг `/system/fonts`, UTF-8 вывод `fonttest` и
  пиксельное сравнение латинских/кириллических глифов на скриншоте с
  масками `.dfnt`.
- `make test-status-qemu` — проверка статусной строки (`DeltaOS`) по
  встроенному `fbfont.h` (latin.dfnt совпадает пиксель-в-пиксель).
- `make test-status-text-qemu` — VGA-текстовый fallback с boot-этапом
  `fonts` (`done=22`).

## Ограничения

- В VGA-текстовом режиме 80×25 (fallback без VBE) кириллица не
  отображается — аппаратный шрифт VGA не загружается; вывод идёт через
  ASCII/Latin-1.
- Таблица глифов поддерживает BMP (до `U+FFFF`); эмодзи/суpplementary
  planes заменяются на `U+FFFD`/`?`.
- Раскладка клавиатуры для ввода кириллицы и переключение раскладок не
  добавлялись: система шрифтов отвечает за отображение UTF-8 и загрузку
  Latin/Cyrillic глифов.
