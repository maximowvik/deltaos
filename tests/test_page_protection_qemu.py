#!/usr/bin/env python3
"""QEMU integration test for user-page protection (NX/ELF-001/W^X).

Checks two ring3 fault cases:
  * writing to a read-only .text page -> #PF err=0x7, process killed,
    shell survives;
  * executing code on the stack (NX page) -> #PF err=0x15,
    process killed, shell survives.

Builds into a temporary directory and uses only the Python standard library
plus helpers from test_status_qemu.py.
"""

import os
import re
import shutil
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


def wait_debug(path, pattern, seconds=30):
    """Wait until the kernel debugcon log contains pattern."""
    until = time.monotonic() + seconds * SCALE
    while time.monotonic() < until:
        if path.exists():
            data = path.read_bytes()
            match = re.search(pattern, data)
            if match:
                return data, match
        time.sleep(0.1)
    data = path.read_bytes() if path.exists() else b""
    raise TimeoutError(f"debugcon wait for {pattern!r} timed out; "
                       f"tail={data[-1000:]!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base_disk = build / "simple_disk.img"
    exfatfs = build / "exfatfs"
    check(base_disk.is_file(), "simple_disk.img was not created")
    check(exfatfs.is_file(), "exfatfs tool was not built")

    # The default cmd.link is level=manual: enable cmd.elf as the serial session
    # in this disposable disk image only, so the test can type commands.
    disk = directory / "pageprot.img"
    shutil.copyfile(base_disk, disk)
    cmd_link = directory / "cmd.link"
    cmd_link.write_text(
        "# test image: run DeltaTerminal as the session for serial input\n"
        "level=manual\nsession=1\nexec=/system/bin/cmd.elf\n",
        encoding="utf-8")
    subprocess.run([str(exfatfs), "put", str(disk), "1048576",
                    str(cmd_link), "/etc/services/cmd.link"],
                   cwd=ROOT, check=True, timeout=60 * SCALE)

    serial = directory / "serial.log"
    debugcon = directory / "debugcon.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-17T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-debugcon", f"file:{debugcon}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=120)
            # Let meteoritd/WM map and focus the DeltaTerminal window before
            # sending PS/2 keys; then ignore all boot lines already in serial.
            time.sleep(2.0 * SCALE)
            if serial.exists():
                guest.pos = serial.stat().st_size

            # Console ELF launches run in a separate DeltaTerminal window; the
            # current prompt returns immediately, so verify the child's serial
            # marker and the kernel #PF in debugcon.
            guest.type_command("/programs/ro_fault_test.elf")
            guest.wait_for(b"RO_FAULT_TEST: attempting write", seconds=30)
            wait_debug(debugcon,
                       rb"user-fault vector=14[^\n]*err=0x7\b", seconds=30)
            wait_debug(debugcon,
                       rb"exit name=ro_fault_test\.elf status=142", seconds=30)
            check(b"RO_FAULT_TEST: NO_FAULT" not in serial.read_bytes(),
                  "write to read-only text did not fault")
            time.sleep(0.3 * SCALE)
            guest.pos = serial.stat().st_size

            guest.type_command("/programs/nx_fault_test.elf")
            guest.wait_for(b"NX_FAULT_TEST: data RW ok", seconds=30)
            guest.wait_for(b"NX_FAULT_TEST: attempting execute", seconds=30)
            wait_debug(debugcon,
                       rb"user-fault vector=14[^\n]*err=0x15\b", seconds=30)
            wait_debug(debugcon,
                       rb"exit name=nx_fault_test\.elf status=142", seconds=30)
            serial_nx = serial.read_bytes()
            check(b"NX_FAULT_TEST: NO_FAULT" not in serial_nx,
                  "execution from NX stack did not fault")
            check(b"data RW ok" in serial_nx and
                  b"DATA_READ_FAIL" not in serial_nx and
                  b"DATA_WRITE_FAIL" not in serial_nx,
                  "ELF RW data segment check failed")
            time.sleep(0.3 * SCALE)
            guest.pos = serial.stat().st_size

            out = guest.type_command("ls /programs")
            check(b"ro_fault_test.elf" in out and
                  b"nx_fault_test.elf" in out,
                  f"shell/programs unhealthy after faults: {out!r}")
            serial_text = serial.read_bytes()
            check(b"PANIC" not in serial_text and b"BSOD" not in serial_text,
                  "kernel failure marker after ring3 faults")
            print("PASS: ring3 RO-write and NX-execution page faults",
                  flush=True)
        finally:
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
        with tempfile.TemporaryDirectory(prefix="deltaos-pageprot-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
