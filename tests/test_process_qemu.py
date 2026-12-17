#!/usr/bin/env python3
"""QEMU integration test for process management (TODO 1.5.1).

Boots the image, checks the initial `proc` table (init pid 1), runs
`testmenu.elf proctest` twice (fork/exec/wait/exit + process groups via scheduler
tasks) and verifies that the shell process is healthy afterwards.
"""

import os
import re
import subprocess
import sys
import tempfile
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

            out = guest.type_command("/programs/debug/testmenu.elf proc")
            check(re.search(rb"PROC: count=\d+ current=\d+ last_exit=0", out)
                  is not None,
                  f"unexpected initial `proc` output: {out!r}")
            check(b"pid=1 ppid=0 pgid=1 state=running task=1" in out and
                  b"name=init" in out, f"init process missing: {out!r}")

            guest.type_command("cd /programs/debug")
            for run_no in (1, 2):
                out = guest.type_command("./testmenu.elf proctest")
                match = re.search(
                    rb"PROC TEST: PASS forked=2 exec=2 waited=2 pgid=(\d+)",
                    out)
                check(match is not None,
                      f"run {run_no}: selftest proctest failed: {out!r}")
                pgid = int(match.group(1))
                check(pgid >= 2, f"run {run_no}: suspicious pgid: {out!r}")

            out = guest.type_command("/programs/debug/testmenu.elf proc")
            check(re.search(rb"PROC: count=\d+ current=\d+ ", out) is not None and
                  b"name=init" in out and b"name=testmenu.elf" in out and
                  b"name=proctest" not in out,
                  f"process table not cleaned up: {out!r}")

            out = guest.type_command("./testmenu.elf schedtest")
            check(re.search(rb"SCHED TEST: PASS a=\d+ b=\d+ switches=\d+ "
                            rb"preempts=\d+", out) is not None,
                  f"scheduler broken after proctest: {out!r}")
            print("PASS: process fork/exec/wait/exit, groups and proctest",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-proc-",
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
