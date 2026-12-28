#!/usr/bin/env python3
"""Собрать загрузочный ISO9660/Joliet (BIOS El Torito, опционально EFI) без xorriso.

Нужен только python3 из стандартной библиотеки: ``make iso`` работает
на любой машине, где собираются ядро и программы.

Раскладка (CD-сектор = 2048 байт):
    0..15   системная область (32 КиБ, нули)
    16      Primary Volume Descriptor (ISO9660, plain 8.3)
    17      Boot Record Volume Descriptor (El Torito -> каталог загрузки)
    18      Supplementary Volume Descriptor (Joliet, escape %/E)
    19      Volume Descriptor Terminator
    20/21   путь-таблицы PVD (тип L/M, little/big endian)
    22/23   путь-таблицы Joliet (тип L/M)
    24      корневой каталог PVD: SYSTEM, PROGRAMS
    25      корневой каталог Joliet (UCS-2BE): те же имена + programs
    26      каталог загрузки El Torito
    27      ISOBOOT.BIN (boot/iso_boot.asm, один CD-сектор)
    28..    KERNEL.BIN (плоский бинарник ядра)
    далее   каталоги /programs (PVD и Joliet), данные программ, EFI.IMG

Перед записью в образ скрипт вписывает в ISOBOOT.BIN LBA и число секторов
extent'а KERNEL.BIN (сигнатуры 0xDEADBE01/0xDEADBE02 в boot/iso_boot.asm),
иначе загрузчик с CD не знает, откуда читать ядро.

Joliet-дерево позволяет хранить в /programs полные имена ELF-программ
(deltafstest.elf и т.п.), а PVD-дерево остаётся корректным plain 8.3 для
совместимости. Драйвер DeltaOS (drivers/filesystem/iso9660.c) предпочитает
SVD и видит длинные имена.

В /system попадают KERNEL.BIN, deltaos_comand_line_interpretator.elf, delta-driver.elf, шрифты,
каталог /system/boot/ с загрузочными файлами (BOOT.CAT, ISOBOOT.BIN,
EFI.IMG, BOOT.BIN, BOOTX64.EFI) и внешние пакеты драйверов
/system/drivers/<name>/... (--drivers-dir). В ISOBOOT.BIN
патчится не только LBA/размер ядра, но и общее число CD-секторов ISO
(сигнатура 0xDEADBE03): BIOS-загрузчик читает весь ISO в RAM как
резервный корневой диск для загрузки через Ventoy/GRUB (memdisk), когда
ATAPI CD недоступен.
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
SVD_SECTOR = BOOTREC_SECTOR + 1
TERMINATOR_SECTOR = SVD_SECTOR + 1
PATH_TABLE_L_SECTOR = TERMINATOR_SECTOR + 1
PATH_TABLE_M_SECTOR = PATH_TABLE_L_SECTOR + 1
JOLIET_PATH_TABLE_L_SECTOR = PATH_TABLE_M_SECTOR + 1
JOLIET_PATH_TABLE_M_SECTOR = JOLIET_PATH_TABLE_L_SECTOR + 1
ROOT_DIR_SECTOR = JOLIET_PATH_TABLE_M_SECTOR + 1
JOLIET_ROOT_DIR_SECTOR = ROOT_DIR_SECTOR + 1
BOOT_CATALOG_SECTOR = JOLIET_ROOT_DIR_SECTOR + 1
BOOT_IMAGE_SECTOR = BOOT_CATALOG_SECTOR + 1
KERNEL_SECTOR = BOOT_IMAGE_SECTOR + 1  # boot image занимает ровно один сектор

KERNEL_LBA_MAGIC = 0xDEADBE01
KERNEL_SECTORS_MAGIC = 0xDEADBE02
ISO_SECTORS_MAGIC = 0xDEADBE03

# Платформа EFI в заголовке секции El Torito; образ --efi-image кладётся
# после программ (LBA зависит от размера ядра и числа программ).
EFI_PLATFORM = 0xEF

# KERNEL_LIMIT - KERNEL_ADDR из boot/layout.inc: выше ядро не должно лезть.
KERNEL_MAX_BYTES = 0x80000 - 0x10000

BOOT_CATALOG_NAME = b"BOOT.CAT;1"
BOOT_IMAGE_NAME = b"ISOBOOT.BIN;1"
KERNEL_NAME = b"KERNEL.BIN;1"
EFI_NAME = b"EFI.IMG;1"
JOLIET_ESCAPE = b"%/E"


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


def ucs2be(text):
    """Joliet-имя: UCS-2 big-endian для ASCII-строки."""
    out = bytearray()
    for ch in text:
        code = ord(ch)
        if code > 0xFFFF:
            raise ValueError("имя не помещается в UCS-2")
        out.append((code >> 8) & 0xFF)
        out.append(code & 0xFF)
    return bytes(out)


def plain_iso_name(filename, used):
    """ISO9660 plain 8.3 имя с ;1 и уникальностью в пределах каталога."""
    stem, dot, ext = filename.rpartition(".")
    if not dot:
        stem, ext = filename, ""
    clean = lambda s: "".join(
        c if (c.isalnum() or c == "_") else "_" for c in s.upper()
    ) or "_"
    base = clean(stem)[:8]
    extension = clean(ext)[:3]
    number = 0
    while True:
        suffix = "" if number == 0 else str(number)
        b = (base[: 8 - len(suffix)] + suffix) or "_"
        candidate = f"{b}.{extension};1" if extension else f"{b};1"
        if candidate not in used:
            used.add(candidate)
            return candidate.encode("ascii")
        number += 1


def plain_iso_dir_name(name, used):
    """ISO9660 plain 8.3 идентификатор каталога (без ;1)."""
    clean = "".join(
        c if (c.isalnum() or c == "_") else "_" for c in name.upper()
    ) or "_"
    base = clean[:8]
    number = 0
    while True:
        suffix = "" if number == 0 else str(number)
        candidate = (base[: 8 - len(suffix)] + suffix) or "_"
        if candidate not in used:
            used.add(candidate)
            return candidate.encode("ascii")
        number += 1


def build_iso_tree(files):
    """Собрать дерево каталогов из списка (относительный путь, данные)."""
    root = {"files": {}, "dirs": {}}
    for rel, data in files or []:
        if not rel or rel.startswith("/") or "\\" in rel:
            raise ValueError(f"недопустимый относительный путь: {rel!r}")
        parts = rel.split("/")
        if any(not p or p in (".", "..") for p in parts):
            raise ValueError(f"недопустимый относительный путь: {rel!r}")
        try:
            rel.encode("ascii")
        except UnicodeEncodeError:
            raise ValueError(f"путь не ASCII: {rel!r}")
        node = root
        for part in parts[:-1]:
            node = node["dirs"].setdefault(
                part, {"files": {}, "dirs": {}}
            )
        leaf = parts[-1]
        if leaf in node["files"] or leaf in node["dirs"]:
            raise ValueError(f"дубликат файла в дереве: {rel!r}")
        node["files"][leaf] = data
    return root


def prepare_iso_tree(node):
    """Назначить plain/Joliet имена и отсортировать записи узла."""
    used_plain = set()
    entries = []
    for name, data in sorted(node["files"].items()):
        entries.append({
            "kind": "file",
            "name": name,
            "plain": plain_iso_name(name, used_plain),
            "data": data,
        })
    for name, child in sorted(node["dirs"].items()):
        entries.append({
            "kind": "dir",
            "name": name,
            "plain": plain_iso_dir_name(name, used_plain),
            "child": child,
        })
        prepare_iso_tree(child)
    entries.sort(key=lambda item: item["name"])
    node["entries"] = entries


def tree_dir_sizes(node, date7):
    """Посчитать размеры каталогов дерева (и классического, и Joliet)."""
    plain = [
        directory_record(0, SECTOR, 2, b"\x00", date7),
        directory_record(0, SECTOR, 2, b"\x01", date7),
    ]
    joliet = [
        directory_record(0, SECTOR, 2, b"\x00\x00", date7),
        directory_record(0, SECTOR, 2, b"\x00\x01", date7),
    ]
    for entry in node["entries"]:
        if entry["kind"] == "file":
            size = len(entry["data"])
            flags = 0
        else:
            tree_dir_sizes(entry["child"], date7)
            size = SECTOR
            flags = 2
        plain.append(
            directory_record(0, size, flags, entry["plain"], date7)
        )
        joliet.append(
            directory_record(0, size, flags, ucs2be(entry["name"]), date7)
        )
    node["plain_size"] = len(pack_directory(plain))
    node["joliet_size"] = len(pack_directory(joliet))


def tree_dir_bytes(node, parent_plain, parent_plain_size,
                   parent_joliet, parent_joliet_size, date7):
    """Сформировать байты всех каталогов дерева после выделения extent'ов."""
    plain = [
        directory_record(node["plain_lba"], node["plain_size"], 2,
                         b"\x00", date7),
        directory_record(parent_plain, parent_plain_size, 2, b"\x01", date7),
    ]
    joliet = [
        directory_record(node["joliet_lba"], node["joliet_size"], 2,
                         b"\x00\x00", date7),
        directory_record(parent_joliet, parent_joliet_size, 2,
                         b"\x00\x01", date7),
    ]
    for entry in node["entries"]:
        if entry["kind"] == "file":
            extent = entry["extent"]
            size = len(entry["data"])
            flags = 0
        else:
            child = entry["child"]
            extent = child["plain_lba"]
            size = child["plain_size"]
            flags = 2
        plain.append(directory_record(extent, size, flags,
                                      entry["plain"], date7))
        if entry["kind"] == "file":
            extent = entry["extent"]
            size = len(entry["data"])
            flags = 0
        else:
            child = entry["child"]
            extent = child["joliet_lba"]
            size = child["joliet_size"]
            flags = 2
        joliet.append(directory_record(extent, size, flags,
                                       ucs2be(entry["name"]), date7))
    plain_bytes = pack_directory(plain)
    joliet_bytes = pack_directory(joliet)
    if len(plain_bytes) != node["plain_size"] or \
       len(joliet_bytes) != node["joliet_size"]:
        raise ValueError("размер каталога дерева изменился при сборке")
    result = [(node, plain_bytes, joliet_bytes)]
    for entry in node["entries"]:
        if entry["kind"] == "dir":
            result.extend(tree_dir_bytes(
                entry["child"], node["plain_lba"], node["plain_size"],
                node["joliet_lba"], node["joliet_size"], date7))
    return result


