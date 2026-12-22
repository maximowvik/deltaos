#!/usr/bin/env python3
"""Headless QEMU test: in-system formatting (mkfs) and file creation.

Layout (logical drive numbering used by the shell):
  0  index=0 primary master   boot FAT32 disk (built by make)
  1  index=2 secondary master 128 MiB blank disk -> cfdisk -> exFAT
  3  index=3 secondary slave   64 MiB blank disk -> cfdisk -> FAT32

Checks: a partition created with cfdisk on a blank disk can be
formatted from inside DeltaOS (`mkfs -t exfat sdb1:`, `mkfs sdd1:` for
the FAT32 default, `mkfs -t deltafs sdc1:` on a third blank disk), the
volume is then recognised by `drives`, `cd` into it works and
files/directories can be created there (including a DeltaFS volume
with files, directories and removal); unknown filesystem types
(-t ntfs) and missing partitions are refused. The guest-written boot
sectors/superblocks are verified on the host images too.

Run from any directory: python3 tests/test_mkfs_qemu.py
"""

import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_status_qemu as T

ROOT = T.ROOT
SCALE = T.SCALE
SECTOR = 512


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(args, **kwargs):
    result = subprocess.run(args, capture_output=True, text=True,
                            timeout=120 * SCALE, **kwargs)
    check(result.returncode == 0,
          f"{' '.join(map(str, args[:3]))}... failed: {result.stderr.strip()}")
    return result


def cfdisk_create_partition(guest, disk):
    """Drive cfdisk like the Linux original: n -> ENTER (default size),
    W -> type "yes" -> ENTER, q quits back to the shell prompt."""
    for ch in f"./cfdisk.elf {disk}":
        if ch == " ":
            guest.key("spc")
        elif ch == ".":
            guest.key("dot")
        elif ch == "/":
            guest.key("slash")
        else:
            guest.key(ch)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.09 * SCALE)
    guest.key("ret")
    guest.wait_for(b"\n")
    # Wait for cfdisk to load the disk and draw the TUI before sending keys.
    guest.wait_for(rb"cfdisk: ready ", seconds=30)
    time.sleep(0.2 * SCALE)
    guest.key("n")
    time.sleep(0.4 * SCALE)
    guest.key("ret")            # accept the default partition size
    time.sleep(0.4 * SCALE)
    guest.key("w", shifted=True)  # W: write the partition table
    time.sleep(0.4 * SCALE)
    for ch in "yes":
        guest.key(ch)
        time.sleep(0.15 * SCALE)
    guest.key("ret")            # confirm with "yes"
    time.sleep(0.4 * SCALE)
    guest.key("q")
    guest.wait_for(re.escape(T.PROMPT), seconds=30)
    time.sleep(0.2 * SCALE)


def partition_boot_sector(image):
    with open(image, "rb") as f:
        mbr = f.read(SECTOR)
    check(mbr[510] == 0x55 and mbr[511] == 0xAA, f"{image}: no MBR signature")
    start, count = struct.unpack_from("<II", mbr, 446 + 8)
    check(start > 0 and count > 0, f"{image}: empty first partition")
    with open(image, "rb") as f:
        f.seek(start * SECTOR)
        return f.read(SECTOR)


