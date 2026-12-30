#!/usr/bin/env python3
"""Проверка BIOS-загрузки exFAT-образа DeltaOS в QEMU.

Сценарии:
  * раздел 0x07, boot sector exFAT и сигнатуры;
  * нормальная загрузка: exFAT смонтирован, deltaInit дошёл до shell;
  * отсутствует /system/boot/BOOT.BIN -> загрузчик сообщает ошибку exFAT;
  * отсутствует /system/KERNEL.BIN -> загрузчик сообщает ошибку exFAT.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
from test_status_qemu import ROOT, QEMU, SCALE, check

SECTOR = 512
PART_OFFSET = 2048 * SECTOR


def read_until(path, needles, seconds=20):
    until = time.monotonic() + seconds * SCALE
    data = b""
    while time.monotonic() < until:
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            data = b""
        if any(n in data for n in needles):
            return data
        time.sleep(0.05)
    raise AssertionError(f"timeout waiting {needles!r}; tail={data[-1200:]!r}")


def boot(disk, directory, tag, marker, serial_marker=False):
    serial = directory / f"{tag}.serial"
    debug = directory / f"{tag}.debug"
    log = directory / f"{tag}.qemu"
    cmd = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-display", "none",
           "-monitor", "none", "-no-reboot", "-serial", f"file:{serial}",
           "-debugcon", f"file:{debug}", "-global", "isa-debugcon.iobase=0xE9",
           "-drive", f"file={disk},format=raw,if=ide,index=0", "-boot", "order=c"]
    with log.open("wb") as lf:
        p = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=lf,
                             stderr=subprocess.STDOUT)
        try:
            read_until(serial if serial_marker else debug, [marker], seconds=30)
        finally:
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
    print(f"PASS: {tag}: {marker.decode(errors='replace')}", flush=True)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=180 * SCALE, capture_output=True)
    disk = build / "simple_disk.img"
    exfatfs = build / "exfatfs"
    check(disk.is_file() and exfatfs.is_file(), "exFAT image/tool missing")
    raw = disk.read_bytes()
    check(raw[446 + 4] == 0x07, "MBR partition type is not 0x07 (exFAT)")
    check(raw[PART_OFFSET + 3:PART_OFFSET + 11] == b"EXFAT   ",
          "partition boot sector is not exFAT")
    check(raw[PART_OFFSET + 510:PART_OFFSET + 512] == b"\x55\xAA",
          "exFAT boot sector signature missing")
    check(raw[PART_OFFSET + 120:PART_OFFSET + 123] == b"\x88\x16\xa3",
          "exFAT VBR boot code missing")

    boot(disk, directory, "normal", b"DeltaOS Shell v1.0", serial_marker=True)

    no_boot = directory / "noboot.img"
    shutil.copyfile(disk, no_boot)
    subprocess.run([str(exfatfs), "rmrf", str(no_boot), str(PART_OFFSET),
                    "/system/boot/BOOT.BIN"], check=True)
    boot(no_boot, directory, "noboot", b"exFAT: cannot load BOOT.BIN")

    no_kernel = directory / "nokernel.img"
    shutil.copyfile(disk, no_kernel)
    subprocess.run([str(exfatfs), "rmrf", str(no_kernel), str(PART_OFFSET),
                    "/system/KERNEL.BIN"], check=True)
    boot(no_kernel, directory, "nokernel", b"exFAT: cannot load KERNEL.BIN")


def save_failure_artifacts(directory):
    target = os.environ.get("DELTA_TEST_ARTIFACT_DIR")
    if not target:
        return
    dest = Path(target)
    try:
        dest.mkdir(parents=True, exist_ok=True)
        for path in directory.glob("*"):
            if path.is_file():
                shutil.copy2(path, dest / path.name)
    except OSError as exc:
        print(f"WARN: cannot save boot artifacts to {dest}: {exc}",
              file=sys.stderr)
        return
    print(f"Boot serial/debug artifacts saved to {dest}", file=sys.stderr)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-exfat-", dir=temp_base) as tmp:
            tmp_path = Path(tmp)
            try:
                run(tmp_path)
            except Exception:
                save_failure_artifacts(tmp_path)
                raise
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
