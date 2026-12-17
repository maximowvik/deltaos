#!/usr/bin/env python3
"""QEMU integration test for DeltaFS (TODO 1.7.2 + 1.7.3 + 1.7.4): builds the
image, runs /programs/debug/testmenu.elf deltafstest in the freestanding guest and
checks superblock, inode table, CoW blocks, journal replay, file operations,
ACL, xattr, AES-256-XTS encryption and directory operations (cwd, recursive
create/delete, walk)."""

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
               "-boot", "order=c",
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
            out = guest.type_command("./testmenu.elf deltafstest")
            check(b"DELTAFS TEST: PASS" in out,
                  f"deltafstest failed: {out!r}")
            check(b"FAIL:" not in out, f"deltafstest reported failure: {out!r}")
            out = guest.type_command("./testmenu.elf proc")
            check(b"PROC: count=" in out and b"name=init" in out and b"current=" in out,
                  f"process table not cleaned up: {out!r}")
            out = guest.type_command("./testmenu.elf schedtest")
            check(b"SCHED TEST: PASS" in out,
                  f"scheduler broken after DeltaFS test: {out!r}")
            print("PASS: DeltaFS superblock, inode table, CoW, journaling, "
                  "file ops, ACL, xattr, AES-256-XTS and dir ops", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-deltafs-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
