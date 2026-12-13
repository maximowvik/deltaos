#!/usr/bin/env python3
"""Собрать загрузочный ISO9660 (BIOS, El Torito no-emulation) без xorriso.

Нужен только python3 из стандартной библиотеки: ``make iso`` работает
на любой машине, где собираются ядро и HDD-образ (nasm/gcc/mkfs.fat/mtools).

Раскладка (CD-сектор = 2048 байт):
    0..15   системная область (32 КиБ, нули)
    16      Primary Volume Descriptor
    17      Boot Record Volume Descriptor (El Torito -> каталог загрузки)
    18      Volume Descriptor Terminator
    19      путь-таблица типа L (little endian)
    20      путь-таблица типа M (big endian)
    21      корневой каталог: BOOT.CAT;1, ISOBOOT.BIN;1, KERNEL.BIN;1
    22      каталог загрузки El Torito
    23      ISOBOOT.BIN (boot/iso_boot.asm, один CD-сектор)
    24..    KERNEL.BIN (плоский бинарник ядра)

Перед записью в образ скрипт вписывает в ISOBOOT.BIN LBA и число секторов
extent'а KERNEL.BIN (сигнатуры 0xDEADBE01/0xDEADBE02 в boot/iso_boot.asm),
иначе загрузчик с CD не знает, откуда читать ядро.
"""

import argparse
import os
import struct
import sys
from datetime import datetime, timezone
from pathlib import Path

SECTOR = 2048
SYSTEM_SECTORS = 16

PVD_SECTOR = SYSTEM_SECTORS
BOOTREC_SECTOR = PVD_SECTOR + 1
TERMINATOR_SECTOR = BOOTREC_SECTOR + 1
PATH_TABLE_L_SECTOR = TERMINATOR_SECTOR + 1
PATH_TABLE_M_SECTOR = PATH_TABLE_L_SECTOR + 1
ROOT_DIR_SECTOR = PATH_TABLE_M_SECTOR + 1
BOOT_CATALOG_SECTOR = ROOT_DIR_SECTOR + 1
BOOT_IMAGE_SECTOR = BOOT_CATALOG_SECTOR + 1
KERNEL_SECTOR = BOOT_IMAGE_SECTOR + 1  # boot image занимает ровно один сектор

KERNEL_LBA_MAGIC = 0xDEADBE01
KERNEL_SECTORS_MAGIC = 0xDEADBE02

# Платформа EFI в заголовке секции El Torito; образ --efi-image кладётся
# сразу за KERNEL.BIN (LBA зависит от размера ядра, считается в build_iso).
EFI_PLATFORM = 0xEF

# KERNEL_LIMIT - KERNEL_ADDR из boot/layout.inc: выше ядро не должно лезть.
KERNEL_MAX_BYTES = 0x80000 - 0x10000

BOOT_CATALOG_NAME = b"BOOT.CAT;1"
BOOT_IMAGE_NAME = b"ISOBOOT.BIN;1"
KERNEL_NAME = b"KERNEL.BIN;1"
EFI_NAME = b"EFI.IMG;1"


def both16(value):
    return struct.pack("<H", value) + struct.pack(">H", value)


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def volume_datetime(dt):
    """Поле даты PVD: 16 цифр YYYYMMDDHHMMSScc + байт смещения от GMT (0)."""
    text = dt.strftime("%Y%m%d%H%M%S") + "00"
    return text.encode("ascii") + b"\x00"


def recording_date(dt):
    """7 байт даты записи каталога ISO9660 (без сотых долей, GMT)."""
    return bytes(
        [
            max(0, min(255, dt.year - 1900)),
            dt.month,
            dt.day,
            dt.hour,
            dt.minute,
            dt.second,
            0,
        ]
    )


def build_timestamp():
    # SOURCE_DATE_EPOCH: воспроизводимая сборка; иначе фиксированная дата,
    # чтобы один и тот же код всегда давал один и тот же образ.
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    if epoch:
        return datetime.fromtimestamp(int(epoch), tz=timezone.utc)
    return datetime(2024, 1, 1, 0, 0, 0, tzinfo=timezone.utc)


