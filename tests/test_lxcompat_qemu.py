#!/usr/bin/env python3
"""QEMU integration test for Linux Driver Compatibility Layer (TODO 2.2.1).

Runs /programs/lxmodtest.elf: registers compatibility modules, checks
dependency resolution/cycles/missing imports, loads user-space ELF modules
with automatic dependency loading, verifies load order, unload refusals and
reload, checks process cleanup and scheduler health.
"""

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
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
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
            guest.type_command("cd /programs")
            out = guest.type_command("/programs/debug/testmenu.elf lxmodtest")
            check(b"LXCOMPAT TEST: PASS" in out,
                  f"lxmodtest failed: {out!r}")
            check(b"FAIL:" not in out,
                  f"lxmodtest reported a failure: {out!r}")
            check(b"LXDRV arg=11 ready" in out,
                  f"dependency lxbase did not run: {out!r}")
            check(b"LXDRV arg=21 ready" in out,
                  f"dependency lxmid did not run: {out!r}")
            check(b"LXDRV arg=31 ready" in out,
                  f"module lxtop did not run: {out!r}")

            out = guest.type_command("/programs/debug/testmenu.elf proc")
            check(b"PROC: count=" in out and b"name=init" in out and b"current=" in out,
                  f"process table not cleaned up: {out!r}")
            out = guest.type_command("/programs/debug/testmenu.elf schedtest")
            check(b"SCHED TEST: PASS" in out,
                  f"scheduler broken after lxmodtest: {out!r}")
            print("PASS: Linux driver compatibility translator, modules, "
                  "dependencies and symbols", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-lcompat-",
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
