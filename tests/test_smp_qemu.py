#!/usr/bin/env python3
"""QEMU SMP test: 1, 2 and 4 CPUs, x2APIC and partial AP startup failure.

Builds the image in a temporary BUILD_DIR (or uses SMP_QEMU_IMAGE when set),
boots QEMU and waits for the kernel boot selftest markers:

    [smp] sync test PASS (IPI/TLB)
    [smp] TLB IF=0 test PASS (full_flush=...)
    [smp] sched migration test PASS (workers=2 moves=4 heap_ops=...)
    [smp] sched live migration test PASS (moves=2 live=... ipi=...)

Checks:
- 1 CPU: BSP-only boot, no AP startup;
- 2 CPUs: AP1 online, IPI/TLB/migration/live-migration/heap stress tests;
- 2 CPUs with `-cpu qemu64,+x2apic`: x2APIC path;
- 4 CPUs: AP1..AP3 online and all tests;
- 4 CPUs with test-only `DELTA_SMP_TEST_FAIL_AP_IDX=2`: AP2 startup timeout,
  failed CPU excluded from online affinity mask, AP1/AP3 and tests still work.

Only the Python standard library is used. Run from any directory:
    python3 tests/test_smp_qemu.py
QEMU, TIMEOUT_SCALE, TMPDIR, SMP_QEMU_IMAGE, SMP_QEMU_SKIP_X2APIC and
SMP_QEMU_SKIP_PARTIAL may be set in the environment.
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


def build_image(directory, build_name, extra_cflags=None):
    build = directory / build_name
    cmd = ["make", f"BUILD_DIR={build}"]
    if extra_cflags:
        cmd.append(f"EXTRA_CFLAGS={extra_cflags}")
    cmd.append("all")
    subprocess.run(cmd, cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), f"disk image not found: {disk}")
    return disk


def run(directory, *, cpus, label, expect_online, expect_hw, expect_mask,
        cpu=None, expect_x2apic=False, expect_timeout=None,
        extra_cflags=None):
    env_image = os.environ.get("SMP_QEMU_IMAGE")
    if env_image and extra_cflags is None:
        disk = Path(env_image)
        check(disk.is_file(), f"disk image not found: {disk}")
    else:
        build_name = "build" if extra_cflags is None else "partial-build"
        disk = build_image(directory, build_name, extra_cflags)

    outdir = directory / label
    outdir.mkdir(parents=True, exist_ok=True)
    debug = outdir / "debug.log"
    serial = outdir / "serial.log"
    qemu_log = outdir / "qemu.log"
    cmd = [
        QEMU, "-machine", "pc,accel=tcg", "-m", "256",
        "-smp", str(cpus), "-vga", "std", "-display", "none",
        "-monitor", "none", "-no-reboot",
        "-drive", f"file={disk},format=raw,if=ide,index=0",
        "-boot", "order=c",
        "-rtc", "base=2026-12-14T10:00:00,clock=vm",
        "-serial", f"file:{serial}",
        "-debugcon", f"file:{debug}",
    ]
    if cpu:
        machine_idx = cmd.index("-machine")
        cmd[machine_idx + 2:machine_idx + 2] = ["-cpu", cpu]

    if cpus == 1:
        required = ("[smp] AP online=0 hw=1 BSP-only",)
    else:
        required = (
            "[smp] sync test PASS (IPI/TLB/timer)",
            "[smp] TLB IF=0 test PASS",
            "[smp] sched migration test PASS",
            "[smp] sched live migration test PASS",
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
                    check(f"[smp] cpus={cpus} hw=1 madt=1" in data,
                          f"{label}: topology discovery marker missing: "
                          f"{data[-2000:]!r}")
                    check("BSP-only" in data,
                          f"{label}: BSP-only boot phase marker missing: "
                          f"{data[-2000:]!r}")
                    mode = "BSP-only" if expect_online == 0 else "SMP"
                    final_pat = re.compile(
                        rf"\[smp\] AP online={expect_online} hw={expect_hw} "
                        rf"{mode} mask=0x{expect_mask:x} tlb=\d+ ipi=\d+")
                    check(final_pat.search(data) is not None,
                          f"{label}: final SMP summary mismatch: "
                          f"{data[-2000:]!r}")
                    for i in range(1, cpus):
                        if expect_timeout == i:
                            check(f"[smp] AP{i} startup timeout" in data,
                                  f"{label}: missing AP{i} timeout: "
                                  f"{data[-2000:]!r}")
                            check(f"[smp] AP{i} online" not in data,
                                  f"{label}: failed AP{i} reported online")
                        else:
                            check(f"[smp] AP{i} online apic={i}" in data,
                                  f"{label}: AP{i} online marker missing: "
                                  f"{data[-2000:]!r}")
                    check("[smp] sync test FAIL" not in data,
                          f"{label}: sync test reported FAIL")
                    check("[smp] TLB IF=0 test FAIL" not in data,
                          f"{label}: TLB IF=0 test reported FAIL")
                    check("[smp] sched migration test FAIL" not in data,
                          f"{label}: migration test reported FAIL")
                    check("[smp] sched live migration test FAIL" not in data,
                          f"{label}: live migration test reported FAIL")
                    if cpus > 1:
                        check("[smp] TLB IF=0 test PASS" in data,
                              f"{label}: TLB IF=0 test did not pass")
                        check("[smp] sync test PASS (IPI/TLB/timer)" in data,
                              f"{label}: sync/timer test did not pass")
                        m = re.search(r"heap_ops=(\d+)", data)
                        check(m and int(m.group(1)) > 0,
                              f"{label}: parallel heap stress ops missing: "
                              f"{data[-2000:]!r}")
                        m = re.search(r"live=(\d+)", data)
                        check(m and int(m.group(1)) > 0,
                              f"{label}: live RUNNING migration count missing: "
                              f"{data[-2000:]!r}")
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
                    print(f"PASS [{label}]: cpus={cpus} online={expect_online} "
                          f"hw={expect_hw} mask=0x{expect_mask:x}, "
                          "LAPIC/IOAPIC/SMP selftests OK", flush=True)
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
        run(root, cpus=1, label="smp1", expect_online=0,
            expect_hw=1, expect_mask=0x1)
        run(root, cpus=2, label="smp2", expect_online=1,
            expect_hw=2, expect_mask=0x3)
        if os.environ.get("SMP_QEMU_SKIP_X2APIC") != "1":
            run(root, cpus=2, label="smp2-x2apic", cpu="qemu64,+x2apic",
                expect_x2apic=True, expect_online=1, expect_hw=2,
                expect_mask=0x3)
        run(root, cpus=4, label="smp4", expect_online=3,
            expect_hw=4, expect_mask=0xf)
        if os.environ.get("SMP_QEMU_SKIP_PARTIAL") != "1":
            run(root, cpus=4, label="smp4-partial",
                extra_cflags="-DDELTA_SMP_TEST_FAIL_AP_IDX=2",
                expect_online=2, expect_hw=3, expect_mask=0xb,
                expect_timeout=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