def directory_record(extent, size, flags, file_id, date7):
    """Запись каталога ECMA-119; поля чисел — both-endian."""
    padding = 1 if len(file_id) % 2 == 0 else 0
    record_len = 33 + len(file_id) + padding
    record = bytearray()
    record.append(record_len)
    record.append(0)  # длина расширенных атрибутов
    record += both32(extent)
    record += both32(size)
    record += date7
    record.append(flags)  # 2 = каталог
    record.append(0)  # file unit size
    record.append(0)  # interleave gap size
    record += both16(1)  # номер тома
    record.append(len(file_id))
    record += file_id
    if padding:
        record.append(0)
    assert len(record) == record_len
    return bytes(record)


def path_table(extent, big_endian):
    """Путь-таблица только с корневым каталогом (всего один каталог)."""
    fmt32 = ">" if big_endian else "<"
    fmt16 = ">" if big_endian else "<"
    entry = bytearray()
    entry.append(1)  # длина идентификатора каталога
    entry.append(0)  # длина расширенных атрибутов
    entry += struct.pack(fmt32 + "I", extent)
    entry += struct.pack(fmt16 + "H", 1)  # родитель — сам корень
    entry.append(0)  # идентификатор корня
    entry.append(0)  # выравнивание на чётную длину
    return bytes(entry)


def primary_volume_descriptor(total_sectors, volume_id, when, date7):
    desc = bytearray(SECTOR)
    desc[0] = 1  # тип дескриптора
    desc[1:6] = b"CD001"
    desc[6] = 1  # версия
    desc[8:40] = b"DELTAOS".ljust(32, b" ")
    desc[40:72] = volume_id.ljust(32, b" ")
    struct.pack_into("<I", desc, 80, total_sectors)
    struct.pack_into(">I", desc, 84, total_sectors)
    struct.pack_into("<H", desc, 120, 1)
    struct.pack_into(">H", desc, 122, 1)
    struct.pack_into("<H", desc, 124, 1)
    struct.pack_into(">H", desc, 126, 1)
    struct.pack_into("<H", desc, 128, SECTOR)
    struct.pack_into(">H", desc, 130, SECTOR)
    path_table_l = path_table(ROOT_DIR_SECTOR, big_endian=False)
    struct.pack_into("<I", desc, 132, len(path_table_l))
    struct.pack_into(">I", desc, 136, len(path_table_l))
    struct.pack_into("<I", desc, 140, PATH_TABLE_L_SECTOR)
    struct.pack_into(">I", desc, 148, PATH_TABLE_M_SECTOR)
    root_record = directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x00", date7)
    assert len(root_record) == 34
    desc[156:190] = root_record
    desc[190:318] = b"".ljust(128, b" ")
    desc[318:446] = b"".ljust(128, b" ")
    desc[446:574] = b"".ljust(128, b" ")
    desc[574:702] = b"DELTAOS".ljust(128, b" ")
    # copyright / abstract / bibliographic по 37 байт оставляем пробелами
    desc[702:813] = b"".ljust(111, b" ")
    stamp = volume_datetime(when)
    zero_stamp = b"0000000000000000\x00"
    desc[813:830] = stamp
    desc[830:847] = stamp
    desc[847:864] = zero_stamp
    desc[864:881] = stamp
    desc[881] = 1  # версия структуры файла
    return bytes(desc)


def boot_record_descriptor():
    desc = bytearray(SECTOR)
    desc[0] = 0  # Boot Record
    desc[1:6] = b"CD001"
    desc[6] = 1
    desc[7:39] = b"EL TORITO SPECIFICATION".ljust(32, b"\x00")
    struct.pack_into("<I", desc, 71, BOOT_CATALOG_SECTOR)
    return bytes(desc)


def terminator_descriptor():
    desc = bytearray(SECTOR)
    desc[0] = 255
    desc[1:6] = b"CD001"
    desc[6] = 1
    return bytes(desc)


