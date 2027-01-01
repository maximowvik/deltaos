# Блочные драйверы (`drivers/block/`)

Канонический каталог драйверов блочных устройств: SATA/AHCI, NVMe, USB storage
и аналогичных накопителей. Общий блочный слой и таблицы разделов находятся в
`drivers/filesystem/block.c` и `drivers/filesystem/part.c`.

Текущие реализации драйверов накопителей пока размещены в legacy-каталоге
`drivers/storage/`:

- `ata.c` / `ata.h` — ATA/ATAPI;
- `ahci.c` / `ahci.h` — AHCI/SATA;
- `floppy.c` / `floppy.h` — floppy.

Их перенос в `drivers/block/` выполняется отдельно с обновлением Makefile и
путей include, чтобы не ломать существующую сборку. Новые блочные драйверы
следует размещать в этом каталоге.

Внешние пакеты:

- `cd-dvd/` — внешний ATAPI CD/DVD/ISO драйвер (2.3.6);
- `usb-storage/` — внешний USB Mass Storage драйвер (2.3.6).
