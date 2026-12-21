#!/usr/bin/env python3
"""Headless QEMU test for the OpenGL-rendered interactive shell.

Verifies that /system/bin/shell.elf draws the console through the DRM/OpenGL
renderer from the kernel text snapshot:
  * the status bar comes from the GL renderer and still has both labels;
  * command output is rasterised as GL glyphs into the DRM framebuffer;
  * the shell input cursor is drawn as the yellow underline;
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


def console_region(pixels):
    return T.region(pixels, 0, 24, T.SCREEN_W, T.SCREEN_H)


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
            time.sleep(0.35 * SCALE)
            base = guest.screenshot()

            # Row 0 is drawn by the OpenGL shell from snapshot status cells.
            T.verify_bar(base, "GL shell")

            # Console rows must contain actual GL glyph pixels.
            console = console_region(base)
            ink = sum(1 for i in range(0, len(console), 3)
                      if console[i] + console[i + 1] + console[i + 2] > 250)
            check(ink > 1500, f"GL shell console has too few glyph pixels: {ink}")

            # The shell cursor is the yellow underline drawn by shgl_render.
            yellow = 0
            for y in range(24, T.SCREEN_H):
                for x in range(0, T.SCREEN_W, 2):
                    off = (y * T.SCREEN_W + x) * 3
                    r, g, b = base[off], base[off + 1], base[off + 2]
                    if r > 200 and g > 200 and b < 170:
                        yellow += 1
            check(yellow > 8, f"GL shell cursor underline not visible: {yellow}")

            # PageUp scrolls the GL-rendered history; PageDown returns to the
            # live console view exactly. На 1280x1024 полная перерисовка под
            # TCG занимает заметное время, поэтому ждём завершения анимации.
            guest.key("pgup")
            until = time.monotonic() + 10.0 * SCALE
            up = console_region(guest.screenshot())
            while up == console and time.monotonic() < until:
                time.sleep(0.1 * SCALE)
                up = console_region(guest.screenshot())
            check(up != console, "PageUp did not scroll the GL shell view")

            guest.key("pgdn")
            until = time.monotonic() + 10.0 * SCALE
            back = console_region(guest.screenshot())
            while back != console and time.monotonic() < until:
                time.sleep(0.1 * SCALE)
                back = console_region(guest.screenshot())
            check(back == console,
                  "PageDown did not restore the GL shell live view")

            print("PASS: OpenGL-rendered shell text, cursor and scrollback")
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
