#!/usr/bin/env python3
"""QEMU test: logical ring1/ring2 classes for system/services/drivers (stage 4)."""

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


def wait_debug(path, patterns, seconds=20):
    until = time.monotonic() + seconds * SCALE
    data = b""
    while time.monotonic() < until:
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            data = b""
        if all(p.search(data) for p in patterns):
            return data
        time.sleep(0.05)
    raise AssertionError(
        f"debugcon patterns {patterns!r} missing; tail={data[-1500:]!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "serial.log"
    debug = directory / "debug.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-debugcon", f"file:{debug}",
               "-global", "isa-debugcon.iobase=0xE9",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT,
                                   stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            wait_debug(debug, [
                re.compile(rb"\[prog\] pid=1 start /system/bin/shell\.elf "
                           rb"ring=1 \(system\)"),
                re.compile(rb"\[prog\] pid=2 start /system/bin/delta-driver\.elf "
                           rb"ring=2 \(service\)"),
                re.compile(rb"\[prog\] pid=\d+ start /system/drivers/"
                           rb"drm-kms/drm-kms\.drv ring=2 \(service\)"),
                re.compile(rb"\[driverpkg\] found drm-kms .* ring=2 "),
            ])

            out = guest.type_command("/programs/debug/testmenu.elf proc")
            check(b"name=init ring=1" in out,
                  f"shell ring class missing: {out!r}")
            check(b"name=delta-driver.elf ring=2" in out,
                  f"service ring class missing: {out!r}")
            check(b"name=testmenu.elf ring=2" in out,
                  f"testmenu ring class missing: {out!r}")

            out = guest.type_command(
                "/programs/debug/testmenu.elf usrdrvtest")
            check(b"USERDRV TEST: PASS" in out and b"FAIL:" not in out,
                  f"usrdrvtest failed: {out!r}")

            out = guest.type_command(
                "/programs/debug/testmenu.elf schedtest")
            check(b"SCHED TEST: PASS" in out,
                  f"schedtest failed after ring tests: {out!r}")
            print("PASS: ring1/ring2 classification and driver policy",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-ring12-",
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
