#!/usr/bin/env python3
"""Headless QEMU test: cfdisk detects, edits and writes GPT disks.

The boot disk is drive 0 and a blank GPT disk is attached as drive 3.
cfdisk is started without a drive argument, so it opens the disk chooser;
the test selects drive 3, creates a partition (n, ENTER), writes the GPT
(W, "yes", ENTER) and quits (q). The host image is then checked for valid
primary/backup GPT headers, entry CRCs and the new Linux filesystem entry.
"""

import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_status_qemu as T

ROOT = T.ROOT
SCALE = T.SCALE
SECTOR = 512

LINUX_FS_GUID = bytes([
    0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47,
    0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE5,
])


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(args, **kwargs):
    result = subprocess.run(args, capture_output=True, text=True,
                            timeout=120 * SCALE, **kwargs)
    check(result.returncode == 0,
          f"{' '.join(map(str, args[:3]))}... failed: {result.stderr.strip()}")
    return result


def make_gpt(path, total_sectors):
    """Create an empty but valid 128-entry GPT disk image."""
    image = bytearray(total_sectors * SECTOR)
    entries_lba = 2
    entry_count = 128
    entry_size = 128
    entries_bytes = entry_count * entry_size
    entries_secs = entries_bytes // SECTOR
    backup_lba = total_sectors - 1
    backup_entries_lba = backup_lba - entries_secs
    first_usable = entries_lba + entries_secs
    last_usable = backup_entries_lba - 1
    disk_guid = bytes.fromhex("11223344556677889900aabbccddeeff")
    entries = bytearray(entries_bytes)
    entries_crc = zlib.crc32(entries) & 0xFFFFFFFF

    def header(current, backup, entries_at):
        h = bytearray(SECTOR)
        h[0:8] = b"EFI PART"
        struct.pack_into("<I", h, 8, 0x00010000)
        struct.pack_into("<I", h, 12, 92)
        struct.pack_into("<Q", h, 24, current)
        struct.pack_into("<Q", h, 32, backup)
        struct.pack_into("<Q", h, 40, first_usable)
        struct.pack_into("<Q", h, 48, last_usable)
        h[56:72] = disk_guid
        struct.pack_into("<Q", h, 72, entries_at)
        struct.pack_into("<I", h, 80, entry_count)
        struct.pack_into("<I", h, 84, entry_size)
        struct.pack_into("<I", h, 88, entries_crc)
        struct.pack_into("<I", h, 16, 0)
        crc = zlib.crc32(bytes(h[:92])) & 0xFFFFFFFF
        struct.pack_into("<I", h, 16, crc)
        return h

    # Protective MBR.
    mbr = bytearray(SECTOR)
    off = 446
    mbr[off + 0] = 0x00
    mbr[off + 1:off + 4] = b"\x00\x02\x00"
    mbr[off + 4] = 0xEE
    mbr[off + 5:off + 8] = b"\xff\xff\xff"
    struct.pack_into("<I", mbr, off + 8, 1)
    struct.pack_into("<I", mbr, off + 12,
                     min(total_sectors - 1, 0xFFFFFFFF))
    mbr[510] = 0x55
    mbr[511] = 0xAA
    image[0:SECTOR] = mbr
    image[SECTOR:2 * SECTOR] = header(1, backup_lba, entries_lba)
    image[entries_lba * SECTOR:(entries_lba + entries_secs) * SECTOR] = entries
    image[backup_entries_lba * SECTOR:
          (backup_entries_lba + entries_secs) * SECTOR] = entries
    image[backup_lba * SECTOR:(backup_lba + 1) * SECTOR] = \
        header(backup_lba, 1, backup_entries_lba)
    Path(path).write_bytes(image)
    return {
        "total": total_sectors,
        "backup_lba": backup_lba,
        "backup_entries_lba": backup_entries_lba,
        "first_usable": first_usable,
        "last_usable": last_usable,
        "entries_lba": entries_lba,
        "entry_count": entry_count,
        "entry_size": entry_size,
    }


