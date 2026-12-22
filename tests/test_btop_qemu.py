#!/usr/bin/env python3
"""Headless QEMU test for the DeltaOS btop port (programs/btop.elf).

Checks: boot, launch /programs/btop.elf, rendered RGB UI, mouse process
selection, box toggle, presets menu, help/options overlays, theme switch,
sorting, tree/filter/detail/pause/kill-prompt and clean quit to shell.

Only Python's standard library is used. Run from any directory:
python3 tests/test_btop_qemu.py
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


def xterm_rgb(idx):
    lv = [0, 95, 135, 175, 215, 255]
    if idx < 232:
        v = idx - 16
        return (lv[v // 36], lv[(v // 6) % 6], lv[v % 6])
    g = min(255, 8 + 10 * (idx - 232))
    return (g, g, g)


def color_counts(pixels, step=4):
    counts = {}
    for i in range(0, len(pixels), 3 * step):
        c = (pixels[i], pixels[i + 1], pixels[i + 2])
        counts[c] = counts.get(c, 0) + 1
    return counts


def diff_pixels(a, b, step=4):
    n = 0
    for i in range(0, len(a), 3 * step):
        if a[i:i + 3] != b[i:i + 3]:
            n += 1
    return n


def assert_ui(shot):
    counts = color_counts(shot)
    panel = xterm_rgb(235)   # фон блоков (Default)
    header = xterm_rgb(24)   # шапка/статус
    accent = xterm_rgb(81)   # заголовки/акцент
    blue = xterm_rgb(69)     # метр памяти
    check(counts.get(panel, 0) > 2000,
          f"btop panel background missing: {counts.get(panel, 0)}")
    check(counts.get(header, 0) > 500,
          f"btop header/status background missing: {counts.get(header, 0)}")
    check(counts.get(accent, 0) > 10,
          f"btop accent/title pixels missing: {counts.get(accent, 0)}")
    check(counts.get(blue, 0) > 10,
          f"btop memory meter pixels missing: {counts.get(blue, 0)}")
    check(len(counts) > 40, f"too few colors in btop screen: {len(counts)}")


def type_command(guest, text):
    special = {"/": ("slash", False), ".": ("dot", False),
               " ": ("spc", False), "-": ("minus", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        elif ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(ch)
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.06 * SCALE)
    guest.key("ret")


def mouse_move(qmp, dx, dy):
    qmp.command("input-send-event", {"events": [
        {"type": "rel", "data": {"axis": "x", "value": dx}},
        {"type": "rel", "data": {"axis": "y", "value": dy}},
    ]})
    time.sleep(0.15 * SCALE)


def mouse_click(qmp, dx, dy):
    mouse_move(qmp, dx, dy)
    qmp.command("input-send-event", {"events": [
        {"type": "btn", "data": {"down": True, "button": "left"}},
    ]})
    time.sleep(0.06 * SCALE)
    qmp.command("input-send-event", {"events": [
        {"type": "btn", "data": {"down": False, "button": "left"}},
    ]})
    time.sleep(0.12 * SCALE)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=360 * SCALE)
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
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)

            type_command(guest, "/programs/btop.elf")
            guest.wait_for(rb"BTOP READY \d+x\d+\n", seconds=20)
            time.sleep(1.2 * SCALE)
            shot1 = guest.screenshot()
            assert_ui(shot1)
            print("btop UI rendered", flush=True)

            # Mouse click inside the process list selects a process.
            mouse_click(qmp, -(T.SCREEN_W // 2) + 72,
                        -(T.SCREEN_H // 2) + 396)
            guest.wait_for(rb"BTOP SELECT \d+\n", seconds=8)
            print("mouse selection OK", flush=True)

            # Toggle memory box off/on.
            guest.key("2")
            guest.wait_for(rb"BTOP BOX MEM OFF\n", seconds=5)
            time.sleep(0.35 * SCALE)
            shot2 = guest.screenshot()
            check(diff_pixels(shot1, shot2) > 200,
                  "toggling memory box did not change the screen")
            guest.key("2")
            guest.wait_for(rb"BTOP BOX MEM ON\n", seconds=5)
            time.sleep(0.25 * SCALE)

            # Main menu -> Presets -> preset 4 (proc only) -> p returns to 0.
            guest.key("m")
            guest.wait_for(rb"BTOP MENU\n", seconds=5)
            time.sleep(0.25 * SCALE)
            shotm = guest.screenshot()
            check(diff_pixels(shot1, shotm) > 50, "menu overlay not drawn")
            guest.key("down")
            guest.key("down")
            guest.key("ret")
            guest.wait_for(rb"BTOP PRESETS\n", seconds=5)
            for _ in range(4):
                guest.key("down")
                time.sleep(0.08 * SCALE)
            guest.key("ret")
            guest.wait_for(rb"BTOP PRESET 4\n", seconds=5)
            time.sleep(0.35 * SCALE)
            shot4 = guest.screenshot()
            check(diff_pixels(shot1, shot4) > 200, "preset 4 not applied")
            guest.key("p")
            guest.wait_for(rb"BTOP PRESET 0\n", seconds=5)
            time.sleep(0.25 * SCALE)
            print("presets OK", flush=True)

            # Help overlay.
            guest.key("h")
            guest.wait_for(rb"BTOP HELP\n", seconds=5)
            time.sleep(0.3 * SCALE)
            shoth = guest.screenshot()
            check(diff_pixels(shot1, shoth) > 50, "help overlay not drawn")
            guest.key("esc")
            time.sleep(0.2 * SCALE)

            # Options: change theme Dracula and back to Default.
            guest.key("o")
            guest.wait_for(rb"BTOP OPTIONS\n", seconds=5)
            time.sleep(0.2 * SCALE)
            guest.key("down")
            time.sleep(0.08 * SCALE)
            guest.key("right")
            guest.wait_for(rb"BTOP THEME Dracula\n", seconds=5)
            time.sleep(0.25 * SCALE)
            shott = guest.screenshot()
            check(diff_pixels(shot1, shott) > 200, "theme change not rendered")
            guest.key("left")
            guest.wait_for(rb"BTOP THEME Default\n", seconds=5)
            guest.key("esc")
            time.sleep(0.2 * SCALE)
            print("options/theme OK", flush=True)

            # Process sorting, reverse, tree.
            guest.key("right")
            guest.wait_for(rb"BTOP SORT mem desc\n", seconds=5)
            guest.key("r")
            guest.wait_for(rb"BTOP SORT mem asc\n", seconds=5)
            guest.key("left")
            guest.wait_for(rb"BTOP SORT cpu desc\n", seconds=5)
            guest.key("e")
            guest.wait_for(rb"BTOP TREE ON\n", seconds=5)
            time.sleep(0.25 * SCALE)
            guest.key("e")
            guest.wait_for(rb"BTOP TREE OFF\n", seconds=5)
            print("sort/tree OK", flush=True)

            # Filtering: filter "sh", then clear via filter editor.
            guest.key("f")
            time.sleep(0.15 * SCALE)
            guest.key("s")
            time.sleep(0.08 * SCALE)
            guest.key("h")
            time.sleep(0.08 * SCALE)
            guest.key("ret")
            guest.wait_for(rb"BTOP FILTER sh\n", seconds=5)
            time.sleep(0.25 * SCALE)
            guest.key("f")
            time.sleep(0.15 * SCALE)
            guest.key("backspace")
            time.sleep(0.08 * SCALE)
            guest.key("backspace")
            time.sleep(0.08 * SCALE)
            guest.key("ret")
            guest.wait_for(rb"BTOP FILTER \(none\)\n", seconds=5)
            time.sleep(0.2 * SCALE)
            print("filter OK", flush=True)

            # Process details overlay.
            guest.key("ret")
            guest.wait_for(rb"BTOP DETAIL \d+\n", seconds=5)
            time.sleep(0.25 * SCALE)
            shotd = guest.screenshot()
            check(diff_pixels(shot1, shotd) > 50, "details overlay not drawn")
            guest.key("esc")
            time.sleep(0.2 * SCALE)

            # Pause/resume.
            guest.key("spc")
            guest.wait_for(rb"BTOP PAUSE ON\n", seconds=5)
            guest.key("spc")
            guest.wait_for(rb"BTOP PAUSE OFF\n", seconds=5)

            # Kill confirmation prompt: show and cancel.
            guest.key("k")
            guest.wait_for(rb"BTOP KILL PROMPT \d+\n", seconds=5)
            time.sleep(0.25 * SCALE)
            shotk = guest.screenshot()
            check(diff_pixels(shot1, shotk) > 50, "kill prompt not drawn")
            guest.key("n")
            time.sleep(0.2 * SCALE)
            print("detail/pause/kill prompt OK", flush=True)

            # Quit and return to shell.
            guest.key("q")
            guest.wait_for(rb"BTOP QUIT\n", seconds=5)
            guest.wait_for(re.escape(PROMPT), seconds=15)
            print("PASS: btop UI, mouse, overlays, sorting, filter and quit",
                  flush=True)
            qmp.close()
        finally:
            try:
                process.terminate()
                process.wait(timeout=5)
            except Exception:
                process.kill()


def main():
    tmp = os.environ.get("TMPDIR")
    with tempfile.TemporaryDirectory(prefix="deltaos-btop-", dir=tmp) as td:
        run(Path(td))


if __name__ == "__main__":
    main()
