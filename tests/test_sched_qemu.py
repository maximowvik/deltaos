#!/usr/bin/env python3
"""QEMU integration test for the scheduler (TODO 1.4.1/1.4.2).

Boots the default image, checks the `sched` diagnostic command, runs
`testmenu.elf schedtest` twice and then `testmenu.elf mlfqtest`. The test workers are kernel tasks
with their own stacks; they spin without yielding, so the observed
`preempts` counter proves that timer IRQ0 preempts running tasks. The
second `schedtest` run exercises reuse of terminated PCB slots/stacks.
`mlfqtest` checks high/low priority ordering, demotion and aging.

Only the Python standard library is used; QMP/serial helpers come from
test_status_qemu.py. Run from any directory:
python3 tests/test_sched_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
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

            out = guest.type_command("/programs/debug/testmenu.elf sched")
            check(re.search(rb"SCHED: current=\d+ tasks=\d+ switches=\d+ "
                            rb"preempts=\d+ ticks=\d+ ready=\d+ top=-?\d+ "
                            rb"prom=\d+ dem=\d+ aging=\d+", out) is not None,
                  f"unexpected initial `sched` output: {out!r}")
            check(b"name=kernel " in out and b"base=120" in out,
                  f"kernel task not listed: {out!r}")

            guest.type_command("cd /programs/debug")
            for run_no in (1, 2):
                out = guest.type_command("./testmenu.elf schedtest")
                match = re.search(
                    rb"SCHED TEST: PASS a=(\d+) b=(\d+) switches=(\d+) "
                    rb"preempts=(\d+)", out)
                check(match is not None,
                      f"run {run_no}: selftest schedtest failed: {out!r}")
                a, b, switches, preempts = (int(x) for x in match.groups())
                check(a > 0 and b > 0,
                      f"run {run_no}: worker counters are empty: {out!r}")
                check(switches > 0 and preempts > 0,
                      f"run {run_no}: no timer preemption observed: {out!r}")

            out = guest.type_command("./testmenu.elf mlfqtest")
            match = re.search(
                rb"MLFQ TEST: PASS first=1 hi=(\d+) lo=(\d+) "
                rb"dem=(\d+) prom=(\d+) aging=(\d+)", out)
            check(match is not None,
                  f"selftest mlfqtest failed: {out!r}")
            hi, lo, dem, prom, aging = (int(x) for x in match.groups())
            check(hi > 0 and lo > 0,
                  f"mlfq workers did not run: {out!r}")
            check(dem > 0 and prom > 0 and aging > 0,
                  f"no MLFQ demotion/aging observed: {out!r}")

            # The shell must remain responsive after the tests.
            out = guest.type_command("/programs/debug/testmenu.elf sched")
            check(re.search(rb"SCHED: current=\d+ ", out) is not None and
                  b"name=kernel " in out,
                  f"shell not healthy after tests: {out!r}")
            print("PASS: scheduler timer preemption, yield and MLFQ aging",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-sched-",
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
