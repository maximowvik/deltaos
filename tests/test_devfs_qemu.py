#!/usr/bin/env python3
"""QEMU integration test for devices/block devices (TODO 1.7.5):
boots from the FAT32 HDD with the boot ISO attached as a CD-ROM, runs
/programs/debug/testmenu.elf devtest (VFS /disks and /dev nodes, blockdev_info_t,
delta_blockdev_* and delta_device_*), then checks process cleanup and
scheduler health."""

import os
import subprocess
import sys
import tempfile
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
    subprocess.run(["make", f"BUILD_DIR={build}", "all", "iso"],
                   cwd=ROOT, check=True, timeout=600 * SCALE)
    disk = build / "simple_disk.img"
    iso = build / "deltaos.iso"
    check(disk.is_file(), "simple_disk.img was not created")
    check(iso.is_file(), "deltaos.iso was not created")

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-cdrom", str(iso),
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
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
            guest.type_command("cd /programs/debug")
            out = guest.type_command("./testmenu.elf devtest")
            check(b"DEVICE TEST: PASS" in out,
                  f"devtest failed: {out!r}")
            check(b"FAIL:" not in out,
                  f"devtest reported failure: {out!r}")
            out = guest.type_command("./testmenu.elf proc")
            check(b"PROC: count=" in out and b"name=init" in out and b"current=" in out,
                  f"process table not cleaned up: {out!r}")
            out = guest.type_command("./testmenu.elf schedtest")
            check(b"SCHED TEST: PASS" in out,
                  f"scheduler broken after device test: {out!r}")
            print("PASS: devices, blockdev_info_t, /disks and /dev", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-devfs-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
