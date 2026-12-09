#!/usr/bin/env python3
"""ISO-образ собирается из любого каталога и загружается в QEMU с CD-ROM.

Проверяем по пути пользователя, а не внутренности генератора:
  * ``make -f <repo>/Makefile iso`` из временного каталога создаёт ISO;
  * в ISO есть загрузочный дескриптор El Torito с валидной контрольной
    суммой и файл KERNEL.BIN;1, байты которого совпадают с собранным ядром;
  * QEMU грузится с этого CD (``-boot order=d``) до приглашения shell
    и показывает графическую статус-панель, как HDD-загрузка.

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
    root = data[root_extent * SECTOR : root_extent * SECTOR + root_size]
    kernel = None
    offset = 0
    while offset < len(root):
        record_len = root[offset]
        if record_len == 0:
            break
        record = root[offset : offset + record_len]
        extent = struct.unpack_from("<I", record, 2)[0]
        size = struct.unpack_from("<I", record, 10)[0]
        file_id = record[33 : 33 + record[32]]
        if file_id == b"KERNEL.BIN;1":
            kernel = data[extent * SECTOR : extent * SECTOR + size]
            break
        offset += record_len
    check(kernel is not None, "KERNEL.BIN;1 not found in ISO root directory")
    check(kernel == kernel_path.read_bytes(), "KERNEL.BIN;1 in ISO differs from built kernel")
    print("ISO structure: El Torito catalog and KERNEL.BIN;1 verified", flush=True)


def boot_iso(iso_path, directory):
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot", "-snapshot",
               "-cdrom", str(iso_path), "-boot", "order=d",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=directory, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = QMP(qmp_path, process)
            guest = Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=60)
            print("Booted ISO and reached shell", flush=True)
            verify_bar(guest.screenshot(), "iso")
            print("ISO status bar verified", flush=True)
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
                   cwd=directory, check=True, timeout=180 * SCALE)
    iso = build / "deltaos.iso"
    check(iso.is_file(), f"ISO was not created at {iso}")
    check_iso_structure(iso, build / "kernel" / "kernel.bin")
    boot_iso(iso, directory)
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