def pack_directory(records):
    """Упаковать записи каталога в сектора без пересечения границы сектора."""
    sectors = []
    current = bytearray(SECTOR)
    offset = 0
    for record in records:
        if len(record) > SECTOR:
            raise ValueError("запись каталога больше сектора")
        if offset + len(record) > SECTOR:
            sectors.append(bytes(current))
            current = bytearray(SECTOR)
            offset = 0
        current[offset : offset + len(record)] = record
        offset += len(record)
    if offset > 0 or not sectors:
        sectors.append(bytes(current))
    return b"".join(sectors)


def path_table(extent, big_endian):
    """Путь-таблица только с корневым каталогом."""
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


def volume_descriptor(total_sectors, volume_id, when, date7, desc_type,
                      root_extent, root_size, escape=None,
                      path_l_sector=PATH_TABLE_L_SECTOR,
                      path_m_sector=PATH_TABLE_M_SECTOR):
    desc = bytearray(SECTOR)
    desc[0] = desc_type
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
    path_table_l = path_table(root_extent, big_endian=False)
    struct.pack_into("<I", desc, 132, len(path_table_l))
    struct.pack_into(">I", desc, 136, len(path_table_l))
    struct.pack_into("<I", desc, 140, path_l_sector)
    struct.pack_into(">I", desc, 148, path_m_sector)
    root_record = directory_record(root_extent, root_size, 2, b"\x00", date7)
    assert len(root_record) == 34
    desc[156:190] = root_record
    desc[190:318] = b"".ljust(128, b" ")
    desc[318:446] = b"".ljust(128, b" ")
    desc[446:574] = b"".ljust(128, b" ")
    desc[574:702] = b"DELTAOS".ljust(128, b" ")
    desc[702:813] = b"".ljust(111, b" ")
    if escape:
        desc[88 : 88 + len(escape)] = escape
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


def patched_boot_image(boot_image, kernel_lba, kernel_sectors,
                       iso_sectors=None):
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
    if iso_sectors is not None:
        replace_once(ISO_SECTORS_MAGIC, iso_sectors, "числа CD-секторов ISO")
    return bytes(image)


