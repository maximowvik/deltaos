#!/usr/bin/env python3
"""QEMU integration test for SMP topology and scheduler (TODO 1.4.3).

Boots the default image under QEMU with -smp 2, checks the `smp`
diagnostic command (ACPI MADT detection and per-CPU descriptors), runs
`smptest` (affinity migration and load balancing), then verifies that the
single-CPU scheduler path still works. Only Python stdlib is used; helpers
come from test_status_qemu.py.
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
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-smp", "2",
               "-vga", "std", "-display", "none", "-monitor", "none",
               "-no-reboot",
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

            out = guest.type_command("/programs/debug/testmenu.elf smp")
            match = re.search(
                rb"SMP: cpus=(\d+) present=(\d+) online=(\d+) hw=(\d+) "
                rb"madt=(\d+) apic=0x([0-9a-f]+)", out)
            check(match is not None, f"unexpected `smp` output: {out!r}")
            cpus, present, online, hw, madt, apic = match.groups()
            cpus, present, online, hw, madt = (
                int(cpus), int(present), int(online), int(hw), int(madt))
            check(cpus >= 2, f"expected at least 2 CPUs: {out!r}")
            check(present >= 2, f"expected at least 2 present CPUs: {out!r}")
            check(online == cpus, f"all scheduler CPUs online: {out!r}")
            check(hw == 1, f"only BSP hardware-started: {out!r}")
            check(madt == 1, f"ACPI MADT not detected: {out!r}")
            check(int(apic, 16) != 0, f"empty LAPIC base: {out!r}")
            check(b"cpu=0" in out and b"source=bsp" in out and
                  re.search(rb"cur=\d+", out) is not None,
                  f"BSP descriptor missing: {out!r}")
            check(b"cpu=1" in out and
                  (b"source=madt" in out or b"source=cpuid" in out),
                  f"second CPU descriptor missing: {out!r}")

            guest.type_command("cd /programs/debug")
            out = guest.type_command("./testmenu.elf smptest")
            match = re.search(
                rb"SMP TEST: PASS cpus=(\d+) moved=(\d+) "
                rb"ready0=(\d+) ready1=(\d+)", out)
            check(match is not None, f"selftest smptest failed: {out!r}")
            test_cpus, moved, ready0, ready1 = (
                int(x) for x in match.groups())
            check(test_cpus >= 2, f"smptest CPU count: {out!r}")
            check(moved > 0, f"no load balancing move observed: {out!r}")
            check(ready0 == 0 and ready1 == 0,
                  f"worker queues not drained after smptest: {out!r}")

            out = guest.type_command("/programs/debug/testmenu.elf sched")
            check(re.search(rb"SCHED: current=\d+ .* cpus=\d+", out) is not None,
                  f"shell not healthy after smptest: {out!r}")

            out = guest.type_command("./testmenu.elf schedtest")
            check(re.search(rb"SCHED TEST: PASS a=\d+ b=\d+ switches=\d+ "
                            rb"preempts=\d+", out) is not None,
                  f"selftest schedtest failed with SMP configured: {out!r}")
            print("PASS: SMP topology, per-CPU affinity and load balancing",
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
        with tempfile.TemporaryDirectory(prefix="deltaos-smp-",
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
