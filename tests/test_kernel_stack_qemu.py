#!/usr/bin/env python3
"""QEMU test: per-task kernel stacks, guard pages and IST stacks (stages 2/5)."""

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


def wait_debug(path, patterns, seconds=20):
    until = time.monotonic() + seconds * SCALE
    data = b""
    while time.monotonic() < until:
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            data = b""
        if all(p.search(data) for p in patterns):
            return data
        time.sleep(0.05)
    raise AssertionError(
        f"debugcon patterns {patterns!r} missing; tail={data[-1500:]!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "serial.log"
    debug = directory / "debug.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-debugcon", f"file:{debug}",
               "-global", "isa-debugcon.iobase=0xE9",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT,
                                   stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(PROMPT, seconds=90)

            wait_debug(debug, [
                re.compile(rb"\[kstack\] \d+ slots x 16 KiB, guard pages "
                           rb"unmapped at 0x[0-9a-f]+\.\.0x[0-9a-f]+"),
                re.compile(rb"\[kstack\] IST stacks: 3 x 8 KiB at "
                           rb"0xe00c0000"),
                re.compile(rb"\[ist\] configured IST1=#DF IST2=#NMI "
                           rb"IST3=#MC \(8 KiB each\)"),
                re.compile(rb"\[exc\] stack 0x[0-9a-f]+-0x[0-9a-f]+ "
                           rb"guard=0x[0-9a-f]+\(on\) canary=ok"),
            ])

            out = guest.type_command(
                "/programs/debug/testmenu.elf schedtest")
            check(re.search(rb"SCHED TEST: PASS", out) is not None,
                  f"schedtest failed: {out!r}")
            out = guest.type_command(
                "/programs/debug/testmenu.elf proctest")
            check(re.search(rb"PROC TEST: PASS", out) is not None,
                  f"proctest failed: {out!r}")
            out = guest.type_command("/programs/ringtest.elf ok")
            check(b"RINGTEST: ring3 ok" in out,
                  f"shell stopped working after stack tests: {out!r}")

            data = wait_debug(debug, [re.compile(rb"\[prog\] pid=1 start")])
            check(b"stack-overflow" not in data,
                  f"kernel stack overflow logged: {data[-1000:]!r}")
            check(b"user-fault" not in data,
                  f"unexpected user fault: {data[-1000:]!r}")
            print("PASS: kernel stacks, guard pages and IST stacks",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-kstack-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    main()
