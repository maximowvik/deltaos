#!/usr/bin/env python3
"""QEMU integration test for the built-in shell command set.

Checks the updated interactive shell:
  * help lists lsblk/lsusb/cp/mv/rename/dmesg and no longer lists acpi info;
  * `acpi info` is rejected as unknown;
  * `lsblk` reports the boot disk/partition and filesystem;
  * `lsusb` lists the QEMU USB keyboard;
  * cp/rename/mv work with files and directories (including destination dir);
  * `dmesg` prints the full boot log, boot self-test and program/file logs.

Runs QEMU with `-usb -device usb-kbd`, builds into a temporary directory and
uses only the Python standard library plus helpers from test_status_qemu.py.
"""

import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_status_qemu as T

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-usb", "-device", "usb-kbd",
               "-rtc", "base=2026-12-17T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=120)

            help_out = guest.type_command("help")
            for cmd in (b"lsblk", b"lsusb", b"cp SRC DST", b"mv SRC DST",
                        b"rename OLD NEW", b"dmesg"):
                check(cmd in help_out, f"help is missing {cmd!r}: {help_out!r}")
            check(b"acpi info" not in help_out,
                  f"acpi info is still listed in help: {help_out!r}")
            out = guest.type_command("acpi info")
            check(b"Unknown command: acpi info" in out,
                  f"acpi info should be removed: {out!r}")

            out = guest.type_command("lsblk")
            check(b"sda1" in out and b"exFAT" in out,
                  f"lsblk output is incomplete: {out!r}")

            out = guest.type_command("lsusb")
            check(b"Bus 001:" in out and b"keyboard" in out and
                  re.search(rb"ID [0-9a-f]{4}:[0-9a-f]{4}", out) is not None,
                  f"lsusb output is incomplete: {out!r}")

            check(guest.type_command("mkdir /shelltest") == b"",
                  "mkdir /shelltest failed")
            guest.type_command("cp /system/fonts/latin.dfnt /shelltest/a.bin")
            out = guest.type_command("ls /shelltest")
            check(b"[file] a.bin" in out, f"cp did not create a.bin: {out!r}")

            guest.type_command("rename /shelltest/a.bin /shelltest/b.bin")
            out = guest.type_command("ls /shelltest")
            check(b"[file] b.bin" in out and b"a.bin" not in out,
                  f"rename failed: {out!r}")

            guest.type_command("mv /shelltest/b.bin /shelltest/c.bin")
            out = guest.type_command("ls /shelltest")
            check(b"[file] c.bin" in out and b"b.bin" not in out,
                  f"mv failed: {out!r}")

            check(guest.type_command("mkdir /shelltest/sub") == b"",
                  "mkdir /shelltest/sub failed")
            guest.type_command("cp /shelltest/c.bin /shelltest/sub")
            out = guest.type_command("ls /shelltest/sub")
            check(b"[file] c.bin" in out,
                  f"cp into a directory failed: {out!r}")
            guest.type_command("mv /shelltest/c.bin /shelltest/sub")
            out = guest.type_command("ls /shelltest")
            check(b"c.bin" not in out, f"mv into a directory left source: {out!r}")

            # Run an ELF program so the log includes program lifecycle records.
            out = guest.type_command("/programs/fastfetch.elf")
            check(b"OS: DeltaOS" in out and b"CPU:" in out,
                  f"fastfetch program run failed: {out!r}")

            out = guest.type_command("dmesg")
            for needle in (b"[boot] DeltaOS",
                           b"=== DeltaOS Boot Self-Test ===",
                           b"BOOT SELF-TEST: PASS",
                           b"[prog] pid=1 start /system/bin/deltainit.elf",
                           b"start /system/bin/deltaos_comand_line_interpretator.elf",
                           b"[prog] pid=",
                           b"start /programs/fastfetch.elf",
                           b"exit name=fastfetch.elf",
                           b"[fs] cp",
                           b"[fs] rename",
                           b"[fs] mv"):
                check(needle in out,
                      f"dmesg missing {needle!r}: tail={out[-1600:]!r}")
            check(b"[boot] DeltaOS" in out and b"BOOT SELF-TEST: PASS" in out,
                  "dmesg does not contain the full boot log")
            print("PASS: shell commands, file operations and full dmesg",
                  flush=True)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-shellcmd-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
