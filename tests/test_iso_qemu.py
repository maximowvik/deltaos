#!/usr/bin/env python3
"""ISO-образ собирается из любого каталога и загружается в QEMU с CD-ROM.

Проверяем по пути пользователя, а не внутренности генератора:
  * ``make -f <repo>/Makefile iso`` из временного каталога создаёт ISO;
  * в ISO есть загрузочный дескриптор El Torito с валидной контрольной
    суммой и файл KERNEL.BIN;1, байты которого совпадают с собранным ядром;
  * QEMU грузится с этого CD (``-boot order=d``) до приглашения shell
    и показывает графическую статус-панель, как HDD-загрузка;
  * проверяются две конфигурации: только CD и CD при подключённом пустом
    HDD (primary master — HDD, secondary master — CD, как в VirtualBox):
    томом по умолчанию должен остаться загрузочный CD, сводка показывает
    CD/DVD, а /programs доступен и программа запускается с CD.

Запуск из любого каталога: python3 tests/test_iso_qemu.py
"""

import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_status_qemu import ROOT, QEMU, SCALE, Guest, QMP, PROMPT, check, verify_bar

SECTOR = 2048


def descriptor(data, wanted_type):
    for sector in range(16, 64):
        record = data[sector * SECTOR : (sector + 1) * SECTOR]
        if len(record) < SECTOR:
            return None
        if record[0] == wanted_type and record[1:6] == b"CD001":
            return record
    return None


