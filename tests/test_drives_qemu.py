#!/usr/bin/env python3
"""Headless QEMU test: drive enumeration, partitions, NTFS and cfdisk.

Layout (logical drive numbering used by the shell):
  0  index=0 primary master  boot FAT32 disk (built by make)
  1  index=2 secondary master, MBR disk sdb with a FAT16 partition sdb1
     and (when mkntfs/ntfscp are available) an NTFS partition sdb2
  2  index=1 primary slave   whole-disk NTFS image (when tools exist)
  3  index=3 secondary slave blank disk for the cfdisk create/write test

Checks: `drives`/`lsblk` list all attached disks and partitions with
filesystem types and labels; `ls`/`cat`/`cd`/`pwd` work on FAT and on
read-only NTFS volumes addressed by disk names; NTFS writes are
refused; cfdisk can create a partition on the blank disk, write it
(confirmed), and the result is visible in `drives` and in the host
image's MBR afterwards.

Run from any directory: python3 tests/test_drives_qemu.py
Requires the same tools as test_fs_qemu.py plus, for the NTFS parts,
mkntfs/ntfscp from ntfs-3g (those checks are skipped when absent).
"""

import os
from pathlib import Path
import re
import shutil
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


def embed(partition_file, disk_file, start_sector):
    run(["dd", f"if={partition_file}", f"of={disk_file}", "bs=512",
         f"seek={start_sector}", "conv=notrunc", "status=none"])


def write_mbr(disk_file, partitions):
    """partitions: list of (slot_index0, start, count, type_byte)."""
    sector = bytearray(512)
    for slot, start, count, ptype in partitions:
        off = 446 + slot * 16
        sector[off + 0] = 0x00
        sector[off + 1:off + 4] = b"\xfe\xff\xff"
        sector[off + 4] = ptype
        sector[off + 5:off + 8] = b"\xfe\xff\xff"
        struct.pack_into("<I", sector, off + 8, start)
        struct.pack_into("<I", sector, off + 12, count)
    sector[510] = 0x55
    sector[511] = 0xAA
    with open(disk_file, "r+b") as f:
        f.write(sector)


def make_fat_partition(path, size_mb, label, files):
    run(["truncate", "-s", f"{size_mb}M", str(path)])
    run(["mkfs.fat", "-F", "16", "-n", label, str(path)])
    for host_file, guest_name in files:
        run(["mcopy", "-i", str(path), str(host_file), f"::{guest_name}"])


def make_ntfs_image(path, size_mb, label, files):
    """files: list of (host_file, guest_name). Returns False if tools missing."""
    if not (shutil.which("mkntfs") and shutil.which("ntfscp")):
        return False
    run(["truncate", "-s", f"{size_mb}M", str(path)])
    run(["mkntfs", "-F", "-Q", "-s", "512", "-c", "4096", "-L", label, str(path)])
    for host_file, guest_name in files:
        run(["ntfscp", "-m", str(path), str(host_file), guest_name])
    return True


