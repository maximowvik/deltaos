#!/usr/bin/env python3
"""QEMU-тест этапа 4.1.5: межпроцессная kernel-память DeltaMemObject.

Проверяется:
  * shell запускает /programs/memipc.elf;
  * parent создаёт DeltaMemObject размером 300x240 (75 страниц shm,
    больше прежнего лимита 16 страниц) поверх kernel shared memory;
  * child импортирует shm_id и пишет метку в общую mapping;
  * parent видит изменения через собственную mapping (zero-copy между
    процессами) и сообщает MEMIPC: PASS ... cross_process=ok zero_copy=ok;
  * отсутствуют PANIC/BSOD.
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


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "memipc.img"
    shutil.copyfile(base, disk)

    serial = directory / "serial-memipc.log"
    qmp_path = directory / "qmp-memipc.sock"
    qemu_log = directory / "qemu-memipc.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-19T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(PROMPT, seconds=90)
        boot = serial.read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in boot, f"kernel failure marker {bad!r}")

        out = guest.type_command("/programs/memipc.elf")
        check(b"MEMIPC: CHILD PASS" in out,
              f"child did not import/write shared object: {out[-2000:]!r}")
        check(b"MEMIPC: PASS" in out and b"cross_process=ok" in out and
              b"zero_copy=ok" in out,
              f"memipc parent did not observe zero-copy child write: {out[-2000:]!r}")
        check(b"MEMIPC: FAIL" not in out,
              f"memipc reported failure: {out[-2000:]!r}")
        match = re.search(rb"MEMIPC: PASS shm=\d+ size=(\d+) pages=(\d+) pitch=(\d+)", out)
        check(match is not None, f"memipc PASS fields missing: {out[-2000:]!r}")
        check(int(match.group(2)) > 16,
              f"object did not exceed old 16-page shm limit: {match.group(0)!r}")
        check(int(match.group(1)) == 307200 and int(match.group(3)) == 1280,
              f"unexpected object geometry: {match.group(0)!r}")

        serial_data = serial.read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in serial_data, f"kernel failure marker {bad!r}")
        print("PASS: cross-process DeltaMemObject over kernel shm "
              "(75 pages, zero-copy)", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-memipc-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
