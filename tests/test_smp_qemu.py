#!/usr/bin/env python3
"""QEMU SMP test (-smp 2): AP online, I/O APIC, LAPIC, IPI/TLB, x2APIC.

Builds the image in a temporary BUILD_DIR (or uses SMP_QEMU_IMAGE when set),
boots QEMU with two CPUs and waits for the kernel boot selftest markers:

    [smp] sync test PASS (IPI/TLB)
    [smp] TLB IF=0 test PASS (full_flush=...)
    [smp] sched migration test PASS (workers=2 moves=4)

The test runs twice: with the default QEMU CPU (xAPIC path) and with
`-cpu qemu64,+x2apic` where the kernel must select x2APIC mode.

Only the Python standard library is used. Run from any directory:
    python3 tests/test_smp_qemu.py
QEMU, TIMEOUT_SCALE, TMPDIR, SMP_QEMU_IMAGE and
SMP_QEMU_SKIP_X2APIC may be set in the environment.
"""

import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory, cpu=None, expect_x2apic=False):
    image = os.environ.get("SMP_QEMU_IMAGE")
    if image:
        disk = Path(image)
    else:
        build = directory / "build"
        subprocess.run(["make", f"BUILD_DIR={build}", "all"],
                       cwd=ROOT, check=True, timeout=300 * SCALE)
        disk = build / "simple_disk.img"
    check(disk.is_file(), f"disk image not found: {disk}")

    label = "x2apic" if expect_x2apic else "default"
    outdir = directory / label
    outdir.mkdir(parents=True, exist_ok=True)
    debug = outdir / "debug.log"
    serial = outdir / "serial.log"
    qemu_log = outdir / "qemu.log"
    cmd = [
        QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-smp", "2",
        "-vga", "std", "-display", "none", "-monitor", "none",
        "-no-reboot",
        "-drive", f"file={disk},format=raw,if=ide,index=0",
        "-boot", "order=c",
        "-rtc", "base=2026-12-14T10:00:00,clock=vm",
        "-serial", f"file:{serial}",
        "-debugcon", f"file:{debug}",
    ]
    if cpu:
        cmd[2:2] = []  # keep list construction simple
        cmd.extend([])
        # Insert -cpu right after -machine option.
        machine_idx = cmd.index("-machine")
        cmd[machine_idx + 2:machine_idx + 2] = ["-cpu", cpu]
    required = (
        "[smp] sync test PASS (IPI/TLB)",
        "[smp] TLB IF=0 test PASS",
        "[smp] sched migration test PASS",
    )
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(cmd, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.time() + 120 * SCALE
            data = ""
            while time.time() < deadline:
                if debug.exists():
                    data = debug.read_text(errors="replace")
                if all(marker in data for marker in required):
                    check("[smp] AP online=1" in data,
                          f"{label}: missing AP online summary: {data[-2000:]!r}")
                    check("hw=2" in data,
                          f"{label}: AP not marked hardware-started: {data[-2000:]!r}")
                    check("[smp] sync test FAIL" not in data,
                          f"{label}: sync test reported FAIL")
                    check("[smp] TLB IF=0 test FAIL" not in data,
                          f"{label}: TLB IF=0 test reported FAIL")
                    check("[smp] sched migration test FAIL" not in data,
                          f"{label}: migration test reported FAIL")
                    check("timer_period=" in data,
                          f"{label}: LAPIC timer calibration marker missing")
                    check("(fallback)" not in data,
                          f"{label}: LAPIC timer fell back to hardcoded period")
                    check("[ioapic]" in data and "routed=" in data,
                          f"{label}: IOAPIC routing marker missing")
                    m = re.search(r"routed=0x([0-9a-fA-F]+)", data)
                    check(m and (int(m.group(1), 16) & 0x201) == 0x201,
                          f"{label}: IRQ0/IRQ9 not routed via IOAPIC: "
                          f"{m.group(0) if m else 'missing'}")
                    check("mode=" in data, f"{label}: LAPIC mode marker missing")
                    if expect_x2apic:
                        check("mode=x2apic" in data,
                              f"{label}: x2APIC was not enabled: {data[-2000:]!r}")
                    print(f"PASS [{label}]: SMP AP online, IOAPIC routed, "
                          "LAPIC calibrated, TLB IF=0, migration test",
                          flush=True)
                    return
                if process.poll() is not None:
                    break
                time.sleep(0.5)
            raise AssertionError(
                f"{label}: SMP selftest marker not found; debug tail:\n"
                + data[-4000:])
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()


def main():
    base = os.environ.get("TMPDIR")
    if not base and Path("/tmp/gigatool").is_dir():
        base = "/tmp/gigatool"
    with tempfile.TemporaryDirectory(prefix="deltaos-smp-", dir=base) as tmp:
        root = Path(tmp)
        run(root)
        if os.environ.get("SMP_QEMU_SKIP_X2APIC") != "1":
            run(root, cpu="qemu64,+x2apic", expect_x2apic=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
