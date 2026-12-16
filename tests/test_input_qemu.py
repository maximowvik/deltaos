#!/usr/bin/env python3
"""Keyboard input from programs via syscalls test.

Builds the disk image into a temporary BUILD_DIR, boots it under QEMU,
runs testmenu.elf inputtest from the shell and checks:
  * SYS_READ(0, ...) returns keyboard bytes: printable chars, a Left
    arrow expanded to the ANSI sequence ESC [ D (split across reads by
    the kernel pending buffer), and Ctrl+C as 0x03;
  * SYS_WAIT_KEY blocks until a key arrives and returns its raw code.

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py. Run from any directory:
python3 tests/test_input_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
"""

import os
import re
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
               "-rtc", "base=2026-12-14T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)
            guest.type_command("cd /programs/debug")

            def type_raw(text):
                special = {".": ("dot", False), "/": ("slash", False),
                           " ": ("spc", False)}
                for ch in text:
                    if ch in special:
                        name, shifted = special[ch]
                    else:
                        name, shifted = ch.lower(), ch.isupper()
                    guest.key(name, shifted)
                    guest.wait_for(re.escape(ch.encode()))
                    time.sleep(0.08 * SCALE)
                guest.key("ret")

            type_raw("./testmenu.elf inputtest")
            guest.wait_for(rb"INPUT READY\n", seconds=30)

            guest.key("a")
            time.sleep(0.1 * SCALE)
            guest.key("b")
            time.sleep(0.1 * SCALE)
            guest.key("left")
            time.sleep(0.1 * SCALE)
            qmp.command("send-key", {"keys": [
                {"type": "qcode", "data": "ctrl"},
                {"type": "qcode", "data": "c"},
            ], "hold-time": 60})
            time.sleep(0.1 * SCALE)

            out = guest.wait_for(
                rb"BYTES:00000061 00000062 0000001B 0000005B 00000044 00000003\n",
                seconds=20)
            check(b"READ ERROR" not in out, "read(0) returned an error")

            guest.wait_for(rb"WAIT READY\n", seconds=20)
            guest.key("x")
            guest.wait_for(rb"WAIT:00000078\n", seconds=20)
            guest.wait_for(PROMPT, seconds=20)
            print("PASS: SYS_READ(0) keyboard bytes and SYS_WAIT_KEY",
                  flush=True)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-input-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
