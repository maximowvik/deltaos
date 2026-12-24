#!/usr/bin/env python3
"""Headless QEMU test for the TUI/GL-rendered interactive shell.

Verifies the active dtty/cmd session in the Meteorit WM window:
  * the Win98 taskbar is present and has left/right content;
  * command output is rasterised as glyphs inside the dtty window;
  * the TUI input cursor is rendered as an inverted (bright) cell;
  * PageUp/PageDown scroll through history and return to the live view.

Only the Python standard library is needed. Run: python3 tests/test_shell_gl_qemu.py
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
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


# /etc/dtty.conf: 960x624 content, centered at (160,200); cell size 12x24.
WIN_X = 160
WIN_Y = 200
WIN_W = 960
WIN_H = 624
CELL_W = 12
CELL_H = 24


def console_region(pixels):
    return T.region(pixels, WIN_X, WIN_Y, WIN_X + WIN_W, WIN_Y + WIN_H)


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
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            check(guest.type_command("clear") == b"",
                  "clear produced output")
            out = b""
            for _ in range(4):
                out = guest.type_command("help")
            check(b"Available commands" in out,
                  f"help output missing: {out!r}")

            def settle_frame(previous=None, timeout=15.0):
                until = time.monotonic() + timeout * SCALE
                shot = guest.screenshot()
                cur = console_region(shot)
                stable = 0
                while time.monotonic() < until:
                    time.sleep(0.12 * SCALE)
                    nshot = guest.screenshot()
                    nxt = console_region(nshot)
                    if nxt == cur and (previous is None or nxt != previous):
                        stable += 1
                        if stable >= 2:
                            return nshot
                    else:
                        stable = 0
                    cur = nxt
                    shot = nshot
                return shot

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

            base = settle_frame()
            T.verify_bar(base, "TUI shell")

            # Text must be rendered inside the dtty window.
            console = console_region(base)
            ink = sum(1 for i in range(0, len(console), 3)
                      if console[i] + console[i + 1] + console[i + 2] > 250)
            check(ink > 1500, f"TUI shell window has too few glyph pixels: {ink}")

            # The TUI cursor is the inverted (bright) cell on the prompt row.
            row_y = WIN_Y + (WIN_H // CELL_H - 1) * CELL_H
            cursor_cells = []
            for col in range(WIN_W // CELL_W):
                x0 = WIN_X + col * CELL_W
                bright = 0
                for y in range(row_y, row_y + CELL_H):
                    for x in range(x0, x0 + CELL_W):
                        off = (y * T.SCREEN_W + x) * 3
                        r, g, b = base[off], base[off + 1], base[off + 2]
                        if r > 230 and g > 230 and b > 230:
                            bright += 1
                if bright > 180:
                    cursor_cells.append(col)
            check(len(cursor_cells) >= 1,
                  f"TUI input cursor cell not visible: {cursor_cells}")

            # PageUp scrolls the window history; PageDown returns to the live
            # view exactly (TCG rendering lags serial, so wait for a settled
            # frame on both transitions).
            guest.key("pgup")
            up = wait_until_changed(console)
            check(up != console, "PageUp did not scroll the TUI shell view")

            guest.key("pgdn")
            until = time.monotonic() + 15.0 * SCALE
            stable = 0
            back = console_region(guest.screenshot())
            while time.monotonic() < until:
                if back == console:
                    stable += 1
                    if stable >= 2:
                        break
                else:
                    stable = 0
                time.sleep(0.12 * SCALE)
                back = console_region(guest.screenshot())
            check(back == console,
                  "PageDown did not restore the TUI shell live view")

            print("PASS: TUI-rendered shell text, cursor and scrollback")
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
        with tempfile.TemporaryDirectory(prefix="deltaos-shellgl-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
