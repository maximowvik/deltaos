#!/usr/bin/env python3
"""Headless smoke test for the nano editor program (programs/nano.elf):
boot to the shell, launch ./nano.elf, verify the nano UI renders (title +
shortcut rows), then Exit with ^X and confirm we return to the shell.

Only Python stdlib is needed. Run: python3 tests/test_nano_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
"""

import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import test_status_qemu as T

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = b"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def scenario(directory):
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"

    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={directory / 'simple_disk.img'},format=raw,if=ide,index=0",
               "-boot", "order=c", "-rtc", "base=2024-02-29T12:00:00,clock=vm",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)
            print("Booted and reached shell", flush=True)

            def settle_screen(previous=None, timeout=20.0):
                """Wait until the compositor has painted a stable frame (TCG
                rendering can lag the serial prompt)."""
                until = time.monotonic() + timeout * SCALE
                cur = guest.screenshot()
                stable = 0
                while time.monotonic() < until:
                    time.sleep(0.12 * SCALE)
                    nxt = guest.screenshot()
                    if nxt == cur and (previous is None or nxt != previous):
                        stable += 1
                        if stable >= 2:
                            return nxt
                    else:
                        stable = 0
                    cur = nxt
                return cur

            # Launch nano from /programs. type_command waits for the shell
            # prompt after Enter, but nano is a full-screen TUI that only
            # returns to the shell on ^X, so send the command manually.
            def type_raw(text):
                special = {".": ("dot", False), "/": ("slash", False),
                           " ": ("spc", False), ":": ("semicolon", True),
                           "-": ("minus", False)}
                for ch in text:
                    if ch in special:
                        name, shifted = special[ch]
                    else:
                        name, shifted = ch.lower(), ch.isupper()
                    guest.key(name, shifted)
                    guest.wait_for(re.escape(ch.encode()))
                    time.sleep(0.09 * SCALE)
                guest.key("ret")

            def launch_nano(fname=""):
                type_raw(f"./nano.elf {fname}".rstrip())
                # after Enter, the shell executes ./nano.elf; wait for the
                # Meteorit TUI window to be created and painted (TCG is slow).
                time.sleep(6.0 * SCALE)

            # From the volume root ./nano.elf must resolve via the
            # /programs fallback without printing a misleading
            # "cannot open or read" error; touch at root must be clean too.
            touch_out = guest.type_command("touch rootcheck.txt")
            check(touch_out == b"",
                  f"touch from root printed an error: {touch_out!r}")
            launch_nano()
            time.sleep(0.6 * SCALE)
            qmp.command("send-key", {"keys": [
                {"type": "qcode", "data": "ctrl"},
                {"type": "qcode", "data": "x"},
            ], "hold-time": 50})
            guest.wait_for(re.escape(PROMPT), seconds=30)
            boot_output = (directory / "serial.log").read_bytes()
            check(b"cannot open or read file: ./nano.elf" not in boot_output,
                  "fallback printed a misleading ./nano.elf error")
            check(b"exec: cannot run" not in boot_output,
                  "fallback did not run /programs/nano.elf")

            out = guest.type_command("cd programs")
            print(f"cd programs -> {out!r}", flush=True)
            pre_screen = settle_screen()
            launch_nano()
            print("launched ./nano.elf", flush=True)

            # screenshot for the render check
            pix = guest.screenshot()

            # nano render check with the real framebuffer geometry
            # (12x24 px cells). The curses shim paints the title and the
            # shortcut/status rows as text on a dark background; the edit
            # area of an empty buffer stays empty. Assert that those bands
            # actually contain glyph pixels instead of pinning exact palette
            # colours (the shim does not fill window backgrounds).
            CELL_W, CELL_H = 12, 24
            def cell_rgb(x, y):
                fx, fy = x * CELL_W + 6, y * CELL_H + 12
                return tuple(pix[(fy * T.SCREEN_W + fx) * 3:(fy * T.SCREEN_W + fx) * 3 + 3])

            def band_ink(y0, y1, cols=60):
                ink = 0
                for y in range(y0, y1):
                    for x in range(cols):
                        r, g, b = cell_rgb(x, y)
                        if r + g + b > 90:
                            ink += 1
                return ink

            check(band_ink(0, 1) > 2, "nano title row has no glyphs")
            rows = T.SCREEN_H // CELL_H
            check(band_ink(rows - 3, rows) > 4, "nano shortcut/status rows have no glyphs")

            # Exit via ^X (Ctrl+X). send-key presses ctrl+x together and releases.
            qmp.command("send-key", {"keys": [
                {"type": "qcode", "data": "ctrl"},
                {"type": "qcode", "data": "x"},
            ], "hold-time": 50})
            time.sleep(0.3 * SCALE)
            # nano returns to the shell
            result = guest.wait_for(re.escape(PROMPT), seconds=30)
            print(f"returned to shell after ^X: {result!r}", flush=True)
            check(result.startswith(b"\n"),
                  "expected a fresh prompt line after nano ^X exit")

            # The shell/desktop screen captured before launch must come back
            # after nano exits (alternate-screen behaviour), not stay black.
            post_screen = settle_screen(pix)

            def row_ink(screen, y):
                ink = 0
                for x in range(66):
                    for dy in range(24):
                        for dx in range(12):
                            off = ((y * 24 + dy) * T.SCREEN_W + x * 12 + dx) * 3
                            if sum(screen[off:off + 3]) > 250:
                                ink += 1
                return ink

            before = [row_ink(pre_screen, y) for y in range(1, 6)]
            after = [row_ink(post_screen, y) for y in range(1, 6)]
            check(before == after,
                  f"shell screen not restored after nano: {before} != {after}")
            print("shell screen restored after nano exit", flush=True)

            # ---- feature: open/create a file passed as an argument ----
            # ./nano.elf newfile.txt should start an empty buffer whose
            # Write Out (^O) creates the file. Exit ^X should not create it
            # (nano only writes on ^O) — but the arg itself must no longer
            # print "usage". We verify it runs by checking we come back to
            # the prompt, then we do a ^O round-trip in the next step.
            launch_nano("extern.txt")
            time.sleep(0.7 * SCALE)
            qmp.command("send-key", {"keys": [
                {"type": "qcode", "data": "ctrl"},
                {"type": "qcode", "data": "x"},
            ], "hold-time": 50})
            time.sleep(0.3 * SCALE)
            res_arg = guest.wait_for(re.escape(PROMPT), seconds=30)
            print(f"nano opened with arg and ^X-exited: {res_arg!r}", flush=True)

            # ---- round-trip: edit a file given on the command line ----
            # Open extern.txt via the argument, type text, ^O writes it
            # straight to that name (no filename prompt when one is set).
            launch_nano("extern.txt")
            time.sleep(0.9 * SCALE)  # let nano own the screen

            def tui_text(text):
                """Send printable keys to the full-screen program (no echo)."""
                special = {".": ("dot", False), "/": ("slash", False),
                           " ": ("spc", False), "-": ("minus", False),
                           "+": ("equal", True), "_": ("minus", True)}
                for ch in text:
                    if ch in special:
                        name, shifted = special[ch]
                    else:
                        name, shifted = ch.lower(), ch.isupper()
                    guest.key(name, shifted)
                    time.sleep(0.09 * SCALE)

            def tui_ctrl(letter):
                qmp.command("send-key", {"keys": [
                    {"type": "qcode", "data": "ctrl"},
                    {"type": "qcode", "data": letter},
                ], "hold-time": 50})
                time.sleep(0.25 * SCALE)

            # type "hello", then verify the visible cursor and that
            # Backspace redraws the cell it clears (nano updates lines
            # incrementally, without a full refresh).
            tui_text("hello")
            time.sleep(1.0 * SCALE)

            def check_edit_state(tag, expect_cursor):
                shot = guest.screenshot()

                def cell_ink(x, y):
                    ink = 0
                    for dy in range(24):
                        for dx in range(12):
                            fx, fy = x * 12 + dx, y * 24 + dy
                            off = (fy * T.SCREEN_W + fx) * 3
                            if sum(shot[off:off + 3]) > 90:
                                ink += 1
                    return ink

                # The TUI cursor is an inverted cell (solid fg-colour block
                # on the edit row), not the legacy yellow underline.
                cursors = []
                for x in range(66):
                    bright = 0
                    for dy in range(24):
                        for dx in range(12):
                            fx, fy = x * 12 + dx, 24 + dy
                            off = (fy * T.SCREEN_W + fx) * 3
                            r, g, b = shot[off], shot[off + 1], shot[off + 2]
                            if r > 150 and g > 150 and b > 150:
                                bright += 1
                    if bright > 150:
                        cursors.append(x)
                check(cursors == [expect_cursor],
                      f"{tag}: cursor at {cursors}, expected [{expect_cursor}]")
                return cell_ink

            ink = check_edit_state("after hello", 5)
            check(all(ink(x, 1) > 5 for x in range(5)),
                  "typed text is not visible in the edit window")
            guest.key("backspace")
            time.sleep(0.8 * SCALE)
            ink = check_edit_state("after backspace", 4)
            check(ink(5, 1) == 0,
                  "backspace left the deleted glyph on screen")

            # Arrow keys move the cursor: Left before the final "l", type y,
            # then Right to the end and type x => "helylx".
            guest.key("left")
            time.sleep(0.5 * SCALE)
            tui_text("y")
            guest.key("right")
            time.sleep(0.5 * SCALE)
            tui_text("x")
            time.sleep(0.8 * SCALE)

            guest.key("ret")
            time.sleep(0.2 * SCALE)
            # ^O -> WriteOut prompt (pre-filled with extern.txt from the arg)
            tui_ctrl("o")
            time.sleep(0.2 * SCALE)
            # keep the prefilled name: just press Enter
            guest.key("ret")
            time.sleep(0.6 * SCALE)
            # exit ^X
            tui_ctrl("x")
            result2 = guest.wait_for(re.escape(PROMPT), seconds=30)
            print(f"returned to shell after save+exit: {result2!r}", flush=True)

            # verify the file on the disk image
            out = guest.type_command("ls")
            print(f"ls -> {out!r}", flush=True)
            check(b"extern" in out.lower() and b".txt" in out.lower(),
                  f"extern.txt not seen by ls: {out!r}")
            # cat it to confirm content
            out2 = guest.type_command("cat extern.TXT")
            print(f"cat -> {out2!r}", flush=True)
            check(b"helylx" in out2,
                  f"cat extern.txt should contain 'helylx' after arrows: {out2!r}")
            check(b"hello" not in out2,
                  f"backspace/arrows left 'hello' in extern.txt: {out2!r}")

            # ---- reopen an existing file through the argument ----
            # The contents must actually be loaded and rendered, not just
            # the filename accepted.
            launch_nano("extern.txt")
            time.sleep(0.9 * SCALE)
            ink = check_edit_state("reopened extern.txt", 0)
            check(all(ink(x, 1) > 5 for x in range(6)),
                  "reopened file contents are not visible")
            qmp.command("send-key", {"keys": [
                {"type": "qcode", "data": "ctrl"},
                {"type": "qcode", "data": "x"},
            ], "hold-time": 50})
            result3 = guest.wait_for(re.escape(PROMPT), seconds=30)
            print(f"reopened extern.txt and exited: {result3!r}", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-nano-", dir=temp_base) as tmp:
            directory = Path(tmp)
            build = directory / "build"
            # Build a fresh disk image (with nano) into the temp dir.
            subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                           cwd=ROOT, check=True, timeout=240 * SCALE)
            boot = build / "simple_disk.img"
            if not boot.exists():
                raise RuntimeError("simple_disk.img missing after build")
            import shutil
            shutil.copy(boot, directory / "simple_disk.img")
            scenario(directory)
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: nano smoke test (launch, UI, ^X exit, write+read file)")
    return 0


if __name__ == "__main__":
    sys.exit(main())