# Графические драйверы (`drivers/gpu/`)

Канонический каталог GPU-драйверов (DRM/KMS-класс): Intel, AMD, NVIDIA и другие
графические адаптеры.

Текущий VGA/framebuffer-бэкенд и шрифт пока находятся в legacy-каталоге
`drivers/video/` (`vga.c`, `vga.h`, `fbfont.h`, `mouse_cursor.h`). Его перенос
в `drivers/gpu/` выполняется отдельно с обновлением Makefile и путей include.
Новые GPU-драйверы следует размещать в этом каталоге.
