#!/usr/bin/env python3
"""Headless QEMU test for the DeltaOS Midnight Commander port.

Checks:
  * launching /programs/mc.elf renders the two-panel UI and logs MC READY;
  * mouse movement + left click selects entries in the left and right panels
    (mouse support from PS/2 auxiliary port via SYS_MOUSE_STATE);
  * the SVG mouse cursor overlay stays visible over the mc panels;
  * Enter opens a directory, F3 opens the viewer, ESC returns, F10 exits;
  * leaving mc restores the shell prompt and screen.

Only Python's standard library is used.  Run from any directory:
python3 tests/test_mc_qemu.py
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


def pixel(pixels, x, y):
    i = (y * T.SCREEN_W + x) * 3
    return tuple(pixels[i:i + 3])


def cursor_box_has_icon(pixels, x, y):
    colors = set()
    for yy in range(y - 1, y + 23):
        for xx in range(x - 1, x + 23):
            if 0 <= xx < T.SCREEN_W and 0 <= yy < T.SCREEN_H:
                colors.add(pixel(pixels, xx, yy))
    check((255, 255, 255) in colors, "cursor white fill missing over mc panel")
    check((0, 0, 0) in colors, "cursor black outline missing over mc panel")


def type_command_until(guest, text, pattern, seconds=20):
    special = {"/": ("slash", False), ".": ("dot", False),
               " ": ("spc", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        else:
            name, shifted = ch.lower(), ch.isupper()
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.06 * SCALE)
    guest.key("ret")
    return guest.wait_for(pattern, seconds=seconds)


def mouse_move(qmp, dx, dy):
    qmp.command("input-send-event", {"events": [
        {"type": "rel", "data": {"axis": "x", "value": dx}},
        {"type": "rel", "data": {"axis": "y", "value": dy}},
    ]})
    time.sleep(0.18 * SCALE)


def mouse_click(guest, qmp, dx, dy, expected):
    mouse_move(qmp, dx, dy)
    qmp.command("input-send-event", {"events": [
        {"type": "btn", "data": {"down": True, "button": "left"}},
    ]})
    time.sleep(0.08 * SCALE)
    qmp.command("input-send-event", {"events": [
        {"type": "btn", "data": {"down": False, "button": "left"}},
    ]})
    res = guest.wait_for(expected, seconds=10)
    time.sleep(0.2 * SCALE)
    return res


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

            # First launch: mouse selection in both panels + F3 from click.
            type_command_until(guest, "/programs/mc.elf", rb"MC READY /\n")
            time.sleep(0.2 * SCALE)
            shot = guest.screenshot()
            check(pixel(shot, 10, 10) != pixel(shot, T.SCREEN_W - 10, T.SCREEN_H - 10),
                  "mc panels did not render a colored UI")

            # Cursor starts at center (T.SCREEN_W//2, T.SCREEN_H//2).
            # Root entries are: .., etc, programs, system  (rows 3,4,5,6)
            # Left panel row 6 -> system (cell col 10, row 6 => 120,156).
            mouse_click(guest, qmp,
                        -(T.SCREEN_W // 2 - 120),
                        -(T.SCREEN_H // 2 - 156),
                        rb"MC SELECT system\n")
            shot = guest.screenshot()
            cursor_box_has_icon(shot, 120, 156)

            # Right panel row 5 -> programs, row 6 -> system; enter /system.
            mouse_click(guest, qmp, 480, -24, rb"MC SELECT programs\n")
            mouse_click(guest, qmp, 0, 24, rb"MC SELECT system\n")
            guest.key("ret")
            guest.wait_for(rb"MC PATH /system\n", seconds=5)
            # /system sorts dirs alphabetically: .., bin, boot, drivers, ...
            # Row 4 is bin (index 1), row 5 is boot (index 2).
            mouse_click(guest, qmp, 0, -24, rb"MC SELECT boot\n")
            guest.key("ret")
            guest.wait_for(rb"MC PATH /system/boot\n", seconds=5)
            # /system/boot entries: .., BOOT.BIN (row 4 after list_top=3).
            mouse_click(guest, qmp, 0, -24, rb"MC SELECT BOOT\.BIN\n")

            guest.key("f3")
            guest.wait_for(rb"MC VIEW ", seconds=5)
            guest.key("esc")
            time.sleep(0.15 * SCALE)
            guest.key("f10")
            guest.wait_for(rb"MC QUIT\n", seconds=5)
            guest.wait_for(re.escape(PROMPT), seconds=15)
            print("PASS: mc mouse selection, cursor overlay and F3/F10", flush=True)

            # Second launch: keyboard navigation into /programs and F3 view.
            type_command_until(guest, "/programs/mc.elf", rb"MC READY /\n")
            time.sleep(0.15 * SCALE)
            guest.key("down")
            time.sleep(0.09 * SCALE)
            guest.key("down")
            time.sleep(0.09 * SCALE)
            guest.key("ret")
            guest.wait_for(rb"MC PATH /programs\n", seconds=5)
            guest.key("h")
            time.sleep(0.15 * SCALE)
            guest.key("f3")
            guest.wait_for(rb"MC VIEW /programs/hello\.elf\n", seconds=5)
            guest.key("esc")
            time.sleep(0.15 * SCALE)
            guest.key("f10")
            guest.wait_for(rb"MC QUIT\n", seconds=5)
            guest.wait_for(re.escape(PROMPT), seconds=15)
            print("PASS: mc keyboard navigation, directory enter and viewer", flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-1800:]!r}", file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-2000:]}", file=sys.stderr)
            raise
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
        with tempfile.TemporaryDirectory(prefix="deltaos-mc-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: Midnight Commander (DeltaOS port) + mouse", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
