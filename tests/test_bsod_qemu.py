#!/usr/bin/env python3
"""QEMU integration test for the DeltaOS BSOD and /programs/debug/bsod.elf.

Boots the HDD image, launches /programs/debug/bsod.elf with an explicit
error code, verifies the serial report and blue-screen framebuffer colors.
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
QEMU = os.environ.get("QEMU", "qemu-system-i386")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def type_raw(guest, text):
    special = {" ": ("spc", False), ".": ("dot", False),
               "/": ("slash", False), "-": ("minus", False),
               ":": ("semicolon", True)}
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
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)
            guest.type_command("cd /programs/debug")
            type_raw(guest, "./bsod.elf 0x00000003")
            guest.wait_for(
                rb"DELTAOS_BSOD: code=0x00000003 name=DEBUG_TRIGGER",
                seconds=20)
            guest.wait_for(rb"STOP CODE: 0x00000003", seconds=10)
            guest.wait_for(rb"WHAT FAILED: DEBUG_TRIGGER", seconds=10)

            # The screen must be the blue BSOD with bright text.
            shot = guest.screenshot()
            px = shot[(590 * 800 + 790) * 3:(590 * 800 + 790) * 3 + 3]
            check(px[2] > 120 and px[0] < 40 and px[1] < 40,
                  f"BSOD background is not blue: {tuple(px)!r}")
            bright = sum(1 for i in range(0, len(shot), 3)
                         if shot[i] > 180 and shot[i + 1] > 180 and
                         shot[i + 2] > 180)
            check(bright > 200, f"BSOD text did not render (bright={bright})")
            print("PASS: BSOD screen and /programs/debug/bsod.elf", flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-1500:]!r}",
                      file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-1500:]}",
                  file=sys.stderr)
            raise
        finally:
            if qmp is not None:
                qmp.close()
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
        with tempfile.TemporaryDirectory(prefix="deltaos-bsod-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