def scenario(directory):
    build = directory / "build"
    run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT)
    boot = build / "simple_disk.img"
    check(boot.exists(), "boot image was not built")

    # Drive 1 (secondary master): 128 MiB blank, formatted exFAT below.
    exfat_disk = directory / "exfat.img"
    run(["truncate", "-s", "128M", str(exfat_disk)])
    # Drive 3 (secondary slave): 64 MiB blank, formatted FAT32 below.
    fat32_disk = directory / "fat32.img"
    run(["truncate", "-s", "64M", str(fat32_disk)])
    # Drive 2 (primary slave): 16 MiB blank, formatted DeltaFS below.
    deltafs_disk = directory / "deltafs.img"
    run(["truncate", "-s", "16M", str(deltafs_disk)])

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    command = [T.QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={boot},format=raw,if=ide,index=0",
               "-drive", f"file={deltafs_disk},format=raw,if=ide,index=1",
               "-drive", f"file={exfat_disk},format=raw,if=ide,index=2",
               "-drive", f"file={fat32_disk},format=raw,if=ide,index=3",
               "-boot", "order=c",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(re.escape(T.PROMPT), seconds=60)
        print("Booted and reached shell", flush=True)

        # Partition all three blank disks with cfdisk (no filesystem yet).
        cfdisk_create_partition(guest, "sdb")
        cfdisk_create_partition(guest, "sdc")
        cfdisk_create_partition(guest, "sdd")

        # Fresh partitions have no filesystem yet; lsblk marks them
        # unformatted and bare-name cd hints at mkfs.
        out = guest.type_command("lsblk")
        check(b"sdb1" in out and b"(unformatted)" in out,
              f"lsblk missing unformatted sdb1: {out!r}")
        out = guest.type_command("cd sdb1")
        check(b"No supported filesystem" in out and b"mkfs" in out,
              f"unformatted cd sdb1 hint missing: {out!r}")

        # Unsupported types and missing partitions are refused by name.
        out = guest.type_command("mkfs -t ntfs sdb1:")
        check(b"unsupported" in out, f"mkfs -t ntfs not refused: {out!r}")
        out = guest.type_command("mkfs sdb9:")
        check(b"no such partition" in out, f"mkfs sdb9: not refused: {out!r}")

        # Format drive 1's partition as exFAT, drive 3's as FAT32 (default),
        # drive 2's as DeltaFS (16 MiB partition -> capped to 8 MiB/2048 blocks).
        out = guest.type_command("mkfs -t exfat sdb1:")
        check(b"formatted as exFAT" in out, f"exFAT mkfs failed: {out!r}")
        out = guest.type_command("mkfs sdd1:")
        check(b"formatted as FAT32" in out, f"FAT32 mkfs failed: {out!r}")
        out = guest.type_command("mkfs -t deltafs sdc1:")
        check(b"formatted as DeltaFS" in out, f"DeltaFS mkfs failed: {out!r}")
        check(b"first 2048 blocks" in out,
              f"DeltaFS did not report 8 MiB truncation: {out!r}")

        out = guest.type_command("drives")
        check(b"sdb1" in out and b"exFAT" in out,
              f"drives missing exFAT volume sdb1: {out!r}")
        check(b"sdd1" in out and b"FAT32" in out,
              f"drives missing FAT32 volume sdd1: {out!r}")
        check(b"sdc1" in out and b"DeltaFS" in out,
              f"drives missing DeltaFS volume sdc1: {out!r}")

        # Move onto the exFAT disk with a bare canonical name and create
        # files/a directory there.
        guest.type_command("cd sdb1")
        out = guest.type_command("pwd")
        check(out == b"sdb1:/\n", f"pwd on exFAT volume: {out!r}")
        guest.type_command("touch HELLO.TXT")
        guest.type_command("mkdir DOCS")
        out = guest.type_command("ls")
        check(b"HELLO.TXT" in out, f"ls on exFAT missing HELLO.TXT: {out!r}")
        check(b"DOCS" in out, f"ls on exFAT missing DOCS dir: {out!r}")

        # Same on the FAT32 disk.
        guest.type_command("cd sdd1:/")
        out = guest.type_command("pwd")
        check(out == b"sdd1:/\n", f"pwd on FAT32 volume: {out!r}")
        guest.type_command("touch README.TXT")
        out = guest.type_command("ls")
        check(b"README.TXT" in out, f"ls on FAT32 missing README.TXT: {out!r}")

        # DeltaFS: cd, touch, mkdir, ls, rm and rm -rf through the DFS API.
        guest.type_command("cd sdc1:/")
        out = guest.type_command("pwd")
        check(out == b"sdc1:/\n", f"pwd on DeltaFS volume: {out!r}")
        out = guest.type_command("touch NOTE.TXT")
        check(b"No such" not in out and b"error" not in out.lower(),
              f"touch on DeltaFS failed: {out!r}")
        out = guest.type_command("mkdir DOCS")
        check(b"No such" not in out and b"error" not in out.lower(),
              f"mkdir on DeltaFS failed: {out!r}")
        out = guest.type_command("ls")
        check(b"NOTE.TXT" in out, f"ls on DeltaFS missing NOTE.TXT: {out!r}")
        check(b"DOCS" in out, f"ls on DeltaFS missing DOCS dir: {out!r}")
        out = guest.type_command("cat NOTE.TXT")
        check(b"No such" not in out and b"error" not in out.lower(),
              f"cat on DeltaFS empty file failed: {out!r}")

        # Prompt must include the current volume/directory.
        check(b"[sdc1:/] deltaos> " in (directory / "serial.log").read_bytes(),
              "shell prompt does not show current directory sdc1:/")

        # Launching nano while cwd is on DeltaFS must fall back to
        # /programs on the boot disk, and saving must write to sdc1.
        def send_raw(text):
            special = {" ": ("spc", False), ".": ("dot", False),
                       "/": ("slash", False)}
            for ch in text:
                if ch in special:
                    name, shifted = special[ch]
                else:
                    name, shifted = ch.lower(), ch.isupper()
                guest.key(name, shifted)
                guest.wait_for(re.escape(ch.encode()))
                time.sleep(0.09 * SCALE)
            guest.key("ret")

        send_raw("./nano.elf DZ.TXT")
        # TCG is slow: ELF loading + GNU nano startup takes ~4-5 s here.
        time.sleep(6.0 * SCALE)
        for ch in "hello":
            guest.key(ch)
            time.sleep(0.09 * SCALE)
        qmp.command("send-key", {"keys": [
            {"type": "qcode", "data": "ctrl"},
            {"type": "qcode", "data": "o"},
        ], "hold-time": 50})
        time.sleep(0.3 * SCALE)
        guest.key("ret")
        time.sleep(0.5 * SCALE)
        qmp.command("send-key", {"keys": [
            {"type": "qcode", "data": "ctrl"},
            {"type": "qcode", "data": "x"},
        ], "hold-time": 50})
        guest.wait_for(re.escape(T.PROMPT), seconds=30)
        time.sleep(0.2 * SCALE)
        out = guest.type_command("cat DZ.TXT")
        check(b"hello" in out,
              f"nano save on DeltaFS did not create DZ.TXT: {out!r}")
        check(b"exec: cannot run" not in (directory / "serial.log").read_bytes(),
              "ELF fallback from sdc1 failed for nano.elf")

        out = guest.type_command("rm DOCS")
        check(b"requires rm -rf" in out,
              f"rm of DeltaFS directory was not refused: {out!r}")
        guest.type_command("rm -rf DOCS")
        out = guest.type_command("ls")
        check(b"DOCS" not in out, f"rm -rf on DeltaFS did not remove DOCS: {out!r}")
        check(b"NOTE.TXT" in out, f"NOTE.TXT lost after rm -rf: {out!r}")
        guest.type_command("rm NOTE.TXT")
        out = guest.type_command("ls")
        check(b"NOTE.TXT" not in out,
              f"rm on DeltaFS did not remove NOTE.TXT: {out!r}")
        guest.type_command("cd sda:/")
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)

    # The guest-written boot sectors must identify the new filesystems,
    # and mkfs must have set the matching MBR partition type byte.
    with open(exfat_disk, "rb") as f:
        check(f.read(SECTOR)[446 + 4] == 0x07,
              "exFAT partition type byte is not 0x07")
    with open(fat32_disk, "rb") as f:
        check(f.read(SECTOR)[446 + 4] == 0x0C,
              "FAT32 partition type byte is not 0x0C")
    with open(deltafs_disk, "rb") as f:
        check(f.read(SECTOR)[446 + 4] == 0x83,
              "DeltaFS partition type byte is not 0x83")
    sector = partition_boot_sector(deltafs_disk)
    magic, version, block_size, total_blocks = struct.unpack_from(
        "<4sIII", sector, 0)
    check(magic == b"DFS1", f"DeltaFS superblock magic: {magic!r}")
    check(version == 0x100, f"DeltaFS superblock version: {version:#x}")
    check(block_size == 4096, f"DeltaFS block size: {block_size}")
    check(total_blocks == 2048,
          f"DeltaFS total_blocks should be capped to 2048, got {total_blocks}")
    sector = partition_boot_sector(exfat_disk)
    check(sector[3:11] == b"EXFAT   ",
          f"exFAT boot sector OEM field: {sector[3:11]!r}")
    sector = partition_boot_sector(fat32_disk)
    check(sector[82:90] == b"FAT32   ",
          f"FAT32 boot sector fstype field: {sector[82:90]!r}")
    print("mkfs boot sectors verified on host images", flush=True)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-mkfs-", dir=temp_base) as tmp:
            scenario(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: mkfs FAT32/exFAT/DeltaFS formatting and file creation in QEMU")
    return 0


if __name__ == "__main__":
    sys.exit(main())
