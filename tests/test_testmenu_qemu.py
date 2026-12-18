#!/usr/bin/env python3
"""QEMU test for the standalone test menu.

Checks that the old test commands are no longer accepted by the shell, then
runs /programs/debug/testmenu.elf interactively: selects a test, verifies the
menu returns after it, and exits back to the shell with q.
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
MENU_PROMPT = rb"Select test \[1-\d+, 0/q to exit\]: "
SPECIAL = {" ": ("spc", False), "+": ("equal", True),
           "%": ("5", True), ".": ("dot", False), "/": ("slash", False),
           ":": ("semicolon", True), "-": ("minus", False),
           "'": ("apostrophe", False)}


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def type_raw(guest, text):
    for ch in text:
        if ch in SPECIAL:
            name, shifted = SPECIAL[ch]
        elif ch.isascii() and ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isascii() and ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(f"no QEMU key mapping for {ch!r}")
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.09 * SCALE)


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
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT,
                                   stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            for cmd in ("schedtest", "mlfqtest", "smptest", "proctest",
                        "kthreadtest", "vmem", "heap", "exc",
                        "sched", "smp", "proc", "fonts", "fonttest",
                        "refresh", "drivers", "usb", "mouse", "fault"):
                out = guest.type_command(cmd)
                check(f"Unknown command: {cmd}".encode() in out,
                      f"old shell command {cmd} still accepted: {out!r}")

            guest.type_command("cd /programs/debug")
            type_raw(guest, "./testmenu.elf")
            guest.key("ret")
            out = guest.wait_for(MENU_PROMPT, seconds=20)
            check(b"DeltaOS test menu" in out,
                  f"test menu did not show its list: {out!r}")
            for name in (b"schedtest", b"mlfqtest", b"smptest", b"proctest",
                         b"kthreadtest", b"deltafstest", b"posixtest",
                         b"syscalltest", b"vfstest", b"lxmodtest",
                         b"lxtypetest", b"usrdrvtest", b"drmtest", b"waylandtest", b"proc",
                         b"sched", b"drm", b"dmesg", b"fonts", b"drivers",
                         b"usb", b"mouse", b"fault"):
                check(name in out, f"menu entry missing: {name!r}")

            type_raw(guest, "1")
            guest.key("ret")
            out = guest.wait_for(b"SCHED TEST: PASS", seconds=30)
            check(b"SCHED TEST: PASS" in out,
                  f"menu schedtest failed: {out!r}")
            out = guest.wait_for(MENU_PROMPT, seconds=20)
            check(b"DeltaOS test menu" in out,
                  f"menu did not return after a test: {out!r}")

            # Diagnostics entries forward to the kernel info backend.
            type_raw(guest, "proc")
            guest.key("ret")
            out = guest.wait_for(b"PROC: count=", seconds=20)
            check(b"PROC: count=" in out,
                  f"menu proc info failed: {out!r}")
            out = guest.wait_for(MENU_PROMPT, seconds=20)
            check(b"DeltaOS test menu" in out,
                  f"menu did not return after info entry: {out!r}")

            type_raw(guest, "0")
            guest.key("ret")
            out = guest.wait_for(PROMPT, seconds=20)
            check(b"Unknown command" not in out,
                  f"testmenu did not exit cleanly: {out!r}")

            print("PASS: standalone test menu, loop and removed shell commands",
                  flush=True)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-testmenu-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
