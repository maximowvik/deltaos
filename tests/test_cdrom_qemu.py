#!/usr/bin/env python3
"""Headless QEMU test: read-only ISO9660 on a CD/DVD-ROM (ATAPI).

Three scenarios, all driven over QMP through the PS/2 shell:

1. Boot from the FAT32 HDD (index=0) with the boot ISO attached as a
   CD-ROM on the secondary master (index=2, logical drive 1):
   `lsblk` must report the unit as a cdrom with an ISO9660 volume,
   `ls sr0:/` must list the ISO files (version suffixes stripped), and
   `touch sr0:/NEW.TXT` must be refused as read-only.
2. Boot from the CD alone (`-boot order=d`, no HDD): the CD becomes
   the default drive, so a bare `ls` must list its files and writes
   must be refused too.
3. Boot from the CD with a blank HDD attached (VirtualBox-like setup):
   the shell still defaults to the CD, but cfdisk must ignore the
   ATAPI drive, automatically open the hard disk and write a partition
   table there.

Run from any directory: python3 tests/test_cdrom_qemu.py
Only Python stdlib plus the tools `make iso` already needs are
required. QEMU and TIMEOUT_SCALE behave as in test_status_qemu.py,
whose QMP/Guest helpers are reused.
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


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def boot_guest(directory, qemu_args):
    directory.mkdir(parents=True, exist_ok=True)
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    command = [T.QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"] + qemu_args
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    qmp = T.QMP(qmp_path, process)
    guest = T.Guest(qmp, serial, process, directory)
    guest.wait_for(re.escape(T.PROMPT), seconds=60)
    return guest, qmp, process


def stop_guest(qmp, process):
    if qmp is not None:
        qmp.close()
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


def check_iso_listing(out, where):
    for name in (b"ISOBOOT.BIN", b"BOOT.CAT", b"EFI.IMG"):
        check(b"[file] " + name + b"\n" not in out,
              f"{where} must not list {name.decode()} in root, got {out!r}")
    check(b"[dir]  system\n" in out,
          f"{where} must list system directory, got {out!r}")


def check_iso_system_boot(out, where):
    for name in (b"BOOT.CAT", b"ISOBOOT.BIN", b"EFI.IMG",
                 b"BOOT.BIN", b"BOOTX64.EFI"):
        check(b"[file] " + name + b"\n" in out,
              f"{where} must list {name.decode()}, got {out!r}")


def scenario_hdd_boot(directory, boot_img, iso_img):
    guest, qmp, process = boot_guest(directory, [
        "-drive", f"file={boot_img},format=raw,if=ide,index=0",
        "-boot", "order=c",
        "-cdrom", str(iso_img),
    ])
    try:
        print("Booted from HDD with CD attached", flush=True)
        out = guest.type_command("lsblk")
        check(b"cdrom" in out, f"lsblk must mark the CD drive: {out!r}")
        check(b"ISO9660" in out, f"lsblk must report ISO9660: {out!r}")

        out = guest.type_command("ls sr0:/")
        check_iso_listing(out, "ls sr0:/")
        out = guest.type_command("ls sr0:/system")
        for name in (b"[file] KERNEL.BIN\n", b"[dir]  bin\n", b"[dir]  lib\n",
                     b"[dir]  services\n"):
            check(name in out, f"ISO /system missing {name!r}: {out!r}")
        out = guest.type_command("ls sr0:/system/bin")
        check(b"[file] deltaos_comand_line_interpretator.elf\n" in out,
              f"ISO /system/bin missing deltaos_comand_line_interpretator.elf: {out!r}")
        out = guest.type_command("ls sr0:/system/boot")
        check_iso_system_boot(out, "ls sr0:/system/boot")

        guest.type_command("cd sr0:/")
        out = guest.type_command("pwd")
        check(out == b"sr0:/\n", f"pwd on the CD drive: {out!r}")
        out = guest.type_command("ls")
        check_iso_listing(out, "bare ls after cd sr0:/")

        out = guest.type_command("touch sr0:/NEW.TXT")
        check(b"Read-only" in out,
              f"touch on CD must be refused as read-only, got {out!r}")
        out = guest.type_command("mkdir sr0:/NEWDIR")
        check(b"Read-only" in out,
              f"mkdir on CD must be refused as read-only, got {out!r}")
    finally:
        stop_guest(qmp, process)


def scenario_cd_boot(directory, iso_img):
    guest, qmp, process = boot_guest(directory, [
        "-cdrom", str(iso_img),
        "-boot", "order=d",
    ])
    try:
        print("Booted from CD alone", flush=True)
        out = guest.type_command("ls")
        check_iso_listing(out, "bare ls on CD-only boot (default drive)")
        out = guest.type_command("ls /system")
        for name in (b"[file] KERNEL.BIN\n", b"[dir]  bin\n", b"[dir]  lib\n",
                     b"[dir]  services\n"):
            check(name in out, f"CD-only /system missing {name!r}: {out!r}")
        out = guest.type_command("ls /system/bin")
        check(b"[file] deltaos_comand_line_interpretator.elf\n" in out,
              f"CD-only /system/bin missing deltaos_comand_line_interpretator.elf: {out!r}")
        out = guest.type_command("ls /system/boot")
        check_iso_system_boot(out, "CD-only /system/boot")

        out = guest.type_command("touch NEW.TXT")
        check(b"Read-only" in out,
              f"touch on CD-only boot must be read-only, got {out!r}")
    finally:
        stop_guest(qmp, process)


def scenario_cd_boot_with_hdd(directory, iso_img):
    """Boot from CD with a blank HDD attached (like VirtualBox: the
    default shell drive is the CD-ROM, but cfdisk must open the HDD)."""
    directory.mkdir(parents=True, exist_ok=True)
    blank = directory / "blank.img"
    with open(blank, "wb") as f:
        f.truncate(32 * 1024 * 1024)
    guest, qmp, process = boot_guest(directory, [
        "-cdrom", str(iso_img),
        "-drive", f"file={blank},format=raw,if=ide,index=0",
        "-boot", "order=d",
    ])
    try:
        print("Booted from CD with HDD attached", flush=True)
        out = guest.type_command("lsblk")
        check(b"cdrom" in out, f"lsblk missing cdrom: {out!r}")
        check(b"disk" in out, f"lsblk missing hard disk: {out!r}")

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
        # No chooser expected: the only hard disk is selected by default.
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
        check(b"sda1" in out,
              f"cfdisk did not create partition on HDD: {out!r}")
    finally:
        stop_guest(qmp, process)

    with open(blank, "rb") as f:
        sector = f.read(512)
    check(sector[510] == 0x55 and sector[511] == 0xAA,
          "Hdd MBR signature is missing after cfdisk on CD boot")
    check(sector[446 + 4] == 0x0C,
          f"HDD partition type 0x{sector[446 + 4]:02X}, expected 0x0C")
    start, count = struct.unpack_from("<II", sector, 446 + 8)
    check(start >= 1 and count > 0 and start + count <= 32 * 1024 * 1024 // 512,
          f"HDD partition extent start={start} count={count} is implausible")


def scenario(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all", "iso"], cwd=ROOT,
                   check=True, timeout=600 * SCALE, capture_output=True)
    boot = build / "simple_disk.img"
    iso = build / "deltaos.iso"
    check(boot.exists(), "boot image was not built")
    check(iso.exists(), "ISO image was not built")

    scenario_hdd_boot(directory / "hdd", boot, iso)
    scenario_cd_boot(directory / "cd", iso)
    scenario_cd_boot_with_hdd(directory / "cd-hdd", iso)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-cdrom-", dir=temp_base) as tmp:
            scenario(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: headless QEMU CD/DVD ISO9660 (listing, read-only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