def iter_directory(data, extent, size):
    base = extent * SECTOR
    directory = data[base : base + size]
    offset = 0
    while offset < len(directory):
        record_len = directory[offset]
        if record_len == 0:
            offset = ((offset // SECTOR) + 1) * SECTOR
            continue
        record = directory[offset : offset + record_len]
        if len(record) < 33:
            break
        name_len = record[32]
        name = record[33 : 33 + name_len]
        record_extent = struct.unpack_from("<I", record, 2)[0]
        record_size = struct.unpack_from("<I", record, 10)[0]
        flags = record[25]
        yield name, record_extent, record_size, flags
        offset += record_len


def decode_plain(name):
    if name == b"\x00":
        return "."
    if name == b"\x01":
        return ".."
    text = name.split(b";", 1)[0].decode("ascii", "replace")
    if text.endswith("."):
        text = text[:-1]
    return text


def decode_joliet(name):
    if name == b"\x00\x00":
        return "."
    if name == b"\x00\x01":
        return ".."
    try:
        return name.decode("utf-16-be")
    except UnicodeDecodeError:
        return "?"


def check_iso_structure(iso_path, kernel_path):
    data = iso_path.read_bytes()
    check(len(data) % SECTOR == 0 and len(data) > 0, "ISO size is not a whole number of sectors")

    boot_record = descriptor(data, 0)
    check(boot_record is not None, "no El Torito boot record descriptor")
    check(
        boot_record[7:39].rstrip(b"\x00") == b"EL TORITO SPECIFICATION",
        "boot record does not identify El Torito",
    )
    catalog_lba = struct.unpack_from("<I", boot_record, 71)[0]
    catalog = data[catalog_lba * SECTOR : (catalog_lba + 1) * SECTOR]
    check(len(catalog) == SECTOR, "boot catalog sector out of range")
    check(
        sum(struct.unpack("<16H", catalog[:32])) & 0xFFFF == 0
        and catalog[30:32] == b"\x55\xaa",
        "El Torito validation entry checksum/signature invalid",
    )
    entry = catalog[32:64]
    check(entry[0] == 0x88 and entry[1] == 0, "default boot entry is not bootable/no-emulation")
    check(struct.unpack_from("<H", entry, 6)[0] > 0, "default boot entry loads zero sectors")
    boot_lba = struct.unpack_from("<I", entry, 8)[0]
    check(data[boot_lba * SECTOR] != 0, "boot image extent is empty")

    pvd = descriptor(data, 1)
    check(pvd is not None, "no primary volume descriptor")
    root_extent = struct.unpack_from("<I", pvd, 156 + 2)[0]
    root_size = struct.unpack_from("<I", pvd, 156 + 10)[0]
    root_records = list(iter_directory(data, root_extent, root_size))
    kernel = None
    programs = None
    system = None
    for name, extent, size, flags in root_records:
        if (flags & 2) and decode_plain(name) == "SYSTEM":
            system = (extent, size)
        if (flags & 2) and decode_plain(name) == "PROGRAMS":
            programs = (extent, size)
    check(system is not None, "SYSTEM directory not found in ISO root directory")
    check(programs is not None, "PROGRAMS directory not found in ISO root directory")
    system_entries = {decode_plain(name): (extent, size, flags)
                      for name, extent, size, flags in iter_directory(data, *system)}
    check("KERNEL.BIN" in system_entries,
          f"plain /system lacks KERNEL.BIN: {sorted(system_entries)!r}")
    check("SHELL.ELF" in system_entries,
          f"plain /system lacks SHELL.ELF: {sorted(system_entries)!r}")
    check("BOOT" in system_entries and (system_entries["BOOT"][2] & 2) != 0,
          f"plain /system lacks BOOT directory: {sorted(system_entries)!r}")
    check("DRIVERS" in system_entries and (system_entries["DRIVERS"][2] & 2) != 0,
          f"plain /system lacks DRIVERS directory: {sorted(system_entries)!r}")
    check("METEORIT" in system_entries and (system_entries["METEORIT"][2] & 2) != 0,
          f"plain /system lacks GRAPHICS directory: {sorted(system_entries)!r}")
    gfx_extent, gfx_size, _gfx_flags = system_entries["METEORIT"]
    gfx_entries = {decode_plain(name): (extent, size, flags)
                   for name, extent, size, flags in iter_directory(data, gfx_extent, gfx_size)}
    check({"README.MD", "INCLUDE", "SRC", "LIB"}.issubset(gfx_entries.keys()),
          f"plain /system/meteorit incomplete: {sorted(gfx_entries)!r}")
    gl_extent, gl_size, gl_flags = gfx_entries["INCLUDE"]
    check((gl_flags & 2) != 0, "plain /system/meteorit/INCLUDE is not a directory")
    gl_entries = {decode_plain(name): (extent, size, flags)
                  for name, extent, size, flags in iter_directory(data, gl_extent, gl_size)}
    check("GL" in gl_entries and (gl_entries["GL"][2] & 2) != 0,
          f"plain /system/meteorit/include lacks GL dir: {sorted(gl_entries)!r}")
    gls_extent, gls_size, _ = gl_entries["GL"]
    gls_entries = {decode_plain(name)
                   for name, _, _, _ in iter_directory(data, gls_extent, gls_size)}
    check({"GL.H", "GLU.H", "DGL.H"}.issubset(gls_entries),
          f"plain /system/meteorit/include/GL incomplete: {sorted(gls_entries)!r}")
    boot_extent, boot_size, _boot_flags = system_entries["BOOT"]
    boot_entries = {decode_plain(name): (extent, size, flags)
                    for name, extent, size, flags in iter_directory(data, boot_extent, boot_size)}
    for boot_name in ("BOOT.CAT", "ISOBOOT.BIN", "EFI.IMG", "BOOT.BIN", "BOOTX64.EFI"):
        check(boot_name in boot_entries,
              f"plain /system/boot lacks {boot_name}: {sorted(boot_entries)!r}")
    extent, size, _flags = system_entries["KERNEL.BIN"]
    kernel = data[extent * SECTOR : extent * SECTOR + size]
    check(kernel == kernel_path.read_bytes(), "KERNEL.BIN in ISO /system differs from built kernel")
    plain_entries = {decode_plain(name): (extent, size, flags)
                     for name, extent, size, flags in iter_directory(data, *programs)}
    check("DEBUG" in plain_entries,
          f"plain /programs lacks debug: {sorted(plain_entries)!r}")
    dbg_extent, dbg_size, dbg_flags = plain_entries["DEBUG"]
    check((dbg_flags & 2) != 0, "plain /programs/DEBUG is not a directory")
    plain_debug_names = {decode_plain(name)
                         for name, _, _, _ in iter_directory(data, dbg_extent, dbg_size)}
    check("TESTMENU.ELF" in plain_debug_names,
          f"plain /programs/debug lacks testmenu: {sorted(plain_debug_names)!r}")

    svd = descriptor(data, 2)
    check(svd is not None and svd[88:91] == b"%/E",
          "no Joliet supplementary volume descriptor")
    joliet_extent = struct.unpack_from("<I", svd, 156 + 2)[0]
    joliet_size = struct.unpack_from("<I", svd, 156 + 10)[0]
    joliet_programs = None
    joliet_system = None
    for name, extent, size, flags in iter_directory(data, joliet_extent, joliet_size):
        if (flags & 2) and decode_joliet(name) == "programs":
            joliet_programs = (extent, size)
        if (flags & 2) and decode_joliet(name) == "system":
            joliet_system = (extent, size)
    check(joliet_programs is not None,
          "programs directory not found in Joliet root directory")
    check(joliet_system is not None,
          "system directory not found in Joliet root directory")
    joliet_system_entries = {decode_joliet(name): (extent, size, flags)
                             for name, extent, size, flags in iter_directory(data, *joliet_system)}
    check({"KERNEL.BIN", "shell.elf"}.issubset(joliet_system_entries.keys()),
          f"Joliet /system lacks KERNEL.BIN/shell.elf: {sorted(joliet_system_entries)!r}")
    for dir_name in ("boot", "drivers", "meteorit"):
        check(dir_name in joliet_system_entries and (joliet_system_entries[dir_name][2] & 2) != 0,
              f"Joliet /system lacks {dir_name} dir: {sorted(joliet_system_entries)!r}")
    jboot_extent, jboot_size, _ = joliet_system_entries["boot"]
    jboot_entries = {decode_joliet(name)
                     for name, _, _, _ in iter_directory(data, jboot_extent, jboot_size)}
    for boot_name in ("BOOT.CAT", "ISOBOOT.BIN", "EFI.IMG", "BOOT.BIN", "BOOTX64.EFI"):
        check(boot_name in jboot_entries,
              f"Joliet /system/boot lacks {boot_name}: {sorted(jboot_entries)!r}")
    jdrv_extent, jdrv_size, jdrv_flags = joliet_system_entries["drivers"]
    check((jdrv_flags & 2) != 0, "Joliet /system/drivers is not a directory")
    jdrv_names = {decode_joliet(name)
                  for name, _, _, _ in iter_directory(data, jdrv_extent, jdrv_size)}
    check({"usb-uhci", "qemu-vga"}.issubset(jdrv_names),
          f"Joliet /system/drivers lacks packages: {sorted(jdrv_names)!r}")
    jgfx_extent, jgfx_size, jgfx_flags = joliet_system_entries["meteorit"]
    check((jgfx_flags & 2) != 0, "Joliet /system/meteorit is not a directory")
    jgfx_entries = {decode_joliet(name): (extent, size, flags)
                    for name, extent, size, flags in iter_directory(data, jgfx_extent, jgfx_size)}
    check({"README.md", "include", "src", "lib"}.issubset(jgfx_entries.keys()),
          f"Joliet /system/meteorit incomplete: {sorted(jgfx_entries)!r}")
    jgl_extent, jgl_size, _ = jgfx_entries["include"]
    jgl_entries = {decode_joliet(name): (extent, size, flags)
                   for name, extent, size, flags in iter_directory(data, jgl_extent, jgl_size)}
    check("GL" in jgl_entries and (jgl_entries["GL"][2] & 2) != 0,
          f"Joliet /system/meteorit/include lacks GL: {sorted(jgl_entries)!r}")
    jgls_extent, jgls_size, _ = jgl_entries["GL"]
    jgls_names = {decode_joliet(name)
                  for name, _, _, _ in iter_directory(data, jgls_extent, jgls_size)}
    check({"gl.h", "glu.h", "dgl.h"}.issubset(jgls_names),
          f"Joliet /system/meteorit/include/GL incomplete: {sorted(jgls_names)!r}")
    jlib_extent, jlib_size, _ = jgfx_entries["lib"]
    jlib_names = {decode_joliet(name)
                  for name, _, _, _ in iter_directory(data, jlib_extent, jlib_size)}
    check("libGL.a" in jlib_names,
          f"Joliet /system/meteorit/lib lacks libGL.a: {sorted(jlib_names)!r}")
    joliet_entries = {decode_joliet(name): (extent, size, flags)
                      for name, extent, size, flags in iter_directory(data, *joliet_programs)}
    check("debug" in joliet_entries,
          f"Joliet /programs lacks debug: {sorted(joliet_entries)!r}")
    jdbg_extent, jdbg_size, jdbg_flags = joliet_entries["debug"]
    check((jdbg_flags & 2) != 0, "Joliet /programs/debug is not a directory")
    joliet_debug_names = {decode_joliet(name)
                          for name, _, _, _ in iter_directory(data, jdbg_extent, jdbg_size)}
    check("testmenu.elf" in joliet_debug_names,
          f"Joliet /programs/debug lacks testmenu: {sorted(joliet_debug_names)!r}")
    print("ISO structure: El Torito catalog, Joliet and /programs verified",
          flush=True)


def boot_iso(iso_path, directory, with_hdd=False, tag="cd"):
    serial = directory / f"serial-{tag}.log"
    qmp_path = directory / f"qmp-{tag}.sock"
    qemu_log = directory / f"qemu-{tag}.log"
    if with_hdd:
        # Как в VirtualBox: primary master — пустой HDD, secondary master —
        # CD/DVD с ISO. Ядро обязано выбрать загрузочный CD, а не HDD.
        hdd = directory / "blank-hdd.img"
        with hdd.open("wb") as f:
            f.truncate(16 * 1024 * 1024)
        drives = [
            "-drive", f"if=ide,index=0,format=raw,file={hdd}",
            "-drive", f"if=ide,index=2,media=cdrom,format=raw,readonly=on,file={iso_path}",
        ]
    else:
        drives = ["-cdrom", str(iso_path)]
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot", "-snapshot",
               *drives, "-boot", "order=d",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=directory, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = QMP(qmp_path, process)
            guest = Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)
            serial_data = serial.read_bytes() if serial.exists() else b""
            check(b"CD/DVD" in serial_data and b"no FAT volume" not in serial_data,
                  f"CD boot summary did not identify the CD volume: {serial_data[-800:]!r}")
            print(f"Booted ISO and reached shell ({tag})", flush=True)
            verify_bar(guest.screenshot(), f"iso-{tag}")
            print(f"ISO status bar verified ({tag})", flush=True)
            out = guest.type_command("ls")
            check(b"programs" in out.lower() and b"system" in out.lower(),
                  f"ISO root listing lacks programs/system dir: {out!r}")
            guest.type_command("cd system")
            out = guest.type_command("ls")
            check(b"kernel.bin" in out.lower() and b"shell.elf" in out.lower(),
                  f"ISO /system listing incomplete: {out!r}")
            check(b"boot" in out.lower() and b"drivers" in out.lower() and
                  b"meteorit" in out.lower(),
                  f"ISO /system listing lacks boot/drivers/graphics dirs: {out!r}")
            guest.type_command("cd meteorit")
            out = guest.type_command("ls")
            check(b"include" in out.lower() and b"src" in out.lower() and
                  b"lib" in out.lower() and b"readme" in out.lower(),
                  f"ISO /system/meteorit listing incomplete: {out!r}")
            guest.type_command("cd include")
            guest.type_command("cd GL")
            out = guest.type_command("ls")
            check(b"gl.h" in out.lower() and b"glu.h" in out.lower() and
                  b"dgl.h" in out.lower(),
                  f"ISO /system/meteorit/include/GL listing incomplete: {out!r}")
            guest.type_command("cd /system")
            guest.type_command("cd boot")
            out = guest.type_command("ls")
            check(b"boot.cat" in out.lower() and b"isoboot.bin" in out.lower() and
                  b"efi.img" in out.lower() and b"boot.bin" in out.lower(),
                  f"ISO /system/boot listing incomplete: {out!r}")
            guest.type_command("cd ..")
            guest.type_command("cd drivers")
            out = guest.type_command("ls")
            check(b"usb-uhci" in out.lower() and b"qemu-vga" in out.lower(),
                  f"ISO /system/drivers listing incomplete: {out!r}")
            guest.type_command("cd usb-uhci")
            out = guest.type_command("ls")
            check(b"driver_manifest.json" in out.lower() and
                  b"usb-uhci.drv" in out.lower(),
                  f"ISO /system/drivers/usb-uhci listing incomplete: {out!r}")
            guest.type_command("cd /programs")
            out = guest.type_command("ls")
            check(b"debug" in out.lower(),
                  f"ISO /programs listing incomplete: {out!r}")
            guest.type_command("cd debug")
            out = guest.type_command("ls")
            check(b"testmenu.elf" in out.lower(),
                  f"ISO /programs/debug listing incomplete: {out!r}")
            out = guest.type_command("./testmenu.elf deltafstest")
            check(b"DELTAFS TEST: PASS" in out and b"FAIL:" not in out,
                  f"running program from ISO failed: {out!r}")
            out = guest.type_command("./testmenu.elf posixtest")
            check(b"POSIX TEST: PASS" in out and b"FAIL:" not in out,
                  f"posixtest from read-only CD failed: {out!r}")
            print(f"Booted ISO ({tag}): /programs/debug accessible, testmenu deltafstest and posixtest ran from CD",
                  flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-1500:]!r}", file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-2000:]}", file=sys.stderr)
            raise
        finally:
            if qmp is not None:
                qmp.close()
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def run(directory):
    build = directory / "build"
    # Именно из чужого каталога и через абсолютный -f: make iso не должен
    # зависеть от текущего каталога оболочки.
    subprocess.run(["make", "-f", str(ROOT / "Makefile"), f"BUILD_DIR={build}", "iso"],
                   cwd=directory, check=True, timeout=420 * SCALE)
    iso = build / "deltaos.iso"
    check(iso.is_file(), f"ISO was not created at {iso}")
    check_iso_structure(iso, build / "kernel" / "kernel.bin")
    boot_iso(iso, directory, with_hdd=False, tag="cd-only")
    boot_iso(iso, directory, with_hdd=True, tag="cd-hdd")
    print("PASS: ISO boots from CD-ROM", flush=True)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-iso-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError, subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