def build_iso(kernel, boot_image, volume_id, efi_image=None, programs=None,
              system_interpreter=None, system_cmd=None,
              system_wm=None, system_desktop=None, system_init=None, system_driver=None,
              system_log=None, system_debug=None,
              drivers_conf=None, etc_services=None, etc_start_menu=None,
              system_fonts=None,
              driver_packages=None,
              system_boot_files=None, compositor_files=None,
              graphics_files=None, audio_files=None, meteoritd_files=None,
              etc_files=None, resource_files=None, system_shell_files=None):
    if not kernel:
        raise ValueError("kernel.bin пуст")
    kernel_sectors = (len(kernel) + SECTOR - 1) // SECTOR
    if kernel_sectors * SECTOR > KERNEL_MAX_BYTES:
        raise ValueError(
            f"kernel.bin ({len(kernel)} байт) не помещается ниже "
            f"KERNEL_LIMIT (максимум {KERNEL_MAX_BYTES} байт)"
        )
    if len(boot_image) > SECTOR:
        raise ValueError(
            f"boot-образ ({len(boot_image)} байт) больше одного CD-сектора ({SECTOR})"
        )

    comp_files_in = list(compositor_files or [])
    md_files_in = list(meteoritd_files or [])
    graphics_files_in = list(graphics_files or [])
    compositor_files = []
    meteoritd_files = []
    graphics_files = []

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
    next_sector = kernel_lba + kernel_sectors

    def prepare_entries(items, what):
        entries = []
        used_plain = set()
        seen_names = set()
        for name, data in sorted(items or [], key=lambda item: item[0]):
            if not name or name in (".", "..") or "/" in name or "\\" in name:
                raise ValueError(f"недопустимое имя программы: {name!r}")
            if name in seen_names:
                raise ValueError(f"дубликат программы ({what}): {name}")
            try:
                name.encode("ascii")
            except UnicodeEncodeError:
                raise ValueError(f"имя программы не ASCII: {name!r}")
            seen_names.add(name)
            entries.append((name, data, plain_iso_name(name, used_plain)))
        return entries

    app_entries = prepare_entries(programs, "program")
    has_programs = bool(app_entries)

    plain_dir_lba = 0
    plain_dir_size = 0
    joliet_dir_lba = 0
    joliet_dir_size = 0
    app_extents = []
    data_extents = []

    if has_programs:
        dummy_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(0, len(data), 0, pname, date7)
            for _, data, pname in app_entries
        ]
        dummy_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ] + [
            directory_record(0, len(data), 0, ucs2be(name), date7)
            for name, data, _ in app_entries
        ]
        plain_dir_sectors = len(pack_directory(dummy_plain)) // SECTOR
        joliet_dir_sectors = len(pack_directory(dummy_joliet)) // SECTOR
        plain_dir_lba = next_sector
        plain_dir_size = plain_dir_sectors * SECTOR
        next_sector += plain_dir_sectors
        joliet_dir_lba = next_sector
        joliet_dir_size = joliet_dir_sectors * SECTOR
        next_sector += joliet_dir_sectors

        for _, data, _ in app_entries:
            app_extents.append(next_sector)
            next_sector += (len(data) + SECTOR - 1) // SECTOR
        data_extents = list(app_extents)

    conf_extent = None
    if drivers_conf is not None:
        conf_extent = next_sector
        next_sector += (len(drivers_conf) + SECTOR - 1) // SECTOR

    etc_srv_entries = []
    etc_srv_plain_lba = etc_srv_plain_size = 0
    etc_srv_joliet_lba = etc_srv_joliet_size = 0
    if etc_services:
        used_srv = set()
        for sname, sdata in sorted(etc_services, key=lambda item: item[0]):
            if not sname or "/" in sname or "\\" in sname or sname in (".", ".."):
                raise ValueError(f"недопустимое имя сервиса: {sname!r}")
            pname = plain_iso_name(sname, used_srv)
            ext = next_sector
            next_sector += (len(sdata) + SECTOR - 1) // SECTOR
            etc_srv_entries.append((sname, pname, sdata, ext))
        dummy_srv_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, pname, date7)
            for _, pname, sdata, ext in etc_srv_entries
        ]
        dummy_srv_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, ucs2be(sname), date7)
            for sname, _, sdata, ext in etc_srv_entries
        ]
        etc_srv_plain_size = len(pack_directory(dummy_srv_plain))
        etc_srv_plain_lba = next_sector
        next_sector += etc_srv_plain_size // SECTOR
        etc_srv_joliet_size = len(pack_directory(dummy_srv_joliet))
        etc_srv_joliet_lba = next_sector
        next_sector += etc_srv_joliet_size // SECTOR

    etc_menu_entries = []
    etc_menu_plain_lba = etc_menu_plain_size = 0
    etc_menu_joliet_lba = etc_menu_joliet_size = 0
    if etc_start_menu:
        used_menu = set()
        for sname, sdata in sorted(etc_start_menu, key=lambda item: item[0]):
            if not sname or "/" in sname or "\\" in sname or sname in (".", ".."):
                raise ValueError(f"недопустимое имя start_menu: {sname!r}")
            pname = plain_iso_name(sname, used_menu)
            ext = next_sector
            next_sector += (len(sdata) + SECTOR - 1) // SECTOR
            etc_menu_entries.append((sname, pname, sdata, ext))
        dummy_menu_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, pname, date7)
            for _, pname, sdata, ext in etc_menu_entries
        ]
        dummy_menu_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, ucs2be(sname), date7)
            for sname, _, sdata, ext in etc_menu_entries
        ]
        etc_menu_plain_size = len(pack_directory(dummy_menu_plain))
        etc_menu_plain_lba = next_sector
        next_sector += etc_menu_plain_size // SECTOR
        etc_menu_joliet_size = len(pack_directory(dummy_menu_joliet))
        etc_menu_joliet_lba = next_sector
        next_sector += etc_menu_joliet_size // SECTOR

    etc_file_entries = []
    if etc_files:
        used_etc = set()
        if drivers_conf is not None:
            used_etc.add(plain_iso_name("drivers.conf", used_etc))
        for fname, fdata in sorted(etc_files, key=lambda item: item[0]):
            if not fname or "/" in fname or "\\" in fname or fname in (".", ".."):
                raise ValueError(f"недопустимое имя файла /etc: {fname!r}")
            pname = plain_iso_name(fname, used_etc)
            ext = next_sector
            next_sector += (len(fdata) + SECTOR - 1) // SECTOR
            etc_file_entries.append((fname, pname, fdata, ext))

    boot_file_entries = []
    for bname, bdata in sorted(system_boot_files or [], key=lambda item: item[0]):
        if not bname or "/" in bname or "\\" in bname:
            raise ValueError(f"недопустимое имя системного файла: {bname!r}")
        extent = next_sector
        next_sector += (len(bdata) + SECTOR - 1) // SECTOR
        boot_file_entries.append((bname, bdata, extent))

    font_entries = []
    for name, data in sorted(system_fonts or [], key=lambda item: item[0]):
        if not name or "/" in name or "\\" in name:
            raise ValueError(f"недопустимое имя шрифта: {name!r}")
        font_entries.append((name, data))
    font_extents = []
    for name, data in font_entries:
        font_extents.append(next_sector)
        next_sector += (len(data) + SECTOR - 1) // SECTOR

    # Внешние пакеты драйверов: /system/drivers/<pkg>/<files>.
    drv_entries = []
    drv_plain_lba = drv_plain_size = 0
    drv_joliet_lba = drv_joliet_size = 0
    if driver_packages:
        used_drv_plain = set()
        for pkg_name, files in sorted(driver_packages, key=lambda item: item[0]):
            if not pkg_name or "/" in pkg_name or "\\" in pkg_name or \
               pkg_name in (".", ".."):
                raise ValueError(f"недопустимое имя пакета драйвера: {pkg_name!r}")
            try:
                pkg_name.encode("ascii")
            except UnicodeEncodeError:
                raise ValueError(f"имя пакета драйвера не ASCII: {pkg_name!r}")
            pkg_plain_name = plain_iso_name(pkg_name, used_drv_plain)
            used_file_plain = set()
            seen_files = set()
            pfiles = []
            for fname, data in sorted(files, key=lambda item: item[0]):
                if not fname or "/" in fname or "\\" in fname or \
                   fname in (".", ".."):
                    raise ValueError(f"недопустимое имя файла пакета: {fname!r}")
                if fname in seen_files:
                    raise ValueError(f"дубликат файла пакета {pkg_name}: {fname}")
                seen_files.add(fname)
                try:
                    fname.encode("ascii")
                except UnicodeEncodeError:
                    raise ValueError(f"имя файла пакета не ASCII: {fname!r}")
                pname = plain_iso_name(fname, used_file_plain)
                extent = next_sector
                next_sector += (len(data) + SECTOR - 1) // SECTOR
                pfiles.append((fname, pname, data, extent))
            dummy_pkg_plain = [
                directory_record(0, SECTOR, 2, b"\x00", date7),
                directory_record(0, SECTOR, 2, b"\x01", date7),
            ] + [
                directory_record(ext, len(data), 0, pname, date7)
                for _, pname, data, ext in pfiles
            ]
            dummy_pkg_joliet = [
                directory_record(0, SECTOR, 2, b"\x00\x00", date7),
                directory_record(0, SECTOR, 2, b"\x00\x01", date7),
            ] + [
                directory_record(ext, len(data), 0, ucs2be(fname), date7)
                for fname, _, data, ext in pfiles
            ]
            pplain_size = len(pack_directory(dummy_pkg_plain))
            pjoliet_size = len(pack_directory(dummy_pkg_joliet))
            pplain_lba = next_sector
            next_sector += pplain_size // SECTOR
            pjoliet_lba = next_sector
            next_sector += pjoliet_size // SECTOR
            drv_entries.append({
                "name": pkg_name,
                "plain_name": pkg_plain_name,
                "files": pfiles,
                "plain_lba": pplain_lba,
                "plain_size": pplain_size,
                "joliet_lba": pjoliet_lba,
                "joliet_size": pjoliet_size,
            })
        dummy_drv_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(e["plain_lba"], e["plain_size"], 2,
                             e["plain_name"], date7)
            for e in drv_entries
        ]
        dummy_drv_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ] + [
            directory_record(e["joliet_lba"], e["joliet_size"], 2,
                             ucs2be(e["name"]), date7)
            for e in drv_entries
        ]
        drv_plain_size = len(pack_directory(dummy_drv_plain))
        drv_plain_lba = next_sector
        next_sector += drv_plain_size // SECTOR
        drv_joliet_size = len(pack_directory(dummy_drv_joliet))
        drv_joliet_lba = next_sector
        next_sector += drv_joliet_size // SECTOR

    def alloc_tree_file_extents(node):
        nonlocal next_sector
        for entry in node["entries"]:
            if entry["kind"] == "file":
                entry["extent"] = next_sector
                next_sector += (len(entry["data"]) + SECTOR - 1) // SECTOR
            else:
                alloc_tree_file_extents(entry["child"])

    def alloc_tree_dir_extents(node):
        nonlocal next_sector
        node["plain_lba"] = next_sector
        next_sector += node["plain_size"] // SECTOR
        node["joliet_lba"] = next_sector
        next_sector += node["joliet_size"] // SECTOR
        for entry in node["entries"]:
            if entry["kind"] == "dir":
                alloc_tree_dir_extents(entry["child"])

    def init_tree_root(files):
        if not files:
            return None
        root = build_iso_tree(files)
        prepare_iso_tree(root)
        alloc_tree_file_extents(root)
        tree_dir_sizes(root, date7)
        alloc_tree_dir_extents(root)
        return root

    # Новые поддиректории /system: bin, services, include, src, lib.
    bin_files = []
    if system_interpreter is not None:
        bin_files.append(("deltaos_comand_line_interpretator.elf", system_interpreter))
    if system_cmd is not None:
        bin_files.append(("cmd.elf", system_cmd))
    if system_wm is not None:
        bin_files.append(("meteorit/meteorit-wm.elf", system_wm))
    for shell_name, shell_data in (system_shell_files or []):
        if "/" in shell_name:
            bin_files.append((shell_name, shell_data))
        elif shell_name.startswith(("meteorit", "decoders-")):
            if shell_name.startswith("decoders-"):
                bin_files.append(("decoders/" + shell_name, shell_data))
            elif shell_name in ("notepad.elf", "filemanager.elf"):
                bin_files.append(("apps/" + shell_name, shell_data))
            else:
                bin_files.append(("meteorit/" + shell_name, shell_data))
        else:
            bin_files.append(("shell/" + shell_name, shell_data))
    if system_desktop is not None:
        bin_files.append(("env-desktop.elf", system_desktop))
    if system_init is not None:
        bin_files.append(("deltainit.elf", system_init))
    if system_driver is not None:
        bin_files.append(("delta-driver.elf", system_driver))
    if system_log is not None:
        bin_files.append(("log_system.elf", system_log))
    if system_debug is not None:
        bin_files.append(("delta-debug.elf", system_debug))
    bin_root = init_tree_root(bin_files)
    bin_dir_blocks = []
    services_files = [("compositor/" + n, d) for n, d in comp_files_in]
    services_files += [("meteoritd/" + rel, d) for rel, d in md_files_in]
    services_files += [("meteorit-compositor/" + rel, d) for rel, d in md_files_in]
    services_root = init_tree_root(services_files)
    services_dir_blocks = []
    include_files = []
    src_files = []
    lib_files = []
    for rel, data in graphics_files_in:
        if rel.startswith("include/"):
            include_files.append((rel[len("include/"):], data))
        elif rel.startswith("src/"):
            src_files.append((rel[len("src/"):], data))
        elif rel.startswith("lib/"):
            lib_files.append((rel[len("lib/"):], data))
    include_root = init_tree_root(include_files)
    src_root = init_tree_root(src_files)
    lib_root = init_tree_root(lib_files)
    include_dir_blocks = []
    src_dir_blocks = []
    lib_dir_blocks = []
    resources_root = init_tree_root(resource_files if resource_files is not None else audio_files)
    resources_dir_blocks = []

    efi_lba = None
    if efi_image is not None:
        efi_lba = next_sector
        next_sector += efi_sectors

    # /system/boot: каталог с загрузочными файлами. Внутренние файлы El
    # Torito (BOOT.CAT в секторе BOOT_CATALOG_SECTOR, ISOBOOT.BIN в
    # BOOT_IMAGE_SECTOR, EFI.IMG в efi_lba) добавляются здесь, а внешние
    # загрузочные файлы (BOOT.BIN, BOOTX64.EFI и пр.) — из system_boot_files.
    boot_plain_used = set()
    boot_file_lists = [("BOOT.CAT", BOOT_CATALOG_SECTOR, SECTOR),
                       ("ISOBOOT.BIN", BOOT_IMAGE_SECTOR, len(boot_image))]
    if efi_image is not None:
        boot_file_lists.append(("EFI.IMG", efi_lba, len(efi_image)))
    for bname, bdata, ext in boot_file_entries:
        boot_file_lists.append((bname, ext, len(bdata)))
    boot_plain_names = [(plain_iso_name(name, boot_plain_used), ext, size)
                        for name, ext, size in boot_file_lists]
    boot_joliet_names = [(name, ext, size) for name, ext, size in boot_file_lists]
    has_boot = bool(boot_file_lists)
    dummy_boot_plain = [
        directory_record(0, SECTOR, 2, b"\x00", date7),
        directory_record(0, SECTOR, 2, b"\x01", date7),
    ] + [
        directory_record(0, size, 0, name, date7)
        for name, _, size in boot_plain_names
    ]
    dummy_boot_joliet = [
        directory_record(0, SECTOR, 2, b"\x00\x00", date7),
        directory_record(0, SECTOR, 2, b"\x00\x01", date7),
    ] + [
        directory_record(0, size, 0, ucs2be(name), date7)
        for name, _, size in boot_joliet_names
    ]
    boot_plain_lba = boot_plain_size = boot_joliet_lba = boot_joliet_size = 0
    if has_boot:
        boot_plain_size = len(pack_directory(dummy_boot_plain))
        boot_plain_lba = next_sector
        next_sector += boot_plain_size // SECTOR
        boot_joliet_size = len(pack_directory(dummy_boot_joliet))
        boot_joliet_lba = next_sector
        next_sector += boot_joliet_size // SECTOR

    # /system: KERNEL.BIN; ELF-программы лежат в /system/bin, библиотеки —
    # в /system/lib, сервисы — в /system/services, заголовки/исходники — в
    # /system/include и /system/src.
    system_plain_names = []
    system_plain_used = set()
    system_plain_names.append(
        (plain_iso_name("KERNEL.BIN", system_plain_used), kernel_lba, len(kernel))
    )
    system_joliet_names = [("KERNEL.BIN", kernel_lba, len(kernel))]

    has_fonts = bool(font_entries)
    has_drv = bool(drv_entries)
    has_res = resources_root is not None
    has_bin = bin_root is not None
    has_services = services_root is not None
    has_include = include_root is not None
    has_src = src_root is not None
    has_lib = lib_root is not None
    dummy_system_plain = [
        directory_record(0, SECTOR, 2, b"\x00", date7),
        directory_record(0, SECTOR, 2, b"\x01", date7),
    ] + [
        directory_record(0, size, 0, name, date7)
        for name, _, size in system_plain_names
    ]
    dummy_system_joliet = [
        directory_record(0, SECTOR, 2, b"\x00\x00", date7),
        directory_record(0, SECTOR, 2, b"\x00\x01", date7),
    ] + [
        directory_record(0, size, 0, ucs2be(name), date7)
        for name, _, size in system_joliet_names
    ]
    if has_fonts:
        dummy_system_plain.append(
            directory_record(0, SECTOR, 2, b"FONTS", date7)
        )
        dummy_system_joliet.append(
            directory_record(0, SECTOR, 2, ucs2be("fonts"), date7)
        )
    if has_boot:
        dummy_system_plain.append(
            directory_record(0, SECTOR, 2, b"BOOT", date7)
        )
        dummy_system_joliet.append(
            directory_record(0, SECTOR, 2, ucs2be("boot"), date7)
        )
    if has_drv:
        dummy_system_plain.append(
            directory_record(0, SECTOR, 2, b"DRIVERS", date7)
        )
        dummy_system_joliet.append(
            directory_record(0, SECTOR, 2, ucs2be("drivers"), date7)
        )
    if has_res:
        dummy_system_plain.append(
            directory_record(0, SECTOR, 2, b"RESOURCES", date7)
        )
        dummy_system_joliet.append(
            directory_record(0, SECTOR, 2, ucs2be("resources"), date7)
        )
    for flag, pname, jname in ((has_bin, b"BIN", "bin"),
                               (has_services, b"SERVICES", "services"),
                               (has_include, b"INCLUDE", "include"),
                               (has_src, b"SRC", "src"),
                               (has_lib, b"LIB", "lib")):
        if flag:
            dummy_system_plain.append(directory_record(0, SECTOR, 2, pname, date7))
            dummy_system_joliet.append(directory_record(0, SECTOR, 2, ucs2be(jname), date7))
    system_plain_lba = next_sector
    system_plain_size = len(pack_directory(dummy_system_plain))
    next_sector += system_plain_size // SECTOR
    system_joliet_lba = next_sector
    system_joliet_size = len(pack_directory(dummy_system_joliet))
    next_sector += system_joliet_size // SECTOR

    fonts_plain_lba = fonts_plain_size = 0
    fonts_joliet_lba = fonts_joliet_size = 0
    font_plain_names = []
    font_joliet_names = []
    if has_fonts:
        font_plain_used = set()
        for name, data in font_entries:
            font_plain_names.append((plain_iso_name(name, font_plain_used), data))
            font_joliet_names.append((name, data))
        dummy_fonts_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(0, len(data), 0, pname, date7)
            for pname, data in font_plain_names
        ]
        dummy_fonts_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ] + [
            directory_record(0, len(data), 0, ucs2be(name), date7)
            for name, data in font_joliet_names
        ]
        fonts_plain_size = len(pack_directory(dummy_fonts_plain))
        fonts_plain_lba = next_sector
        next_sector += fonts_plain_size // SECTOR
        fonts_joliet_size = len(pack_directory(dummy_fonts_joliet))
        fonts_joliet_lba = next_sector
        next_sector += fonts_joliet_size // SECTOR

    etc_plain_lba = etc_plain_size = 0
    etc_joliet_lba = etc_joliet_size = 0
    etc_plain_name = etc_joliet_name = None
    has_etc = (drivers_conf is not None or bool(etc_services) or
               bool(etc_start_menu) or bool(etc_file_entries))
    if has_etc:
        etc_plain_used = set()
        if drivers_conf is not None:
            etc_plain_name = plain_iso_name("drivers.conf", etc_plain_used)
            etc_joliet_name = "drivers.conf"
        dummy_etc_plain = [
            directory_record(0, SECTOR, 2, b"\x00", date7),
            directory_record(0, SECTOR, 2, b"\x01", date7),
        ]
        dummy_etc_joliet = [
            directory_record(0, SECTOR, 2, b"\x00\x00", date7),
            directory_record(0, SECTOR, 2, b"\x00\x01", date7),
        ]
        if drivers_conf is not None:
            dummy_etc_plain.append(
                directory_record(0, len(drivers_conf), 0, etc_plain_name, date7))
            dummy_etc_joliet.append(
                directory_record(0, len(drivers_conf), 0,
                                 ucs2be(etc_joliet_name), date7))
        if etc_services:
            dummy_etc_plain.append(
                directory_record(0, etc_srv_plain_size, 2, b"SERVICES", date7))
            dummy_etc_joliet.append(
                directory_record(0, etc_srv_joliet_size, 2,
                                 ucs2be("services"), date7))
        if etc_start_menu:
            dummy_etc_plain.append(
                directory_record(0, etc_menu_plain_size, 2, b"STARTMEN", date7))
            dummy_etc_joliet.append(
                directory_record(0, etc_menu_joliet_size, 2,
                                 ucs2be("start_menu"), date7))
        for fname, pname, fdata, _ in etc_file_entries:
            dummy_etc_plain.append(
                directory_record(0, len(fdata), 0, pname, date7))
            dummy_etc_joliet.append(
                directory_record(0, len(fdata), 0, ucs2be(fname), date7))
        etc_plain_size = len(pack_directory(dummy_etc_plain))
        etc_plain_lba = next_sector
        next_sector += etc_plain_size // SECTOR
        etc_joliet_size = len(pack_directory(dummy_etc_joliet))
        etc_joliet_lba = next_sector
        next_sector += etc_joliet_size // SECTOR
    total_sectors = next_sector

    root_plain_records = [
        directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x00", date7),
        directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x01", date7),
        directory_record(system_plain_lba, system_plain_size, 2,
                         b"SYSTEM", date7),
    ]
    root_joliet_records = [
        directory_record(JOLIET_ROOT_DIR_SECTOR, SECTOR, 2, b"\x00\x00", date7),
        directory_record(JOLIET_ROOT_DIR_SECTOR, SECTOR, 2, b"\x00\x01", date7),
        directory_record(system_joliet_lba, system_joliet_size, 2,
                         ucs2be("system"), date7),
    ]
    if has_etc:
        root_plain_records.append(
            directory_record(etc_plain_lba, etc_plain_size, 2, b"ETC", date7)
        )
        root_joliet_records.append(
            directory_record(etc_joliet_lba, etc_joliet_size, 2,
                             ucs2be("etc"), date7)
        )
    if has_programs:
        root_plain_records.append(
            directory_record(plain_dir_lba, plain_dir_size, 2, b"PROGRAMS",
                             date7)
        )
        root_joliet_records.append(
            directory_record(joliet_dir_lba, joliet_dir_size, 2,
                             ucs2be("programs"), date7)
        )
    root_plain = pack_directory(root_plain_records)
    root_joliet = pack_directory(root_joliet_records)
    if len(root_plain) > SECTOR or len(root_joliet) > SECTOR:
        raise ValueError("корневой каталог ISO не помещается в один сектор")

    plain_prog_bytes = b""
    joliet_prog_bytes = b""
    if has_programs:
        plain_prog_records = [
            directory_record(plain_dir_lba, plain_dir_size, 2, b"\x00", date7),
            directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x01", date7),
        ] + [
            directory_record(extent, len(data), 0, pname, date7)
            for (_, data, pname), extent in zip(app_entries, app_extents)
        ]
        joliet_prog_records = [
            directory_record(joliet_dir_lba, joliet_dir_size, 2, b"\x00\x00",
                             date7),
            directory_record(JOLIET_ROOT_DIR_SECTOR, SECTOR, 2, b"\x00\x01",
                             date7),
        ] + [
            directory_record(extent, len(data), 0, ucs2be(name), date7)
            for (name, data, _), extent in zip(app_entries, app_extents)
        ]
        plain_prog_bytes = pack_directory(plain_prog_records)
        joliet_prog_bytes = pack_directory(joliet_prog_records)
        if len(plain_prog_bytes) != plain_dir_size or \
           len(joliet_prog_bytes) != joliet_dir_size:
            raise ValueError("размер каталога /programs изменился при сборке")

    system_plain_records = [
        directory_record(system_plain_lba, system_plain_size, 2, b"\x00", date7),
        directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x01", date7),
    ] + [
        directory_record(extent, size, 0, name, date7)
        for name, extent, size in system_plain_names
    ]
    system_joliet_records = [
        directory_record(system_joliet_lba, system_joliet_size, 2, b"\x00\x00",
                         date7),
        directory_record(JOLIET_ROOT_DIR_SECTOR, SECTOR, 2, b"\x00\x01", date7),
    ] + [
        directory_record(extent, size, 0, ucs2be(name), date7)
        for name, extent, size in system_joliet_names
    ]
    if has_fonts:
        system_plain_records.append(
            directory_record(fonts_plain_lba, fonts_plain_size, 2,
                             b"FONTS", date7)
        )
        system_joliet_records.append(
            directory_record(fonts_joliet_lba, fonts_joliet_size, 2,
                             ucs2be("fonts"), date7)
        )
    if has_drv:
        system_plain_records.append(
            directory_record(drv_plain_lba, drv_plain_size, 2,
                             b"DRIVERS", date7)
        )
        system_joliet_records.append(
            directory_record(drv_joliet_lba, drv_joliet_size, 2,
                             ucs2be("drivers"), date7)
        )
    if has_res:
        system_plain_records.append(
            directory_record(resources_root["plain_lba"],
                             resources_root["plain_size"], 2,
                             b"RESOURCES", date7)
        )
        system_joliet_records.append(
            directory_record(resources_root["joliet_lba"],
                             resources_root["joliet_size"], 2,
                             ucs2be("resources"), date7)
        )
    for flag, root, pname, jname in ((has_bin, bin_root, b"BIN", "bin"),
                                     (has_services, services_root, b"SERVICES", "services"),
                                     (has_include, include_root, b"INCLUDE", "include"),
                                     (has_src, src_root, b"SRC", "src"),
                                     (has_lib, lib_root, b"LIB", "lib")):
        if flag:
            system_plain_records.append(
                directory_record(root["plain_lba"], root["plain_size"], 2,
                                 pname, date7))
            system_joliet_records.append(
                directory_record(root["joliet_lba"], root["joliet_size"], 2,
                                 ucs2be(jname), date7))
    if has_boot:
        system_plain_records.append(
            directory_record(boot_plain_lba, boot_plain_size, 2,
                             b"BOOT", date7)
        )
        system_joliet_records.append(
            directory_record(boot_joliet_lba, boot_joliet_size, 2,
                             ucs2be("boot"), date7)
        )
    system_plain_bytes = pack_directory(system_plain_records)
    system_joliet_bytes = pack_directory(system_joliet_records)
    if has_res:
        resources_dir_blocks = tree_dir_bytes(
            resources_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)
    if has_bin:
        bin_dir_blocks = tree_dir_bytes(
            bin_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)
    if has_services:
        services_dir_blocks = tree_dir_bytes(
            services_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)
    if has_include:
        include_dir_blocks = tree_dir_bytes(
            include_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)
    if has_src:
        src_dir_blocks = tree_dir_bytes(
            src_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)
    if has_lib:
        lib_dir_blocks = tree_dir_bytes(
            lib_root, system_plain_lba, system_plain_size,
            system_joliet_lba, system_joliet_size, date7)

    boot_plain_bytes = b""
    boot_joliet_bytes = b""
    if has_boot:
        boot_plain_records = [
            directory_record(boot_plain_lba, boot_plain_size, 2, b"\x00", date7),
            directory_record(system_plain_lba, system_plain_size, 2,
                             b"\x01", date7),
        ] + [
            directory_record(extent, size, 0, name, date7)
            for name, extent, size in boot_plain_names
        ]
        boot_joliet_records = [
            directory_record(boot_joliet_lba, boot_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(system_joliet_lba, system_joliet_size, 2,
                             b"\x00\x01", date7),
        ] + [
            directory_record(extent, size, 0, ucs2be(name), date7)
            for name, extent, size in boot_joliet_names
        ]
        boot_plain_bytes = pack_directory(boot_plain_records)
        boot_joliet_bytes = pack_directory(boot_joliet_records)
        if len(boot_plain_bytes) != boot_plain_size or \
           len(boot_joliet_bytes) != boot_joliet_size:
            raise ValueError("размер каталога /system/boot изменился при сборке")
    if len(system_plain_bytes) != system_plain_size or \
       len(system_joliet_bytes) != system_joliet_size:
        raise ValueError("размер каталога /system изменился при сборке")

    drv_plain_bytes = b""
    drv_joliet_bytes = b""
    drv_pkg_bytes = []
    if has_drv:
        drv_plain_records = [
            directory_record(drv_plain_lba, drv_plain_size, 2, b"\x00", date7),
            directory_record(system_plain_lba, system_plain_size, 2,
                             b"\x01", date7),
        ] + [
            directory_record(e["plain_lba"], e["plain_size"], 2,
                             e["plain_name"], date7)
            for e in drv_entries
        ]
        drv_joliet_records = [
            directory_record(drv_joliet_lba, drv_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(system_joliet_lba, system_joliet_size, 2,
                             b"\x00\x01", date7),
        ] + [
            directory_record(e["joliet_lba"], e["joliet_size"], 2,
                             ucs2be(e["name"]), date7)
            for e in drv_entries
        ]
        drv_plain_bytes = pack_directory(drv_plain_records)
        drv_joliet_bytes = pack_directory(drv_joliet_records)
        if len(drv_plain_bytes) != drv_plain_size or \
           len(drv_joliet_bytes) != drv_joliet_size:
            raise ValueError("размер каталога /system/drivers изменился при сборке")
        for e in drv_entries:
            pkg_plain_records = [
                directory_record(e["plain_lba"], e["plain_size"], 2,
                                 b"\x00", date7),
                directory_record(drv_plain_lba, drv_plain_size, 2,
                                 b"\x01", date7),
            ] + [
                directory_record(ext, len(data), 0, pname, date7)
                for _, pname, data, ext in e["files"]
            ]
            pkg_joliet_records = [
                directory_record(e["joliet_lba"], e["joliet_size"], 2,
                                 b"\x00\x00", date7),
                directory_record(drv_joliet_lba, drv_joliet_size, 2,
                                 b"\x00\x01", date7),
            ] + [
                directory_record(ext, len(data), 0, ucs2be(fname), date7)
                for fname, _, data, ext in e["files"]
            ]
            pb = pack_directory(pkg_plain_records)
            jb = pack_directory(pkg_joliet_records)
            if len(pb) != e["plain_size"] or len(jb) != e["joliet_size"]:
                raise ValueError("размер каталога пакета драйвера изменился при сборке")
            drv_pkg_bytes.append((e, pb, jb))

    fonts_plain_bytes = b""
    fonts_joliet_bytes = b""
    if has_fonts:
        fonts_plain_records = [
            directory_record(fonts_plain_lba, fonts_plain_size, 2,
                             b"\x00", date7),
            directory_record(system_plain_lba, system_plain_size, 2,
                             b"\x01", date7),
        ] + [
            directory_record(extent, len(data), 0, pname, date7)
            for (pname, data), extent in zip(font_plain_names, font_extents)
        ]
        fonts_joliet_records = [
            directory_record(fonts_joliet_lba, fonts_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(system_joliet_lba, system_joliet_size, 2,
                             b"\x00\x01", date7),
        ] + [
            directory_record(extent, len(data), 0, ucs2be(name), date7)
            for (name, data), extent in zip(font_joliet_names, font_extents)
        ]
        fonts_plain_bytes = pack_directory(fonts_plain_records)
        fonts_joliet_bytes = pack_directory(fonts_joliet_records)
        if len(fonts_plain_bytes) != fonts_plain_size or \
           len(fonts_joliet_bytes) != fonts_joliet_size:
            raise ValueError("размер каталога /system/fonts изменился при сборке")

    etc_plain_bytes = b""
    etc_joliet_bytes = b""
    etc_srv_plain_bytes = b""
    etc_srv_joliet_bytes = b""
    etc_menu_plain_bytes = b""
    etc_menu_joliet_bytes = b""
    if etc_start_menu:
        etc_menu_plain_records = [
            directory_record(etc_menu_plain_lba, etc_menu_plain_size, 2, b"\x00", date7),
            directory_record(etc_plain_lba, etc_plain_size, 2, b"\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, pname, date7)
            for _, pname, sdata, ext in etc_menu_entries
        ]
        etc_menu_joliet_records = [
            directory_record(etc_menu_joliet_lba, etc_menu_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(etc_joliet_lba, etc_joliet_size, 2,
                             b"\x00\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, ucs2be(sname), date7)
            for sname, _, sdata, ext in etc_menu_entries
        ]
        etc_menu_plain_bytes = pack_directory(etc_menu_plain_records)
        etc_menu_joliet_bytes = pack_directory(etc_menu_joliet_records)
        if len(etc_menu_plain_bytes) != etc_menu_plain_size or \
           len(etc_menu_joliet_bytes) != etc_menu_joliet_size:
            raise ValueError("размер каталога /etc/start_menu изменился при сборке")
    if etc_services:
        etc_srv_plain_records = [
            directory_record(etc_srv_plain_lba, etc_srv_plain_size, 2, b"\x00", date7),
            directory_record(etc_plain_lba, etc_plain_size, 2, b"\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, pname, date7)
            for _, pname, sdata, ext in etc_srv_entries
        ]
        etc_srv_joliet_records = [
            directory_record(etc_srv_joliet_lba, etc_srv_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(etc_joliet_lba, etc_joliet_size, 2,
                             b"\x00\x01", date7),
        ] + [
            directory_record(ext, len(sdata), 0, ucs2be(sname), date7)
            for sname, _, sdata, ext in etc_srv_entries
        ]
        etc_srv_plain_bytes = pack_directory(etc_srv_plain_records)
        etc_srv_joliet_bytes = pack_directory(etc_srv_joliet_records)
        if len(etc_srv_plain_bytes) != etc_srv_plain_size or \
           len(etc_srv_joliet_bytes) != etc_srv_joliet_size:
            raise ValueError("размер каталога /etc/services изменился при сборке")
    if has_etc:
        etc_plain_records = [
            directory_record(etc_plain_lba, etc_plain_size, 2, b"\x00", date7),
            directory_record(ROOT_DIR_SECTOR, SECTOR, 2, b"\x01", date7),
        ]
        etc_joliet_records = [
            directory_record(etc_joliet_lba, etc_joliet_size, 2,
                             b"\x00\x00", date7),
            directory_record(JOLIET_ROOT_DIR_SECTOR, SECTOR, 2,
                             b"\x00\x01", date7),
        ]
        if drivers_conf is not None:
            etc_plain_records.append(
                directory_record(conf_extent, len(drivers_conf), 0,
                                 etc_plain_name, date7))
            etc_joliet_records.append(
                directory_record(conf_extent, len(drivers_conf), 0,
                                 ucs2be(etc_joliet_name), date7))
        if etc_services:
            etc_plain_records.append(
                directory_record(etc_srv_plain_lba, etc_srv_plain_size, 2,
                                 b"SERVICES", date7))
            etc_joliet_records.append(
                directory_record(etc_srv_joliet_lba, etc_srv_joliet_size, 2,
                                 ucs2be("services"), date7))
        if etc_start_menu:
            etc_plain_records.append(
                directory_record(etc_menu_plain_lba, etc_menu_plain_size, 2,
                                 b"STARTMEN", date7))
            etc_joliet_records.append(
                directory_record(etc_menu_joliet_lba, etc_menu_joliet_size, 2,
                                 ucs2be("start_menu"), date7))
        for fname, pname, fdata, ext in etc_file_entries:
            etc_plain_records.append(
                directory_record(ext, len(fdata), 0, pname, date7))
            etc_joliet_records.append(
                directory_record(ext, len(fdata), 0, ucs2be(fname), date7))
        etc_plain_bytes = pack_directory(etc_plain_records)
        etc_joliet_bytes = pack_directory(etc_joliet_records)
        if len(etc_plain_bytes) != etc_plain_size or \
           len(etc_joliet_bytes) != etc_joliet_size:
            raise ValueError("размер каталога /etc изменился при сборке")

    image = bytearray(total_sectors * SECTOR)

    def put_sector(number, data):
        start = number * SECTOR
        image[start : start + len(data)] = data

    put_sector(
        PVD_SECTOR,
        volume_descriptor(total_sectors, volume_id, when, date7, 1,
                          ROOT_DIR_SECTOR, SECTOR, None,
                          PATH_TABLE_L_SECTOR, PATH_TABLE_M_SECTOR),
    )
    put_sector(BOOTREC_SECTOR, boot_record_descriptor())
    put_sector(
        SVD_SECTOR,
        volume_descriptor(total_sectors, volume_id, when, date7, 2,
                          JOLIET_ROOT_DIR_SECTOR, SECTOR, JOLIET_ESCAPE,
                          JOLIET_PATH_TABLE_L_SECTOR,
                          JOLIET_PATH_TABLE_M_SECTOR),
    )
    put_sector(TERMINATOR_SECTOR, terminator_descriptor())
    put_sector(PATH_TABLE_L_SECTOR, path_table(ROOT_DIR_SECTOR, big_endian=False))
    put_sector(PATH_TABLE_M_SECTOR, path_table(ROOT_DIR_SECTOR, big_endian=True))
    put_sector(JOLIET_PATH_TABLE_L_SECTOR,
               path_table(JOLIET_ROOT_DIR_SECTOR, big_endian=False))
    put_sector(JOLIET_PATH_TABLE_M_SECTOR,
               path_table(JOLIET_ROOT_DIR_SECTOR, big_endian=True))
    put_sector(ROOT_DIR_SECTOR, root_plain)
    put_sector(JOLIET_ROOT_DIR_SECTOR, root_joliet)
    put_sector(
        BOOT_CATALOG_SECTOR,
        boot_catalog(
            BOOT_IMAGE_SECTOR,
            len(boot_image),
            efi_lba,
            len(efi_image) if efi_image is not None else None,
        ),
    )
    patched = patched_boot_image(boot_image, kernel_lba, kernel_sectors,
                                 total_sectors)
    put_sector(BOOT_IMAGE_SECTOR, patched)
    put_sector(kernel_lba, kernel)
    put_sector(system_plain_lba, system_plain_bytes)
    put_sector(system_joliet_lba, system_joliet_bytes)
    if has_fonts:
        put_sector(fonts_plain_lba, fonts_plain_bytes)
        put_sector(fonts_joliet_lba, fonts_joliet_bytes)
        for (name, data), extent in zip(font_entries, font_extents):
            put_sector(extent, data)
    if drivers_conf is not None:
        put_sector(conf_extent, drivers_conf)
    if has_etc:
        put_sector(etc_plain_lba, etc_plain_bytes)
        put_sector(etc_joliet_lba, etc_joliet_bytes)
    if etc_services:
        put_sector(etc_srv_plain_lba, etc_srv_plain_bytes)
        put_sector(etc_srv_joliet_lba, etc_srv_joliet_bytes)
        for _, _, sdata, ext in etc_srv_entries:
            put_sector(ext, sdata)
    if etc_start_menu:
        put_sector(etc_menu_plain_lba, etc_menu_plain_bytes)
        put_sector(etc_menu_joliet_lba, etc_menu_joliet_bytes)
        for _, _, sdata, ext in etc_menu_entries:
            put_sector(ext, sdata)
    for _, _, fdata, ext in etc_file_entries:
        put_sector(ext, fdata)
    if has_boot:
        put_sector(boot_plain_lba, boot_plain_bytes)
        put_sector(boot_joliet_lba, boot_joliet_bytes)
    for bname, bdata, ext in boot_file_entries:
        put_sector(ext, bdata)
    if has_drv:
        put_sector(drv_plain_lba, drv_plain_bytes)
        put_sector(drv_joliet_lba, drv_joliet_bytes)
        for e, pb, jb in drv_pkg_bytes:
            put_sector(e["plain_lba"], pb)
            put_sector(e["joliet_lba"], jb)
            for _, _, data, ext in e["files"]:
                put_sector(ext, data)
    if has_res:
        for node, plain_bytes, joliet_bytes in resources_dir_blocks:
            put_sector(node["plain_lba"], plain_bytes)
            put_sector(node["joliet_lba"], joliet_bytes)
            for entry in node["entries"]:
                if entry["kind"] == "file":
                    put_sector(entry["extent"], entry["data"])
    for blocks in (bin_dir_blocks, services_dir_blocks, include_dir_blocks,
                   src_dir_blocks, lib_dir_blocks):
        for node, plain_bytes, joliet_bytes in blocks:
            put_sector(node["plain_lba"], plain_bytes)
            put_sector(node["joliet_lba"], joliet_bytes)
            for entry in node["entries"]:
                if entry["kind"] == "file":
                    put_sector(entry["extent"], entry["data"])
    if has_programs:
        put_sector(plain_dir_lba, plain_prog_bytes)
        put_sector(joliet_dir_lba, joliet_prog_bytes)
        for (_, data, _), extent in zip(app_entries, data_extents):
            put_sector(extent, data)
    if efi_image is not None:
        put_sector(efi_lba, efi_image)
    return bytes(image)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Собрать загрузочный BIOS/UEFI ISO (El Torito/Joliet) "
                    "из kernel.bin, boot-образа и программ"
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
    parser.add_argument(
        "--system-interpreter",
        default=None,
        help="ELF интерпретатора команд для /system/bin/deltaos_comand_line_interpretator.elf",
    )
    parser.add_argument(
        "--system-cmd",
        default=None,
        help="ELF cmd для /system/bin/cmd.elf",
    )
    parser.add_argument(
        "--system-wm",
        default=None,
        help="ELF WM для /system/bin/shell/meteorit-wm.elf",
    )
    parser.add_argument(
        "--system-shell-file",
        action="append",
        default=[],
        metavar="DEST=SRC",
        help="shell-компонент SRC в /system/bin/shell/DEST (можно повторять)",
    )
    parser.add_argument(
        "--system-desktop",
        default=None,
        help="ELF примера рабочего стола для /system/bin/env-desktop.elf",
    )
    parser.add_argument(
        "--system-init",
        default=None,
        help="ELF deltaInit для /system/bin/deltainit.elf",
    )
    parser.add_argument(
        "--system-driver",
        default=None,
        help="ELF delta-driver для /system/bin/delta-driver.elf",
    )
    parser.add_argument(
        "--system-log",
        default=None,
        help="ELF log_system для /system/bin/log_system.elf",
    )
    parser.add_argument(
        "--system-debug",
        default=None,
        help="ELF delta-debug для /system/bin/delta-debug.elf",
    )
    parser.add_argument(
        "--drivers-conf",
        default=None,
        help="конфигурация драйверов для /etc/drivers.conf",
    )
    parser.add_argument(
        "--etc-services-dir",
        default=None,
        help="каталог *.link сервисов для /etc/services",
    )
    parser.add_argument(
        "--etc-start-menu-dir",
        default=None,
        help="каталог *.link программ для /etc/start_menu",
    )
    parser.add_argument(
        "--etc-file",
        action="append",
        default=[],
        metavar="NAME=PATH",
        help="файл PATH в /etc/NAME (можно повторять)",
    )
    parser.add_argument(
        "--system-font",
        action="append",
        default=[],
        help="файл шрифта .dfnt для /system/fonts/<имя> (можно повторять)",
    )
    parser.add_argument(
        "--drivers-dir",
        default=None,
        help="каталог пакетов драйверов (подкаталоги с файлами) для /system/drivers",
    )
    parser.add_argument(
        "--compositor-dir",
        default=None,
        help="каталог файлов композитора (*.elf, *.dsys, *.drv) для /system/services/compositor",
    )
    parser.add_argument(
        "--meteorit-dir",
        default=None,
        help="каталог графической библиотеки (include/, src/, lib/) "
             "для /system/include|src/meteorit|lib",
    )
    parser.add_argument(
        "--system-audio-dir",
        default=None,
        help="каталог системных звуков для /system/resources/audio",
    )
    parser.add_argument("--system-icon-dir", default=None, help="каталог иконок для /system/resources/icons")
    parser.add_argument("--system-cursor-dir", default=None, help="каталог курсоров для /system/resources/cursor")
    parser.add_argument("--system-language-dir", default=None, help="каталог переводов для /system/resources/language")
    parser.add_argument(
        "--meteoritd-dir",
        default=None,
        help="каталог демона-композитора meteoritd для /system/services/meteoritd",
    )
    parser.add_argument(
        "--system-boot-file",
        action="append",
        default=[],
        metavar="DEST=SRC",
        help="файл загрузчика SRC в /system/boot/DEST (можно повторять)",
    )
    parser.add_argument(
        "--program",
        action="append",
        default=[],
        help="ELF-программа для /programs/<имя> (можно повторять)",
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
        system_interpreter = (
            Path(args.system_interpreter).read_bytes() if args.system_interpreter else None
        )
        system_cmd = (
            Path(args.system_cmd).read_bytes() if args.system_cmd else None
        )
        system_wm = (
            Path(args.system_wm).read_bytes() if args.system_wm else None
        )
        system_desktop = (
            Path(args.system_desktop).read_bytes() if args.system_desktop else None
        )
        system_init = (
            Path(args.system_init).read_bytes() if args.system_init else None
        )
        system_driver = (
            Path(args.system_driver).read_bytes() if args.system_driver else None
        )
        system_log = (
            Path(args.system_log).read_bytes() if args.system_log else None
        )
        system_debug = (
            Path(args.system_debug).read_bytes() if args.system_debug else None
        )
        drivers_conf = (
            Path(args.drivers_conf).read_bytes() if args.drivers_conf else None
        )
        etc_services = []
        if args.etc_services_dir:
            srv_root = Path(args.etc_services_dir)
            if not srv_root.is_dir():
                return fail(f"--etc-services-dir: нет каталога {srv_root}")
            for f in sorted(p for p in srv_root.iterdir()
                            if p.is_file() and p.name.endswith(".link")):
                etc_services.append((f.name, f.read_bytes()))
        etc_start_menu = []
        if args.etc_start_menu_dir:
            menu_root = Path(args.etc_start_menu_dir)
            if not menu_root.is_dir():
                return fail(f"--etc-start-menu-dir: нет каталога {menu_root}")
            for f in sorted(p for p in menu_root.iterdir()
                            if p.is_file() and p.name.endswith(".link")):
                etc_start_menu.append((f.name, f.read_bytes()))
        etc_files = []
        for spec in args.etc_file:
            if "=" not in spec:
                return fail(f"--etc-file: ожидается NAME=PATH, получено {spec!r}")
            fname, fpath = spec.split("=", 1)
            etc_files.append((fname, Path(fpath).read_bytes()))
        system_fonts = []
        for font_path in args.system_font:
            path = Path(font_path)
            system_fonts.append((path.name, path.read_bytes()))
        audio_files = []
        if args.system_audio_dir:
            audio_root = Path(args.system_audio_dir)
            if not audio_root.is_dir():
                return fail(f"--system-audio-dir: нет каталога {audio_root}")
            for f in sorted(p for p in audio_root.rglob("*") if p.is_file()):
                rel = f.relative_to(audio_root).as_posix()
                if "/" not in rel:
                    rel = "default/" + rel
                audio_files.append((f"audio/{rel}", f.read_bytes()))
        icon_files = []
        if args.system_icon_dir:
            d = Path(args.system_icon_dir)
            if d.is_dir():
                for f in sorted(p for p in d.iterdir() if p.is_file()):
                    icon_files.append((f"icons/{f.name}", f.read_bytes()))
        cursor_files = []
        if args.system_cursor_dir:
            d = Path(args.system_cursor_dir)
            if d.is_dir():
                for f in sorted(p for p in d.rglob("*") if p.is_file()):
                    rel = f.relative_to(d).as_posix()
                    cursor_files.append((f"cursors/{rel}", f.read_bytes()))
        language_files = []
        if args.system_language_dir:
            d = Path(args.system_language_dir)
            if d.is_dir():
                for f in sorted(p for p in d.iterdir() if p.is_file()):
                    language_files.append((f"language/{f.name}", f.read_bytes()))
        resource_files = audio_files + icon_files + cursor_files + language_files
        for name, data in system_fonts:
            resource_files.append((f"fonts/{name}", data))
        system_boot_files = []
        for spec in args.system_boot_file:
            if "=" not in spec:
                return fail(f"--system-boot-file: ожидается DEST=SRC, получено {spec!r}")
            dest_name, src_path = spec.split("=", 1)
            if not dest_name or "/" in dest_name or "\\" in dest_name:
                return fail(f"--system-boot-file: недопустимое имя {dest_name!r}")
            system_boot_files.append((dest_name, Path(src_path).read_bytes()))
        system_shell_files = []
        for spec in args.system_shell_file:
            if "=" not in spec:
                return fail(f"--system-shell-file: ожидается DEST=SRC, получено {spec!r}")
            dest_name, src_path = spec.split("=", 1)
            if not dest_name or "/" in dest_name or "\\" in dest_name:
                return fail(f"--system-shell-file: недопустимое имя {dest_name!r}")
            system_shell_files.append((dest_name, Path(src_path).read_bytes()))
        driver_packages = []
        if args.drivers_dir:
            drivers_root = Path(args.drivers_dir)
            if not drivers_root.is_dir():
                return fail(f"--drivers-dir: нет каталога {drivers_root}")
            for pkg_dir in sorted(p for p in drivers_root.iterdir() if p.is_dir()):
                files = []
                for f in sorted(p for p in pkg_dir.iterdir() if p.is_file()):
                    if f.name == "package.stamp":
                        continue
                    files.append((f.name, f.read_bytes()))
                driver_packages.append((pkg_dir.name, files))
        compositor_files = []
        if args.compositor_dir:
            comp_root = Path(args.compositor_dir)
            if not comp_root.is_dir():
                return fail(f"--compositor-dir: нет каталога {comp_root}")
            for f in sorted(comp_root.iterdir()):
                if not f.is_file() or f.name == "package.stamp":
                    continue
                compositor_files.append((f.name, f.read_bytes()))
        meteoritd_files = []
        if args.meteoritd_dir:
            md_root = Path(args.meteoritd_dir)
            if not md_root.is_dir():
                return fail(f"--meteoritd-dir: нет каталога {md_root}")
            for f in sorted(p for p in md_root.rglob("*") if p.is_file()):
                if f.name == "package.stamp":
                    continue
                rel = f.relative_to(md_root).as_posix()
                meteoritd_files.append((rel, f.read_bytes()))
        graphics_files = []
        if args.meteorit_dir:
            gfx_root = Path(args.meteorit_dir)
            if not gfx_root.is_dir():
                return fail(f"--meteorit-dir: нет каталога {gfx_root}")
            for f in sorted(p for p in gfx_root.rglob("*") if p.is_file()):
                if f.name == "package.stamp":
                    continue
                rel = f.relative_to(gfx_root).as_posix()
                if rel.startswith(("include/", "src/", "lib/")):
                    graphics_files.append((rel, f.read_bytes()))
        programs = []
        for program_path in args.program:
            path = Path(program_path)
            name = path.name
            if name.startswith(("meteorit-", "meteorit_", "meteoritGL", "meteoritVulkan")):
                system_shell_files.append(("meteorit/" + name, path.read_bytes()))
            elif name.startswith("decoders-"):
                system_shell_files.append(("decoders/" + name, path.read_bytes()))
            elif name in ("notepad.elf", "filemanager.elf"):
                system_shell_files.append(("apps/" + name, path.read_bytes()))
            else:
                programs.append((name, path.read_bytes()))
    except OSError as exc:
        return fail(str(exc))

    try:
        iso = build_iso(kernel, boot_image, volume_id, efi_image, programs,
                        system_interpreter, system_cmd, system_wm, system_desktop,
                        system_init, system_driver, system_log, system_debug,
                        drivers_conf, etc_services, etc_start_menu, system_fonts, driver_packages,
                        system_boot_files, compositor_files, graphics_files,
                        audio_files, meteoritd_files, etc_files, resource_files,
                        system_shell_files)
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
        f"kernel LBA {KERNEL_SECTOR}, boot catalog LBA {BOOT_CATALOG_SECTOR}, "
        f"программ {len(programs)}"
        f"{', есть EFI-секция El Torito' if efi_image else ''})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
