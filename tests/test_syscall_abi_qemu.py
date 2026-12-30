#!/usr/bin/env python3
"""QEMU integration test for SYS-003: user <-> kernel syscall boundary.

Runs syscall_abi_test.elf in ring3 and verifies:
  * register/RSP/RFLAGS preservation across SYSCALL/SYSRETQ;
  * repeated user -> kernel -> user transitions;
  * argument and user-pointer error handling without a kernel fault;
  * the shell survives after the test.

Uses only the Python standard library plus helpers from test_status_qemu.py.
"""

import os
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


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base_disk = build / "simple_disk.img"
    exfatfs = build / "exfatfs"
    check(base_disk.is_file(), "simple_disk.img was not created")
    check(exfatfs.is_file(), "exfatfs tool was not built")

    disk = directory / "syscallabi.img"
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
            time.sleep(2.0 * SCALE)
            if serial.exists():
                guest.pos = serial.stat().st_size

            guest.type_command("/programs/syscall_abi_test.elf")
            guest.wait_for(b"SYSCALL_ABI_TEST: PASS", seconds=60)
            serial_data = serial.read_bytes()
            check(b"SYSCALL_ABI_TEST: FAIL" not in serial_data,
                  "user program reported a syscall ABI failure")
            check(b"PANIC" not in serial_data and b"BSOD" not in serial_data,
                  "kernel failure marker after syscall test")
            debug_data = debugcon.read_bytes() if debugcon.exists() else b""
            check(b"user-fault" not in debug_data, "unexpected user fault")
            check(b"![exc]" not in debug_data, "unexpected kernel exception")

            time.sleep(0.3 * SCALE)
            guest.pos = serial.stat().st_size
            out = guest.type_command("ls /programs")
            check(b"syscall_abi_test.elf" in out,
                  f"shell unhealthy after syscall test: {out!r}")
            print("PASS: syscall ABI user/kernel roundtrip and arg errors",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-syscallabi-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
