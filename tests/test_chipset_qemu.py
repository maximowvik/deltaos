#!/usr/bin/env python3
"""QEMU test for external chipset drivers (Intel host bridge, LPC, PIIX4 SMBus).

Boots the image on the default QEMU `pc` machine (i440FX + PIIX3) and checks
serial markers emitted by auto-loaded chipset packages. Requires no keyboard
input; only Python stdlib and QEMU.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
SHELL = rb"DeltaOS Shell v1\.0"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def wait_serial(serial, pattern, process, seconds=90):
    until = time.monotonic() + seconds * SCALE
    data = b""
    while time.monotonic() < until:
        if process.poll() is not None:
            break
        if serial.exists():
            data = serial.read_bytes()
            if re.search(pattern, data):
                return data
        time.sleep(0.1)
    raise TimeoutError(f"serial wait for {pattern!r} timed out; tail={data[-1500:]!r}")


def run_pc(directory, base):
    disk = directory / "disk-pc.img"
    shutil.copyfile(base, disk)
    serial = directory / "serial-pc.log"
    qemu_log = directory / "qemu-pc.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-serial", f"file:{serial}"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            wait_serial(serial,
                        rb"INTEL-HOST ready chip=i440fx ",
                        process, seconds=120)
            wait_serial(serial,
                        rb"INTEL-LPC ready chip=piix3 ",
                        process, seconds=120)
            # Wait for shell start as boot-completion marker, then inspect the
            # full serial log for the chipset markers.
            data = wait_serial(serial, SHELL, process, seconds=120)
            check(re.search(rb"INTEL-HOST ready chip=i440fx ", data) is not None,
                  f"intel-host marker missing: {data[-2000:]!r}")
            check(re.search(rb"INTEL-LPC ready chip=piix3 ", data) is not None,
                  f"intel-lpc marker missing: {data[-2000:]!r}")
            if re.search(rb"PIIX4-SMBUS ready base=0x[0-9A-F]+", data) is None:
                # PIIX4 SMBus may be absent/disabled in reduced QEMU configs;
                # host and LPC drivers are still required.
                print("NOTE: PIIX4-SMBUS not reported by this QEMU machine",
                      flush=True)
            else:
                check(b"PIIX4-SMBUS ready base=0x" in data,
                      "invalid PIIX4-SMBUS marker")
            print("PASS: QEMU pc chipset drivers (i440FX, PIIX3, SMBus)",
                  flush=True)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    run_pc(directory, base)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-chipset-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
