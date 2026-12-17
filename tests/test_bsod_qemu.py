#!/usr/bin/env python3
"""QEMU integration tests for the DeltaOS BSOD and power/CAD handling.

Builds one image, then checks:
  * BSOD screen and /programs/debug/testmenu.elf bsod serial/framebuffer output;
  * Ctrl+Alt+Del on the BSOD reboots (with -no-reboot QEMU exits);
  * ACPI power button on the BSOD powers off the VM (QEMU exits);
  * ACPI power button during normal shell operation powers off the VM.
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


def start_vm(directory, disk, tag):
    serial = directory / f"serial-{tag}.log"
    qmp_path = directory / f"qmp-{tag}.sock"
    qemu_log = directory / f"qemu-{tag}.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        return process, qmp, guest, serial, log, qemu_log
    except Exception:
        process.terminate()
        log.close()
        raise


def stop_vm(process, qmp, log):
    try:
        if qmp is not None:
            qmp.close()
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def wait_serial(serial, process, pattern, seconds=10):
    deadline = time.monotonic() + seconds * SCALE
    data = b""
    while time.monotonic() < deadline:
        data = serial.read_bytes() if serial.exists() else b""
        if re.search(pattern, data):
            return data
        if process.poll() is not None:
            data = serial.read_bytes() if serial.exists() else b""
            if re.search(pattern, data):
                return data
            raise RuntimeError(
                f"QEMU exited ({process.returncode}) before {pattern!r}; "
                f"tail={data[-1000:]!r}")
        time.sleep(0.05)
    raise TimeoutError(
        f"serial wait for {pattern!r} timed out; tail={data[-1000:]!r}")


def wait_qemu_exit(process, tag):
    try:
        code = process.wait(timeout=15 * SCALE)
    except subprocess.TimeoutExpired:
        raise AssertionError(f"{tag}: QEMU did not exit after reset/poweroff")
    return code


def trigger_bsod(guest):
    guest.type_command("cd /programs/debug")
    type_raw(guest, "./testmenu.elf bsod 0x00000003")
    guest.wait_for(rb"DELTAOS_BSOD: code=0x00000003 name=DEBUG_TRIGGER",
                   seconds=20)
    guest.wait_for(rb"STOP CODE: 0x00000003", seconds=10)
    guest.wait_for(rb"WHAT FAILED: DEBUG_TRIGGER", seconds=10)


def scenario_display_and_cad(directory, disk):
    process, qmp, guest, serial, log, qemu_log = start_vm(directory, disk, "cad")
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)
        trigger_bsod(guest)

        shot = guest.screenshot()
        px_off = ((T.SCREEN_H - 10) * T.SCREEN_W + (T.SCREEN_W - 10)) * 3
        px = shot[px_off:px_off + 3]
        check(px[2] > 120 and px[0] < 40 and px[1] < 40,
              f"BSOD background is not blue: {tuple(px)!r}")
        bright = sum(1 for i in range(0, len(shot), 3)
                     if shot[i] > 180 and shot[i + 1] > 180 and
                     shot[i + 2] > 180)
        check(bright > 200, f"BSOD text did not render (bright={bright})")

        qmp.command("send-key", {
            "keys": [{"type": "qcode", "data": "ctrl"},
                     {"type": "qcode", "data": "alt"},
                     {"type": "qcode", "data": "delete"}],
            "hold-time": 100,
        })
        wait_serial(serial, process, rb"DELTAOS_BSOD: Ctrl\+Alt\+Del reboot", 10)
        wait_qemu_exit(process, "Ctrl+Alt+Del")
        print("PASS: BSOD screen, /programs/debug/testmenu.elf bsod and Ctrl+Alt+Del reboot",
              flush=True)
    except Exception:
        if serial.exists():
            print(f"Serial tail: {serial.read_bytes()[-1500:]!r}",
                  file=sys.stderr)
        log.flush()
        print(f"QEMU log: {qemu_log.read_text(errors='replace')[-1500:]}",
              file=sys.stderr)
        raise
    finally:
        stop_vm(process, qmp, log)


def scenario_bsod_powerdown(directory, disk):
    process, qmp, guest, serial, log, qemu_log = start_vm(directory, disk,
                                                           "bsod-power")
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)
        trigger_bsod(guest)
        qmp.command("system_powerdown")
        wait_serial(serial, process, rb"DELTAOS_BSOD: power button -> poweroff", 10)
        wait_qemu_exit(process, "BSOD ACPI shutdown")
        print("PASS: ACPI power button powers off from BSOD", flush=True)
    except Exception:
        if serial.exists():
            print(f"Serial tail: {serial.read_bytes()[-1500:]!r}",
                  file=sys.stderr)
        log.flush()
        print(f"QEMU log: {qemu_log.read_text(errors='replace')[-1500:]}",
              file=sys.stderr)
        raise
    finally:
        stop_vm(process, qmp, log)


def scenario_normal_powerdown(directory, disk):
    process, qmp, guest, serial, log, qemu_log = start_vm(directory, disk,
                                                           "normal-power")
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)
        dmesg = guest.type_command("/programs/debug/testmenu.elf dmesg")
        check(b"[acpi] FADT:" in dmesg, "ACPI FADT fields are not logged")
        check(b"[acpi] S5 SLP_TYP=" in dmesg, "ACPI _S5 SLP_TYP was not parsed")
        check(b"[acpi] ACPI mode" in dmesg,
              "ACPI mode/SCI_EN status is not logged")
        check(b"[acpi] SCI installed on IRQ" in dmesg,
              "ACPI SCI IRQ was not installed")
        qmp.command("system_powerdown")
        wait_serial(serial, process, rb"DELTAOS_ACPI: power button -> poweroff", 10)
        wait_qemu_exit(process, "normal ACPI shutdown")
        print("PASS: ACPI SCI power button powers off during normal operation",
              flush=True)
    except Exception:
        if serial.exists():
            print(f"Serial tail: {serial.read_bytes()[-1500:]!r}",
                  file=sys.stderr)
        log.flush()
        print(f"QEMU log: {qemu_log.read_text(errors='replace')[-1500:]}",
              file=sys.stderr)
        raise
    finally:
        stop_vm(process, qmp, log)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")
    scenario_display_and_cad(directory, disk)
    scenario_bsod_powerdown(directory, disk)
    scenario_normal_powerdown(directory, disk)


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
