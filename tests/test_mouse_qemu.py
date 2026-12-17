#!/usr/bin/env python3
"""Headless QEMU test for the PS/2 mouse and SVG-rendered cursor.

Checks:
  * mouse_init() detects the QEMU PS/2 mouse and centers the cursor;
  * the shell `mouse` command reports position/buttons/packets;
  * relative QMP mouse motion moves the cursor by the expected deltas;
  * the cursor bitmap from assets/cursors/default.svg is visible on the
    framebuffer (white fill + black outline) and the old position is restored;
  * button press/release state is decoded;
  * `clear` keeps the cursor overlay visible.

Only the Python standard library is used; build, image and logs live in a
temporary directory.  Run from any directory:
python3 tests/test_mouse_qemu.py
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
MOUSE_RE = re.compile(
    rb"Mouse: present=yes graphics=yes x=(-?\d+) y=(-?\d+) buttons=(\d+) packets=(\d+)\n"
)


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def pixel(pixels, x, y):
    i = (y * T.SCREEN_W + x) * 3
    return tuple(pixels[i:i + 3])


def cursor_box_has_icon(pixels, x, y, bg):
    """The SVG pointer is 24x24 with hotspot (1,1)."""
    left, top = x - 1, y - 1
    colors = set()
    non_bg = 0
    for yy in range(top, top + 24):
        for xx in range(left, left + 24):
            if not (0 <= xx < T.SCREEN_W and 0 <= yy < T.SCREEN_H):
                continue
            c = pixel(pixels, xx, yy)
            colors.add(c)
            if c != bg:
                non_bg += 1
    check((255, 255, 255) in colors, f"no white fill in cursor box at ({x},{y})")
    check((0, 0, 0) in colors, f"no black outline in cursor box at ({x},{y})")
    check(non_bg >= 150, f"cursor box at ({x},{y}) looks empty ({non_bg} non-bg)")
    return colors


def box_is_background(pixels, x, y, bg):
    left, top = x - 1, y - 1
    for yy in range(top, top + 24):
        for xx in range(left, left + 24):
            if 0 <= xx < T.SCREEN_W and 0 <= yy < T.SCREEN_H:
                if pixel(pixels, xx, yy) != bg:
                    return False
    return True


def parse_mouse_output(output):
    match = MOUSE_RE.fullmatch(output)
    check(match is not None, f"unexpected mouse output: {output!r}")
    return tuple(int(v) for v in match.groups())


def find_background(pixels):
    return pixel(pixels, 10, T.SCREEN_H - 20)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={build / 'simple_disk.img'},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)

            initial = guest.type_command("/programs/debug/testmenu.elf mouse")
            x0, y0, buttons0, packets0 = parse_mouse_output(initial)
            check((x0, y0) == (T.SCREEN_W // 2, T.SCREEN_H // 2),
                  f"cursor not centered at boot: ({x0},{y0})")
            check(buttons0 == 0 and packets0 == 0,
                  f"unexpected initial mouse state: {initial!r}")
            print("PS/2 mouse detected and cursor centered", flush=True)

            check(guest.type_command("clear") == b"", "clear produced output")
            shot = guest.screenshot()
            bg = find_background(shot)
            cursor_box_has_icon(shot, x0, y0, bg)

            qmp.command("input-send-event", {"events": [
                {"type": "rel", "data": {"axis": "x", "value": 50}},
                {"type": "rel", "data": {"axis": "y", "value": 30}},
            ]})
            time.sleep(0.25 * SCALE)
            moved = guest.type_command("/programs/debug/testmenu.elf mouse")
            x1, y1, buttons1, packets1 = parse_mouse_output(moved)
            check((x1, y1) == (x0 + 50, y0 + 30),
                  f"mouse did not move by (+50,+30): got ({x1},{y1})")
            check(buttons1 == 0 and packets1 >= 1,
                  f"unexpected moved mouse state: {moved!r}")
            print("Relative mouse movement decoded (50,30)", flush=True)

            shot2 = guest.screenshot()
            check(box_is_background(shot2, x0, y0, bg),
                  "old cursor position was not restored after movement")
            cursor_box_has_icon(shot2, x1, y1, bg)
            print("SVG cursor visible at new position; old pixels restored", flush=True)

            qmp.command("input-send-event", {"events": [
                {"type": "btn", "data": {"down": True, "button": "left"}},
            ]})
            time.sleep(0.2 * SCALE)
            down = parse_mouse_output(guest.type_command("/programs/debug/testmenu.elf mouse"))
            check(down[2] == 1, f"left button press not reported: {down!r}")
            qmp.command("input-send-event", {"events": [
                {"type": "btn", "data": {"down": False, "button": "left"}},
            ]})
            time.sleep(0.2 * SCALE)
            up = parse_mouse_output(guest.type_command("/programs/debug/testmenu.elf mouse"))
            check(up[2] == 0, f"left button release not reported: {up!r}")
            print("Mouse button state decoded", flush=True)

            # Typing text and clearing must hide/restore the overlay correctly:
            # the cursor remains visible at its current position afterwards.
            check(guest.type_command("clear") == b"", "second clear produced output")
            shot3 = guest.screenshot()
            cursor_box_has_icon(shot3, x1, y1, find_background(shot3))
            print("Cursor survives console clear", flush=True)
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
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-mouse-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: PS/2 mouse + SVG cursor framebuffer test", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
