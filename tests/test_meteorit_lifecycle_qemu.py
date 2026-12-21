#!/usr/bin/env python3
"""QEMU-тест 8.1.3: lifecycle клиента Meteorit при убийстве во время COMMIT."""
import os
import re
import shutil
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
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def send_async(guest, text):
    special = {" ": ("spc", False), ".": ("dot", False),
               "/": ("slash", False), "-": ("minus", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        elif ch.isascii() and ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isascii() and ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(ch)
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.05 * SCALE)
    guest.key("ret")
    guest.wait_for(b"\n")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img missing")
    disk = directory / "lifecycle.img"
    shutil.copyfile(base, disk)
    serial = directory / "serial-lifecycle.log"
    qmp_path = directory / "qmp-lifecycle.sock"
    qemu_log = directory / "qemu-lifecycle.log"
    cmd = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
           "-display", "none", "-monitor", "none", "-no-reboot",
           "-drive", f"file={disk},format=raw,if=ide,index=0",
           "-boot", "order=c",
           "-rtc", "base=2026-12-19T10:00:00,clock=vm",
           "-serial", f"file:{serial}",
           "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(PROMPT, seconds=90)
        send_async(guest, "/programs/meteorit-lifecycle-test.elf")
        guest.wait_for(rb"METEORIT LIFECYCLE CHILD READY", seconds=30)
        guest.wait_for(rb"METEORIT LIFECYCLE KILLED", seconds=30)
        guest.wait_for(rb"METEORIT LIFECYCLE CHECK: PASS", seconds=30)
        guest.wait_for(rb"METEORIT LIFECYCLE: PASS", seconds=20)
        guest.wait_for(PROMPT, seconds=20)
        data = serial.read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in data, f"kernel failure marker {bad!r}")
        print("PASS: meteorit client lifecycle kill during COMMIT", flush=True)
    finally:
        if qmp is not None:
            try:
                qmp.close()
            except Exception:
                pass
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
        with tempfile.TemporaryDirectory(prefix="deltaos-mlifecycle-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
