#!/usr/bin/env python3
"""External ACPI/AML driver integration test in QEMU.

Builds one disk image and boots it once.  Checks that:
  * the external package acpi is auto-loaded by delta-driver;
  * the driver discovers ACPI tables and evaluates DSDT/SSDT AML
    (namespaces, objects, methods, _S5/_S3);
  * it claims ACPI power-management state in the kernel (dmesg marker);
  * the package is reported RUNNING by testmenu drivers;
  * ACPI power-button shutdown (QMP system_powerdown) still powers off.

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py.  Run from any directory:
python3 tests/test_acpi_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
"""

import os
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


def stop_vm(process, qmp, log):
    try:
        if qmp is not None:
            qmp.close()
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "acpi.serial.log"
    qmp_path = directory / "acpi.qmp.sock"
    qemu_log = directory / "acpi.qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-19T15:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT,
                                   stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)
            data = serial.read_bytes()
            for marker in (
                    b"DELTA-DRIVER: loaded acpi",
                    b"ACPI-DRV: tables=",
                    b"ACPI-DRV: PM1a_CNT=",
                    b"ACPI-DRV: objects=",
                    b"ACPI-DRV: methods=",
                    b"ACPI-DRV: _S5 a=",
                    b"ACPI-DRV: _S3 a=",
                    b"ACPI-DRV: mode=1",
                    b"ACPI-DRV: claimed",
                    b"ACPI-DRV: ready"):
                check(marker in data,
                      f"ACPI driver marker missing {marker!r}: {data[-2500:]!r}")

            out = guest.type_command("/programs/debug/testmenu.elf drivers")
            check(b"acpi 1.0.0" in out and b"state=RUNNING" in out,
                  f"external acpi driver not RUNNING: {out!r}")
            check(b"DRIVERS: count=21" in out,
                  f"system package count mismatch: {out!r}")
            dmesg = guest.type_command("/programs/debug/testmenu.elf dmesg")
            check(b"external driver claimed" in dmesg,
                  f"kernel did not record ACPI claim: {dmesg!r}")

            qmp.command("system_powerdown")
            deadline = time.monotonic() + 15 * SCALE
            marker = b"DELTAOS_ACPI: power button -> poweroff"
            while time.monotonic() < deadline:
                data = serial.read_bytes()
                if marker in data and process.poll() is not None:
                    break
                if process.poll() is not None and marker not in data:
                    break
                time.sleep(0.05)
            data = serial.read_bytes()
            check(marker in data,
                  f"ACPI powerdown marker missing: {data[-1500:]!r}")
            check(process.poll() is not None,
                  "QEMU did not power off after ACPI power button event")
            print("PASS: external ACPI/AML driver, kernel claim and powerdown",
                  flush=True)
        finally:
            stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-acpi-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()