def scenario(directory):
    build = directory / "build"
    run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT)
    boot = build / "simple_disk.img"
    check(boot.exists(), "boot image was not built")

    # Files seeded into the test volumes.
    fat_hello = directory / "fat-hello.txt"
    fat_hello.write_text("hello fat partition\n")
    ntfs_hello = directory / "ntfs-hello.txt"
    ntfs_hello.write_text("hello ntfs world\nsecond line\n")

    # Drive 1 (secondary master): MBR disk, FAT16 p1 + NTFS p2.
    multi = directory / "multi.img"
    run(["truncate", "-s", "96M", str(multi)])
    fat_part = directory / "fat16.img"
    make_fat_partition(fat_part, 16, "DATA1", [(fat_hello, "HELLO.TXT")])
    embed(fat_part, multi, 2048)
    partitions = [(0, 2048, 32768, 0x0E)]
    ntfs_part_file = directory / "ntfs-part.img"
    have_ntfs_part = make_ntfs_image(ntfs_part_file, 32, "NTFSPART",
                                     [(ntfs_hello, "hello.txt")])
    if have_ntfs_part:
        embed(ntfs_part_file, multi, 34816)
        partitions.append((1, 34816, 65536, 0x07))
    write_mbr(multi, partitions)

    # Drive 2 (primary slave): whole-disk NTFS.
    ntfs_disk = directory / "ntfs.img"
    have_ntfs_disk = make_ntfs_image(ntfs_disk, 64, "DELTAOSNTFS",
                                     [(ntfs_hello, "hello.txt")])

    # Drive 3 (secondary slave): blank disk for cfdisk.
    blank = directory / "blank.img"
    run(["truncate", "-s", "32M", str(blank)])
    ntfs_drive = "sdc"
    blank_drive = "sdd" if have_ntfs_disk else "sdc"

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    drives_args = ["-drive", f"file={boot},format=raw,if=ide,index=0",
                   "-drive", f"file={multi},format=raw,if=ide,index=2",
                   "-drive", f"file={blank},format=raw,if=ide,index=3"]
    if have_ntfs_disk:
        drives_args += ["-drive", f"file={ntfs_disk},format=raw,if=ide,index=1"]
    command = [T.QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               *drives_args,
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

        out = guest.type_command("drives")
        check(b"sda:" in out, f"drives missing sda: {out!r}")
        check(b"sdb:" in out, f"drives missing sdb: {out!r}")
        check(b"sdb1" in out and b"FAT16" in out,
              f"drives missing FAT partition sdb1: {out!r}")
        check(b"DATA1" in out, f"drives missing DATA1 label: {out!r}")
        if have_ntfs_disk:
            check(b"sdc:" in out and b"NTFS" in out,
                  f"drives missing NTFS disk sdc: {out!r}")
        out = guest.type_command("lsblk")
        check(b"NAME sdb:" in out and b"sdb1" in out,
              f"lsblk missing sdb/sdb1: {out!r}")

        # FAT partition addressing.
        out = guest.type_command("ls sdb1:/")
        check(b"HELLO.TXT" in out, f"ls sdb1:/ missing HELLO.TXT: {out!r}")
        out = guest.type_command("cat sdb1:/HELLO.TXT")
        check(b"hello fat partition" in out, f"cat on FAT partition: {out!r}")
        guest.type_command("cd sdb1:/")
        out = guest.type_command("pwd")
        check(out == b"sdb1:/\n", f"pwd on sdb1: {out!r}")
        guest.type_command("cd sda:/")

        # NTFS partition on the multi-partition disk.
        if have_ntfs_part:
            out = guest.type_command("cat sdb2:/hello.txt")
            check(b"hello ntfs world" in out and b"second line" in out,
                  f"cat on NTFS partition: {out!r}")

        # Whole-disk NTFS on the third disk: list, cat, cd, read-only writes.
        if have_ntfs_disk:
            out = guest.type_command("ls sdc:/")
            check(b"hello.txt" in out, f"ls sdc:/ (NTFS) missing hello.txt: {out!r}")
            check(b"$MFT" not in out, f"NTFS system files leaked: {out!r}")
            out = guest.type_command("cat sdc:/hello.txt")
            check(b"hello ntfs world\nsecond line\n" in out,
                  f"cat NTFS file: {out!r}")
            guest.type_command("cd sdc:/")
            out = guest.type_command("pwd")
            check(out == b"sdc:/\n", f"pwd on NTFS disk: {out!r}")
            out = guest.type_command("touch sdc:/NEW.TXT")
            check(b"Read-only" in out, f"NTFS write must be refused: {out!r}")
            guest.type_command("cd sda:/")

        # Make sure ./cfdisk.elf resolves through the current volume's
        # /programs fallback even when the NTFS checks above were skipped.
        guest.type_command("cd sda:/")

        # cfdisk on the blank drive 3, driven exactly like the Linux
        # original: n (new) -> ENTER accepts the default partition size,
        # W (write) -> type "yes" -> ENTER confirms, q quits.
        # Type the command line by hand: type_command would wait for the
        # next prompt, which only returns after cfdisk quits.
        for ch in f"./cfdisk.elf {blank_drive}":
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
        # The editor took the screen; keys now go to it.
        guest.wait_for(rb"cfdisk: ready ", seconds=30)
        time.sleep(0.2 * SCALE)
        guest.key("n")
        time.sleep(0.4 * SCALE)
        guest.key("ret")            # accept the default size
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
        out = guest.type_command("drives")
        expect_part = (blank_drive + "1").encode()
        check(expect_part in out and b"FAT32" in out,
              f"cfdisk-created partition {expect_part!r} not listed by drives: {out!r}")
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)

    # The cfdisk write must be visible in the blank disk's MBR.
    with open(blank, "rb") as f:
        sector = f.read(512)
    check(sector[510] == 0x55 and sector[511] == 0xAA, "blank disk has no MBR signature after cfdisk")
    check(sector[446 + 4] == 0x0C, f"cfdisk partition type 0x{sector[446+4]:02X}, expected 0x0C")
    start, count = struct.unpack_from("<II", sector, 446 + 8)
    check(start >= 1 and count > 0 and start + count <= 32 * 1024 * 1024 // 512,
          f"cfdisk partition extent start={start} count={count} is implausible")
    print("cfdisk MBR write verified on host image", flush=True)
    if not (have_ntfs_part and have_ntfs_disk):
        print("NOTE: mkntfs/ntfscp not found; NTFS checks were skipped", flush=True)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-drives-", dir=temp_base) as tmp:
            scenario(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: drives, partitions, NTFS and cfdisk in QEMU")
    return 0


if __name__ == "__main__":
    sys.exit(main())
