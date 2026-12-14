#!/usr/bin/env python3
"""Headless QEMU test: read-only ISO9660 on a CD/DVD-ROM (ATAPI).

Two scenarios, both driven over QMP through the PS/2 shell:

1. Boot from the FAT32 HDD (index=0) with the boot ISO attached as a
   CD-ROM on the secondary master (index=2, logical drive 1):
   `lsblk` must report the unit as a cdrom with an ISO9660 volume,
   `ls 1:/` must list the ISO files (version suffixes stripped), and
   `touch 1:/NEW.TXT` must be refused as read-only.
2. Boot from the CD alone (`-boot order=d`, no HDD): the CD becomes
   the default drive, so a bare `ls` must list its files and writes
   must be refused too.

Run from any directory: python3 tests/test_cdrom_qemu.py
Only Python stdlib plus the tools `make iso` already needs are
required. QEMU and TIMEOUT_SCALE behave as in test_status_qemu.py,
whose QMP/Guest helpers are reused.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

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
    for name in (b"KERNEL.BIN", b"ISOBOOT.BIN", b"BOOT.CAT", b"EFI.IMG"):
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

        out = guest.type_command("ls 1:/")
        check_iso_listing(out, "ls 1:/")

        guest.type_command("cd 1:/")
        out = guest.type_command("pwd")
        check(out == b"1:/\n", f"pwd on the CD drive: {out!r}")
        out = guest.type_command("ls")
        check_iso_listing(out, "bare ls after cd 1:/")

        out = guest.type_command("touch 1:/NEW.TXT")
        check(b"Read-only" in out,
              f"touch on CD must be refused as read-only, got {out!r}")
        out = guest.type_command("mkdir 1:/NEWDIR")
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

        out = guest.type_command("touch NEW.TXT")
        check(b"Read-only" in out,
              f"touch on CD-only boot must be read-only, got {out!r}")
    finally:
        stop_guest(qmp, process)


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