def read_gpt(path, info):
    with open(path, "rb") as f:
        data = f.read()
    sec = info["total"] * SECTOR
    check(len(data) == sec, f"GPT image size changed: {len(data)} != {sec}")
    mbr = data[:SECTOR]
    check(mbr[510] == 0x55 and mbr[511] == 0xAA,
          "protective MBR signature is missing")
    check(mbr[446 + 4] == 0xEE, "protective MBR type is not 0xEE")

    def parse_header(lba):
        h = data[lba * SECTOR:(lba + 1) * SECTOR]
        check(h[:8] == b"EFI PART", f"LBA {lba}: no EFI PART signature")
        hsize = struct.unpack_from("<I", h, 12)[0]
        check(92 <= hsize <= SECTOR, f"bad GPT header size {hsize}")
        stored = struct.unpack_from("<I", h, 16)[0]
        zeroed = bytearray(h[:hsize])
        zeroed[16:20] = b"\x00\x00\x00\x00"
        calc = zlib.crc32(bytes(zeroed)) & 0xFFFFFFFF
        check(stored == calc, f"LBA {lba}: GPT header CRC mismatch")
        current, backup = struct.unpack_from("<QQ", h, 24)
        entries_lba = struct.unpack_from("<Q", h, 72)[0]
        num, esz = struct.unpack_from("<II", h, 80)
        entries_crc = struct.unpack_from("<I", h, 88)[0]
        return current, backup, entries_lba, num, esz, entries_crc

    current, backup, entries_lba, num, esz, entries_crc = parse_header(1)
    check(current == 1 and backup == info["backup_lba"],
          "primary GPT current/backup LBA mismatch")
    check(entries_lba == info["entries_lba"] and num == 128 and esz == 128,
          "primary GPT entries geometry mismatch")
    entries = data[entries_lba * SECTOR:
                   entries_lba * SECTOR + num * esz]
    check(zlib.crc32(entries) & 0xFFFFFFFF == entries_crc,
          "primary GPT entries CRC mismatch")

    bcur, bback, bentries, bnum, besz, bcrc = parse_header(backup)
    check(bcur == backup and bback == 1,
          "backup GPT current/backup LBA mismatch")
    check(bentries == info["backup_entries_lba"] and bnum == 128 and
          besz == 128, "backup GPT entries geometry mismatch")
    bentries_data = data[bentries * SECTOR:
                         bentries * SECTOR + bnum * besz]
    check(zlib.crc32(bentries_data) & 0xFFFFFFFF == bcrc,
          "backup GPT entries CRC mismatch")
    check(bentries_data == entries,
          "backup GPT entries differ from primary entries")

    found = []
    for i in range(num):
        e = entries[i * esz:(i + 1) * esz]
        if e[:16] == b"\x00" * 16:
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        found.append((i + 1, e[:16], first, last))
    check(len(found) == 1, f"expected one GPT partition, found {found!r}")
    slot, guid, first, last = found[0]
    check(guid == LINUX_FS_GUID, f"GPT partition type GUID mismatch: {guid.hex()}")
    check(first >= info["first_usable"] and last <= info["last_usable"],
          f"GPT partition {first}..{last} outside usable range")
    check(last >= first, "GPT partition has negative size")
    name = entries[(slot - 1) * esz + 56:slot * esz].decode(
        "utf-16-le", errors="ignore").split("\x00", 1)[0]
    check(name == "Linux filesystem", f"GPT partition name: {name!r}")
    return slot, first, last


def scenario(directory):
    build = directory / "build"
    run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT)
    boot = build / "simple_disk.img"
    check(boot.exists(), "boot image was not built")

    gpt_path = directory / "gpt.img"
    info = make_gpt(gpt_path, 32 * 1024 * 1024 // SECTOR)

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    command = [T.QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={boot},format=raw,if=ide,index=0",
               "-drive", f"file={gpt_path},format=raw,if=ide,index=3",
               "-boot", "order=c",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(re.escape(T.PROMPT), seconds=60)
        print("Booted and reached shell", flush=True)

        for ch in "./cfdisk.elf":
            if ch == ".":
                guest.key("dot")
            elif ch == "/":
                guest.key("slash")
            else:
                guest.key(ch)
            guest.wait_for(re.escape(ch.encode()))
            time.sleep(0.09 * SCALE)
        guest.key("ret")
        guest.wait_for(b"\n")
        # Disk chooser: drive 0 is selected initially, move to drive 3.
        guest.wait_for(rb"cfdisk: chooser\n", seconds=30)
        time.sleep(0.2 * SCALE)
        guest.key("down")
        time.sleep(0.25 * SCALE)
        guest.key("ret")
        # GPT editor: New -> default size -> Write -> yes -> Quit.
        guest.wait_for(rb"cfdisk: ready ", seconds=30)
        time.sleep(0.2 * SCALE)
        guest.key("n")
        time.sleep(0.4 * SCALE)
        guest.key("ret")
        time.sleep(0.4 * SCALE)
        guest.key("w", shifted=True)
        time.sleep(0.4 * SCALE)
        for ch in "yes":
            guest.key(ch)
            time.sleep(0.15 * SCALE)
        guest.key("ret")
        time.sleep(0.5 * SCALE)
        guest.key("q")
        guest.wait_for(re.escape(T.PROMPT), seconds=30)
        time.sleep(0.2 * SCALE)

        out = guest.type_command("drives")
        check(b"sdb1" in out, f"GPT-created partition not listed: {out!r}")
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)

    slot, first, last = read_gpt(gpt_path, info)
    print(f"GPT write verified on host image (partition {slot}, "
          f"sectors {first}..{last})", flush=True)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-gpt-", dir=temp_base) as tmp:
            scenario(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: cfdisk GPT edit/write and disk chooser in QEMU")
    return 0


if __name__ == "__main__":
    sys.exit(main())
