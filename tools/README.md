# Шрифт графической консоли

`drivers/video/fbfont.h` содержит растеризованные глифы **DejaVu Sans Mono** (20 px, ячейка 12×24). Лицензия: [`drivers/video/DejaVu-LICENSE`](../drivers/video/DejaVu-LICENSE). Обычная сборка использует готовый заголовок: FreeType и исходный TTF нужны только для его обновления.

Из корня проекта, указав путь к установленному моноширинному шрифту:

```sh
cc -O2 tools/render_font.c -o /tmp/render_font $(pkg-config --cflags --libs freetype2)
/tmp/render_font /путь/к/DejaVuSansMono.ttf 12 24 20 0x20 0x7e drivers/video/fbfont.h
make
```

Для другого шрифта подберите размер ячейки и лицензию на его распространение. Консоль пока выводит печатный ASCII и не декодирует UTF-8. Текстовый режим VGA продолжает использовать аппаратный шрифт.

## ISO-образ

`make_iso.py` — генератор загрузочного ISO (ISO9660 + El Torito) только на стандартном `python3`, без `xorriso`. Обычно его вызывает `make iso`, но можно и напрямую:

```sh
python3 tools/make_iso.py --kernel os/kernel/kernel.bin --boot-image os/iso_boot.bin --output os/deltaos.iso
```