def boot_catalog(boot_image_lba, boot_image_size,
                 efi_image_lba=None, efi_image_size=None):
    """Validation entry + default boot entry (no-emulation, платформа x86).

    Если задан EFI-образ — следом пишется секция EFI (заголовок 0x90 +
    одна bootable no-emulation запись на ESP-образ), иначе каталог
    заканчивается default-записью, как раньше (чистый BIOS ISO)."""
    catalog = bytearray(SECTOR)

    validation = bytearray(32)
    validation[0] = 1  # заголовок validation entry
    validation[1] = 0  # платформа 80x86
    validation[4:28] = b"DELTAOS".ljust(24, b" ")
    validation[30:32] = b"\x55\xaa"
    words = struct.unpack("<16H", bytes(validation))
    checksum = (-sum(words)) & 0xFFFF
    struct.pack_into("<H", validation, 28, checksum)
    catalog[0:32] = validation

    entry = bytearray(32)
    entry[0] = 0x88  # bootable
    entry[1] = 0  # no emulation
    struct.pack_into("<H", entry, 2, 0)  # сегмент загрузки 0 => физический адрес 0x7C00
    entry[4] = 0  # системный тип не используется при no-emulation
    load_sectors_512 = (boot_image_size + 511) // 512
    struct.pack_into("<H", entry, 6, load_sectors_512)
    struct.pack_into("<I", entry, 8, boot_image_lba)
    catalog[32:64] = entry

    if efi_image_lba is not None:
        # Заголовок секции: последняя секция (0x90), платформа EFI,
        # одна запись; хвост 28..31 — как у validation entry.
        section = bytearray(32)
        section[0] = 0x90
        section[1] = EFI_PLATFORM
        struct.pack_into("<H", section, 4, 1)
        section[30:32] = b"\x55\xaa"
        words = struct.unpack("<16H", bytes(section))
        struct.pack_into("<H", section, 28, (-sum(words)) & 0xFFFF)
        catalog[64:96] = section

        efi_entry = bytearray(32)
        efi_entry[0] = 0x88  # bootable
        efi_entry[1] = 0  # no emulation: прошивка монтирует образ как FAT-том
        struct.pack_into("<H", efi_entry, 2, 0)
        struct.pack_into("<H", efi_entry, 6,
                         (efi_image_size + 511) // 512)
        struct.pack_into("<I", efi_entry, 8, efi_image_lba)
        catalog[96:128] = efi_entry
    return bytes(catalog)


def fail(message):
    print(f"make_iso.py: {message}", file=sys.stderr)
    return 1


def patched_boot_image(boot_image, kernel_lba, kernel_sectors):
    image = bytearray(boot_image)

    def replace_once(magic, value, what):
        needle = struct.pack("<I", magic)
        count = bytes(image).count(needle)
        if count != 1:
            raise ValueError(
                f"в boot-образе сигнатура {what} (0x{magic:08X}) "
                f"встречается {count} раз(а), ожидается ровно 1"
            )
        index = bytes(image).index(needle)
        struct.pack_into("<I", image, index, value)

    replace_once(KERNEL_LBA_MAGIC, kernel_lba, "LBA ядра")
    replace_once(KERNEL_SECTORS_MAGIC, kernel_sectors, "числа секторов ядра")
    return bytes(image)


def build_iso(kernel, boot_image, volume_id, efi_image=None):
    if not kernel:
        raise ValueError("kernel.bin пуст")
    kernel_sectors = (len(kernel) + SECTOR - 1) // SECTOR
    if kernel_sectors * SECTOR > KERNEL_MAX_BYTES:
        raise ValueError(
            f"kernel.bin ({len(kernel)} байт) не помещается ниже "
            f"KERNEL_LIMIT (максимум {KERNEL_MAX_BYTES} байт)"
        )
    if len(boot_image) > SECTOR:
        # boot/iso_boot.asm собран ровно на один CD-сектор; больший образ
        # означал бы, что загрузчик не влезет в 2048 байт.
        raise ValueError(
            f"boot-образ ({len(boot_image)} байт) больше одного CD-сектора ({SECTOR})"
        )

    efi_lba = None
    efi_sectors = 0
    if efi_image is not None:
        if not efi_image or len(efi_image) % 512 != 0:
            raise ValueError(
                "EFI-образ должен быть непустым и кратен 512 байтам"
            )
        if len(efi_image) // 512 > 0xFFFF:
            raise ValueError(
                "EFI-образ больше 32 МиБ: поле числа секторов El Torito "
                "16-битное, образ не влезет в boot-запись"
            )
        efi_sectors = (len(efi_image) + SECTOR - 1) // SECTOR

    when = build_timestamp()
    date7 = recording_date(when)
    kernel_lba = KERNEL_SECTOR
    total_sectors = kernel_lba + kernel_sectors
    if efi_image is not None:
        efi_lba = total_sectors
        total_sectors += efi_sectors

    image = bytearray(total_sectors * SECTOR)

    def put_sector(number, data):
        start = number * SECTOR
        image[start : start + len(data)] = data

    put_sector(
        PVD_SECTOR,
        primary_volume_descriptor(total_sectors, volume_id, when, date7),
    )
    put_sector(BOOTREC_SECTOR, boot_record_descriptor())
    put_sector(TERMINATOR_SECTOR, terminator_descriptor())
    put_sector(PATH_TABLE_L_SECTOR, path_table(ROOT_DIR_SECTOR, big_endian=False))
    put_sector(PATH_TABLE_M_SECTOR, path_table(ROOT_DIR_SECTOR, big_endian=True))

    root_dir = b"".join(
        [
            directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x00", date7),
            directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x01", date7),
            directory_record(
                BOOT_CATALOG_SECTOR, SECTOR, 0, BOOT_CATALOG_NAME, date7
            ),
            directory_record(
                BOOT_IMAGE_SECTOR, len(boot_image), 0, BOOT_IMAGE_NAME, date7
            ),
            directory_record(kernel_lba, len(kernel), 0, KERNEL_NAME, date7),
        ]
        + (
            [directory_record(efi_lba, len(efi_image), 0, EFI_NAME, date7)]
            if efi_image is not None
            else []
        )
    )
    put_sector(ROOT_DIR_SECTOR, root_dir)

    put_sector(
        BOOT_CATALOG_SECTOR,
        boot_catalog(
            BOOT_IMAGE_SECTOR,
            len(boot_image),
            efi_lba,
            len(efi_image) if efi_image is not None else None,
        ),
    )
    patched = patched_boot_image(boot_image, kernel_lba, kernel_sectors)
    put_sector(BOOT_IMAGE_SECTOR, patched)
    put_sector(kernel_lba, kernel)
    if efi_image is not None:
        put_sector(efi_lba, efi_image)
    return bytes(image)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Собрать загрузочный BIOS ISO (El Torito) из kernel.bin и boot-образа"
    )
    parser.add_argument("--kernel", required=True, help="плоский бинарник ядра (KERNEL.BIN)")
    parser.add_argument(
        "--boot-image", required=True, help="El Torito boot image (iso_boot.bin, 2048 байт)"
    )
    parser.add_argument(
        "--efi-image",
        default=None,
        help="необязательный ESP-образ (FAT, \\EFI\\BOOT\\BOOTX64.EFI): "
        "добавляет в каталог El Torito EFI-секцию для загрузки из UEFI",
    )
    parser.add_argument("--output", required=True, help="куда записать .iso")
    parser.add_argument(
        "--volume-id",
        default="DELTAOS",
        help="метка тома ISO9660, до 32 символов A-Z0-9_ (по умолчанию DELTAOS)",
    )
    args = parser.parse_args(argv)

    try:
        volume_id = args.volume_id.upper().encode("ascii")
    except UnicodeEncodeError:
        return fail("--volume-id должен быть ASCII")
    if not (1 <= len(volume_id) <= 32) or any(
        not (65 <= c <= 90 or 48 <= c <= 57 or c == 0x5F) for c in volume_id
    ):
        return fail("--volume-id: разрешены A-Z, 0-9 и _, длина 1..32")

    try:
        kernel = Path(args.kernel).read_bytes()
        boot_image = Path(args.boot_image).read_bytes()
        efi_image = (
            Path(args.efi_image).read_bytes() if args.efi_image else None
        )
    except OSError as exc:
        return fail(str(exc))

    try:
        iso = build_iso(kernel, boot_image, volume_id, efi_image)
    except (ValueError, OverflowError) as exc:
        return fail(str(exc))

    output = Path(args.output)
    try:
        output.parent.mkdir(parents=True, exist_ok=True)
        tmp = output.with_name(output.name + ".tmp")
        tmp.write_bytes(iso)
        os.replace(tmp, output)
    except OSError as exc:
        return fail(str(exc))

    print(
        f"ISO создан: {output} ({len(iso)} байт, "
        f"kernel LBA {KERNEL_SECTOR}, boot catalog LBA {BOOT_CATALOG_SECTOR}"
        f"{', есть EFI-секция El Torito' if efi_image else ''})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
