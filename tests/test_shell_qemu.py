#!/usr/bin/env python3
"""Shell line editing and command history (10 entries) test.

Builds the disk image into a temporary BUILD_DIR, boots it under QEMU and
checks via serial the interactive shell:
  * Left/Right move the insertion cursor inside the typed line;
  * Backspace deletes before the cursor;
  * Up/Down recall history, Up/Down restore the unsubmitted draft;
  * the history holds the last 10 commands: executing c1..c11 drops c1.

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py. Run from any directory:
python3 tests/test_shell_qemu.py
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

            def type_raw(text):
                for ch in text:
                    guest.key(ch)
                    guest.wait_for(re.escape(ch.encode()))
                    time.sleep(0.05 * SCALE)

            def finish_line(seconds=15):
                guest.key("ret")
                return guest.wait_for(PROMPT, seconds=seconds)

            # Left moves inside "ab", type x, Right moves past b, type y.
            type_raw("ab")
            guest.key("left")
            time.sleep(0.12 * SCALE)
            type_raw("x")
            guest.key("right")
            time.sleep(0.12 * SCALE)
            type_raw("y")
            out = finish_line()
            check(b"Unknown command: axby" in out,
                  f"Left/Right cursor edit failed: {out!r}")

            # Left then Backspace deletes 'a' before the cursor.
            type_raw("ab")
            guest.key("left")
            time.sleep(0.12 * SCALE)
            guest.key("backspace")
            time.sleep(0.12 * SCALE)
            type_raw("z")
            out = finish_line()
            check(b"Unknown command: zb" in out,
                  f"Backspace before cursor failed: {out!r}")

            # 11 commands: history keeps c2..c11 (c1 is shifted out).
            for i in range(1, 12):
                guest.type_command(f"c{i}")

            for _ in range(10):
                guest.key("up")
                time.sleep(0.05 * SCALE)
            out = finish_line()
            check(b"Unknown command: c2" in out,
                  f"history did not keep the last 10 commands: {out!r}")

            # Up loads the newest entry, Down returns the unsubmitted draft.
            type_raw("ab")
            guest.key("up")
            time.sleep(0.08 * SCALE)
            guest.key("down")
            time.sleep(0.08 * SCALE)
            out = finish_line()
            check(b"Unknown command: ab" in out,
                  f"Up/Down draft restore failed: {out!r}")

            print("PASS: shell arrows, Backspace and 10-entry history",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-shell-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
