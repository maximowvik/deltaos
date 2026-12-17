#!/usr/bin/env python3
"""QEMU integration test for the 60 Hz display refresh service.

Checks:
  * shell `refresh` reports rate=60 Hz and a live frame counter;
  * the frame counter advances at ~60 Hz while the shell loop is idle;
  * `refresh <hz>` changes the refresh rate (24..144 Hz clamp).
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
sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_status_qemu as T

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "
REFRESH_RE = re.compile(rb"REFRESH: rate=(\d+) Hz(?: frames=(\d+))?")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def start_vm(directory, disk):
    serial = directory / "serial-refresh.log"
    qmp_path = directory / "qmp-refresh.sock"
    qemu_log = directory / "qemu-refresh.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = T.QMP(qmp_path, process)
    guest = T.Guest(qmp, serial, process, directory)
    return process, qmp, guest, log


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


def parse_refresh(out):
    match = REFRESH_RE.search(out)
    check(match is not None, f"refresh output missing: {out!r}")
    rate = int(match.group(1))
    frames = int(match.group(2)) if match.group(2) is not None else None
    return rate, frames


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "refresh-disk.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log = start_vm(directory, disk)
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)

        out = guest.type_command("/programs/debug/testmenu.elf refresh")
        rate, f1 = parse_refresh(out)
        check(rate == 60, f"default refresh rate should be 60 Hz: {out!r}")
        check(f1 is not None and f1 > 0, f"frame counter not running: {out!r}")

        time.sleep(0.8 * SCALE)
        out = guest.type_command("/programs/debug/testmenu.elf refresh")
        rate, f2 = parse_refresh(out)
        check(rate == 60, f"refresh rate changed unexpectedly: {out!r}")
        check(f2 > f1 + 10,
              f"frame counter did not advance (~60 Hz): f1={f1}, f2={f2}")

        out = guest.type_command("/programs/debug/testmenu.elf refresh 75")
        rate, _ = parse_refresh(out)
        check(rate == 75, f"refresh 75 Hz not applied: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf refresh")
        rate, f3 = parse_refresh(out)
        check(rate == 75 and f3 > f2,
              f"frame counter not running at 75 Hz: {out!r}")

        out = guest.type_command("/programs/debug/testmenu.elf refresh 60")
        rate, _ = parse_refresh(out)
        check(rate == 60, f"refresh 60 Hz not restored: {out!r}")

        out = guest.type_command("/programs/debug/testmenu.elf refresh 999")
        rate, _ = parse_refresh(out)
        check(rate == 144, f"refresh rate upper clamp failed: {out!r}")

        print("PASS: refresh service runs at 60 Hz and rate is configurable",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-refresh-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
