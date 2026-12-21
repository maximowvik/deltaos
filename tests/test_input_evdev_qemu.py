#!/usr/bin/env python3
"""QEMU test for TODO 4.3: evdev input layer and /system/services/compositor.

Checks:
  * /system/services/compositor contains compositor.elf, compositor.drv, compositor.dsys;
  * /dev/input exposes event0 (keyboard), event1 (pointer), event2 (touch);
  * compositor.elf parses .dsys, initializes Wayland/DRM backend, input
    devices/seats, and loads/unloads compositor.drv as a user-space driver;
  * testmenu.elf evdevtest verifies the device table, touch injection,
    /dev/input/event2 read via devfs, virtual seat1 + dinput routing and a
    real keyboard event from event0.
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


def type_raw(guest, text):
    special = {".": ("dot", False), "/": ("slash", False),
               " ": ("spc", False), "-": ("minus", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        elif ch.isascii() and ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isascii() and ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(f"no QEMU key mapping for {ch!r}")
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.08 * SCALE)
    guest.key("ret")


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

            out = guest.type_command("ls /system/services/compositor")
            for name in (b"compositor.elf", b"compositor.drv",
                         b"compositor.dsys"):
                check(name in out,
                      f"/system/services/compositor lacks {name!r}: {out!r}")
            out = guest.type_command("/system/services/compositor/compositor.elf")
            check(b"COMPOSITOR: dsys name=compositor ver=1.0.0 "
                  b"elf=compositor.elf drv=compositor.drv abi=1" in out,
                  f"compositor dsys output mismatch: {out!r}")
            check(b"COMPOSITOR READY dsys=1 drm=1 files=1 devices=3 "
                  b"seats=1" in out,
                  f"compositor init failed: {out!r}")

            out = guest.type_command("/system/services/compositor/compositor.elf driver")
            check(b"COMPOSITOR DRIVER: state=RUNNING" in out,
                  f"compositor driver did not start: {out!r}")
            check(b"COMPOSITOR DRIVER: unload=0" in out,
                  f"compositor driver did not unload: {out!r}")

            guest.type_command("cd /programs/debug")
            type_raw(guest, "./testmenu.elf evdevtest")
            out = guest.wait_for(rb"EVDEV KEY READY\n", seconds=40)
            out = out.replace(b"\r", b"")
            check(b"EVDEV COUNT:" in out and b"EVDEV COUNT:0" not in out,
                  f"evdev device count invalid: {out!r}")
            for what in (b"EVDEV VFS: ok", b"EVDEV TOUCH: ok",
                         b"EVDEV DEVFS: ok", b"FAIL:"):
                if what == b"FAIL:":
                    check(what not in out,
                          f"evdevtest virtual checks failed: {out!r}")
                else:
                    check(what in out,
                          f"evdevtest missing {what!r}: {out!r}")

            guest.key("a")
            out = guest.wait_for(rb"EVDEV TEST: PASS\n", seconds=20)
            out = out.replace(b"\r", b"")
            check(b"EVDEV KEY:1:30:1" in out,
                  f"keyboard evdev event mismatch: {out!r}")
            check(b"FAIL:" not in out,
                  f"evdevtest reported failure: {out!r}")
            guest.wait_for(PROMPT, seconds=20)

            print("PASS: evdev devices, compositor package and "
                  "dinput routing in QEMU", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-input-evdev-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
