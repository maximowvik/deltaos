#!/usr/bin/env python3
"""QEMU test for console scrollback (mouse wheel / PageUp-PageDown).

Fills the console with output (help) and checks that PageUp scrolls the
console into history while PageDown returns to the live view identically.
The mouse-wheel path calls the same vga_scrollback() routine; QMP in this
QEMU version cannot inject wheel events, so PageUp/PageDown exercise the
scrollback engine directly.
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
CELL_HEIGHT = 24


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def console_region(pixels):
    return T.region(pixels, 0, CELL_HEIGHT, T.SCREEN_W, T.SCREEN_H)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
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
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            check(guest.type_command("clear") == b"", "clear produced output")
            for _ in range(4):
                guest.type_command("help")

            def settle_frame(previous, timeout=15.0):
                """Wait until the compositor/TUI has drawn the new frame and
                two consecutive screenshots agree (TCG rendering can lag the
                serial prompt by a frame)."""
                until = time.monotonic() + timeout * SCALE
                cur = console_region(guest.screenshot())
                stable = 0
                while time.monotonic() < until:
                    time.sleep(0.12 * SCALE)
                    nxt = console_region(guest.screenshot())
                    if nxt == cur and (previous is None or nxt != previous):
                        stable += 1
                        if stable >= 2:
                            return nxt
                    else:
                        stable = 0
                    cur = nxt
                return cur

            def wait_until_changed(old, timeout=15.0):
                until = time.monotonic() + timeout * SCALE
                cur = console_region(guest.screenshot())
                while cur == old and time.monotonic() < until:
                    time.sleep(0.12 * SCALE)
                    cur = console_region(guest.screenshot())
                if cur == old:
                    return cur
                stable = 0
                while stable < 2 and time.monotonic() < until:
                    time.sleep(0.12 * SCALE)
                    nxt = console_region(guest.screenshot())
                    if nxt == cur:
                        stable += 1
                    else:
                        stable = 0
                        cur = nxt
                return cur

            time.sleep(0.3 * SCALE)
            base = settle_frame(None)

            guest.key("pgup")
            up1 = wait_until_changed(base)
            check(up1 != base, "PageUp did not scroll the console view")

            guest.key("pgup")
            up2 = wait_until_changed(up1)
            check(up2 != up1, "second PageUp did not scroll further")

            for _ in range(4):
                guest.key("pgdn")
                time.sleep(0.08 * SCALE)
            until = time.monotonic() + 15.0 * SCALE
            back = console_region(guest.screenshot())
            while back != base and time.monotonic() < until:
                time.sleep(0.1 * SCALE)
                back = console_region(guest.screenshot())
            check(back == base,
                  "PageDown did not restore the live console view")

            # Typing while scrolled returns to the live view so the command
            # output and new prompt are visible.
            guest.key("pgup")
            wait_until_changed(base)
            out = guest.type_command("date +%F")
            check(b"2026-12-15\n" in out,
                  f"command while scrolled did not execute: {out!r}")
            print("PASS: console scrollback (PageUp/PageDown)", flush=True)
        finally:
            if qmp is not None:
                qmp.close()
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-scroll-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
