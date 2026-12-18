#!/usr/bin/env python3
"""USB UHCI/OHCI/EHCI/xHCI, hub and HID boot keyboard integration test.

Builds one disk image, then boots it under QEMU:
  * with a keyboard on a root UHCI port;
  * with a USB hub on port 1 and the keyboard on hub port 1.1;
  * with an OHCI controller and a keyboard on its root port;
  * with an EHCI controller and a keyboard on its root port;
  * with an xHCI controller and a keyboard on its root port.

In every case the shell `usb` command must confirm that the keyboard was
enumerated and that key events arrived through the USB interrupt endpoint.
In the hub case the test also holds 'a' for 850 ms and checks that the
keyboard auto-repeat generated several additional characters.

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py. Run from any directory:
python3 tests/test_usb_keyboard_qemu.py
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
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run_case(directory, name, extra_usb, expect_hubs, test_repeat,
             legacy_usb=True):
    serial = directory / f"{name}.serial.log"
    qmp_path = directory / f"{name}.qmp.sock"
    qemu_log = directory / f"{name}.qemu.log"
    disk = directory / "build" / "simple_disk.img"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c"] + (["-usb"] if legacy_usb else []) + extra_usb + [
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

            out = guest.type_command("/programs/debug/testmenu.elf usb")
            match = re.search(
                rb"USB: controllers=1 keyboard=yes reports=(\d+) "
                rb"keys=(\d+) hubs=(\d+)", out)
            check(match is not None,
                  f"{name}: unexpected `usb` output: {out!r}")
            reports = int(match.group(1))
            keys = int(match.group(2))
            hubs = int(match.group(3))
            check(reports >= 1,
                  f"{name}: USB interrupt reports were not received: {out!r}")
            check(keys >= 4,
                  f"{name}: USB key events did not reach the decoder: {out!r}")
            check(hubs == expect_hubs,
                  f"{name}: expected {expect_hubs} hub(s), got {hubs}: {out!r}")

            if test_repeat:
                qmp.command("send-key", {
                    "keys": [{"type": "qcode", "data": "a"}],
                    "hold-time": 850,
                })
                time.sleep(1.0 * SCALE)
                guest.key("ret")
                repeated = guest.wait_for(PROMPT, seconds=20)
                m = re.search(rb"Unknown command: (a+)\r?\n", repeated)
                check(m is not None and len(m.group(1)) >= 2,
                      f"{name}: auto-repeat did not generate extra keys: "
                      f"{repeated!r}")

            print(f"PASS: USB {name} enumeration and input"
                  + (" + auto-repeat" if test_repeat else ""), flush=True)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    check((build / "simple_disk.img").is_file(),
          "simple_disk.img was not created")

    run_case(directory, "root", ["-device", "usb-kbd"], 0, False)
    run_case(directory, "hub",
             ["-device", "usb-hub,bus=usb-bus.0,port=1",
              "-device", "usb-kbd,bus=usb-bus.0,port=1.1"],
             1, True)
    run_case(directory, "ohci",
             ["-device", "pci-ohci,id=ohci",
              "-device", "usb-kbd,bus=ohci.0"], 0, False, legacy_usb=False)
    run_case(directory, "ehci",
             ["-device", "usb-ehci,id=ehci",
              "-device", "usb-kbd,bus=ehci.0"], 0, False, legacy_usb=False)
    run_case(directory, "xhci",
             ["-device", "qemu-xhci,id=xhci",
              "-device", "usb-kbd,bus=xhci.0"], 0, False, legacy_usb=False)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-usb-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()
