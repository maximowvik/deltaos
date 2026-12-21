#!/usr/bin/env python3
"""Этап 1 Meteorit: эксклюзивный DRM-lease, запрет прямого доступа,
fence page_flip, FRAME_DONE и очередь DriverEvent (QEMU)."""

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
DISK_FAT_OFFSET = 2048 * 512
MARKER_PASS = b"METEORIT-LEASE: PASS"
MARKER_FAIL = b"METEORIT-LEASE: FAIL"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def install_test_session(disk):
    elf = ROOT / "programs" / "meteorit-lease-test.elf"
    check(elf.is_file(), f"test program missing: {elf}")
    tool = Path(disk).parent / "exfatfs"
    if not tool.is_file():
        tool = Path(disk).parent / "build" / "exfatfs"
    result = subprocess.run(
        [str(tool), "put", str(disk), str(DISK_FAT_OFFSET), str(elf),
         "/system/bin/shell.elf"], cwd=ROOT, stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        timeout=60 * SCALE)
    check(result.returncode == 0, f"exfatfs put failed: {result.stdout}")


def validate_log(data):
    check(MARKER_PASS in data and MARKER_FAIL not in data,
          f"lease test failed/missing: {data[-4000:]!r}")
    check(b"PANIC" not in data and b"BSOD" not in data and
          b"DELTAOS_BSOD" not in data,
          f"kernel panic/BSOD detected: {data[-4000:]!r}")
    check(b"FBPROBE: get=0 set=-1" in data,
          f"FB_GET/FB_SET denial for non-owner driver missing: {data[-4000:]!r}")
    for event in (b"deny_fb_map", b"deny_flip", b"deny_set_mode",
                  b"lease_denied", b"lease_acquire", b"lease_release",
                  b"lease_revoke", b"frame_done"):
        check(b"METEORIT_PERF op=driver_event driver=display event=" + event
              in data,
              f"display event {event!r} missing: {data[-4000:]!r}")
    check(re.search(rb"METEORIT_PERF op=driver_event driver=display "
                    rb"event=lease_acquire status=\d+", data) is not None,
          f"lease generation missing: {data[-4000:]!r}")
    check(re.search(rb"METEORIT_PERF op=driver_event driver=leasecrash "
                    rb"event=crash status=", data) is not None,
          f"crash DriverEvent missing: {data[-4000:]!r}")
    check(re.search(rb"METEORIT_PERF op=driver_event driver=leasecrash "
                    rb"event=restart status=", data) is not None,
          f"restart DriverEvent missing: {data[-4000:]!r}")
    check(re.search(rb"METEORIT_PERF op=driver_event driver=leasecrash "
                    rb"event=failed status=", data) is not None,
          f"failed DriverEvent missing: {data[-4000:]!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "stage1-qemu.img"
    shutil.copyfile(base, disk)
    install_test_session(disk)
    serial = directory / "serial-stage1.log"
    log = (directory / "qemu.log").open("wb")
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-serial", f"file:{serial}"]
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    try:
        until = time.monotonic() + 60 * SCALE
        data = b""
        while time.monotonic() < until:
            if serial.exists():
                data = serial.read_bytes()
                if MARKER_PASS in data or MARKER_FAIL in data:
                    # дождаться обработки выхода владельца lease (revoke)
                    deadline = time.monotonic() + 3 * SCALE
                    while time.monotonic() < deadline:
                        data = serial.read_bytes()
                        if b"event=lease_revoke" in data:
                            break
                        if process.poll() is not None:
                            break
                        time.sleep(0.1)
                    break
            if process.poll() is not None:
                break
            time.sleep(0.1)
        validate_log(data)
        print("PASS: Meteorit stage 1 DRM lease, fence, DriverEvent",
              flush=True)
        return data
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-meteorit-stage1-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
