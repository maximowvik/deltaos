#!/usr/bin/env python3
"""USB UHCI + HID boot keyboard integration test.

Builds the disk image into a temporary directory, boots under QEMU with a
USB keyboard attached to the default PIIX3 UHCI controller, types the
shell command `usb` through the emulated keyboard and verifies:
  * the UHCI controller was found and the boot keyboard enumerated;
  * key events really arrived through the USB interrupt endpoint
    (the USB counters exclude PS/2 traffic).

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py. Run from any directory:
python3 tests/test_usb_keyboard_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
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
QEMU = os.environ.get("QEMU", "qemu-system-i386")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-usb", "-device", "usb-kbd",
               "-rtc", "base=2026-12-14T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT,
                                   stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            out = guest.type_command("usb")
            match = re.search(
                rb"USB: controllers=1 keyboard=yes reports=(\d+) keys=(\d+)",
                out)
            check(match is not None,
                  f"unexpected `usb` output (USB keyboard not detected): {out!r}")
            reports = int(match.group(1))
            keys = int(match.group(2))
            check(reports >= 1,
                  f"USB interrupt reports were not received: {out!r}")
            check(keys >= 4,
                  f"USB key events did not pass through the decoder: {out!r}")
            print("PASS: USB UHCI boot keyboard enumeration and input",
                  flush=True)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-usb-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()
