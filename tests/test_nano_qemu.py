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
QEMU = os.environ.get("QEMU", "qemu-system-i386")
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
                # after Enter, the shell executes ./nano.elf; wait a moment
                # for nano to own the screen (no prompt echo in TUI mode).
                time.sleep(1.0 * SCALE)

            out = guest.type_command("cd programs")
            print(f"cd programs -> {out!r}", flush=True)
            launch_nano()
            print("launched ./nano.elf", flush=True)

            # screenshot for the render check
            pix = guest.screenshot()

            # nano render check with correct geometry: 800x600 framebuffer,
            # 12px cells horizontally, 24px rows. Title bar = row 0 (light
            # cyan bg), edit area = row 1..21 (blue), shortcut/status rows
            # (22..24) = white.
            CELL_W, CELL_H = 12, 24
            def cell_rgb(x, y):
                fx, fy = x * CELL_W + 6, y * CELL_H + 12
                return tuple(pix[(fy * 800 + fx) * 3:(fy * 800 + fx) * 3 + 3])

            title = cell_rgb(1, 0)
            edit = cell_rgb(1, 4)
            status = cell_rgb(1, 22)
            short1 = cell_rgb(1, 23)
            # title (light cyan ~ (87,255,255)) differs from edit (blue)
            check(abs(title[0] - edit[0]) + abs(title[1] - edit[1]) + abs(title[2] - edit[2]) > 50,
                  f"title bar not distinct from edit area: title={title} edit={edit}")
            # status + shortcut rows distinct from blue edit area
            def dist(a, b):
                return abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2])
            for name, c in (("status", status), ("shortcut1", short1)):
                check(dist(c, edit) > 50,
                      f"{name} row not distinct from edit area: {c} vs edit={edit}")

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

            # type "hello"
            tui_text("hello")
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
            check(b"hello" in out2, f"cat extern.txt missing 'hello': {out2!r}")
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
            # Build fresh disk image (with nano) into the temp dir.
            subprocess.run(["make", "all"],
                           cwd=ROOT, check=True, timeout=240 * SCALE)
            if not (ROOT / "distr/simple_disk.img").exists():
                raise RuntimeError("distr/simple_disk.img missing after build")
            # copy the built image into the temp dir (canonical for the test)
            (directory := Path(tmp))
            import shutil
            shutil.copy(ROOT / "distr/simple_disk.img",
                        directory / "simple_disk.img")
            scenario(directory)
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: nano smoke test (launch, UI, ^X exit, write+read file)")
    return 0


if __name__ == "__main__":
    sys.exit(main())