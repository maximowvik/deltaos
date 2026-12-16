#!/usr/bin/env python3
"""Early printk/klog integration test (TODO 1.1.4).

Builds the FAT32 disk image with `make all` (into a temporary BUILD_DIR),
boots it under qemu-system-x86_64 with SeaBIOS, and checks via debugcon
(port 0xE9) that, right after the kernel-entry markers `K`/`C`
(kernel/entry.asm), the formatted early-printk banner and the boot_info
summary from kernel/kernel.c appear:

    [boot] DeltaOS <version> (early printk ready)
    [boot] boot_info ok: total_memory=<N> fb=<W>x<H>@<bpp> ...

Only the Python standard library is used. Run from any directory:
python3 tests/test_printk_qemu.py
QEMU and TIMEOUT_SCALE can be set in the environment.
"""

import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")

BANNER = re.compile(rb"\[boot\] DeltaOS \S+ \(early printk ready\)\n")
BOOT_INFO = re.compile(
    rb"\[boot\] boot_info ok: total_memory=\d+ fb=\d+x\d+@\d+ "
    rb"fb_addr=0x[0-9a-f]+ rsdp=0x[0-9a-f]+\n")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def wait_for_printk(debug_path, process):
    until = deadline(60)
    seen = b""
    while time.monotonic() < until:
        check(process.poll() is None,
              f"QEMU exited early ({process.returncode})")
        try:
            seen = debug_path.read_bytes()
        except FileNotFoundError:
            seen = b""
        banner = BANNER.search(seen)
        info = BOOT_INFO.search(seen)
        if b"K" in seen and b"C" in seen and banner and info:
            # Порядок: метки входа ядра раньше printk-баннера: K < C < banner.
            k_pos = seen.find(b"K")
            c_pos = seen.find(b"C", k_pos + 1)
            check(0 <= k_pos < c_pos < banner.start(),
                  f"marker order K<C<banner violated: K@{k_pos} C@{c_pos} "
                  f"banner@{banner.start()}")
            check(banner.start() < info.start(),
                  "boot_info summary must follow the banner")
            return seen
        time.sleep(0.1)
    raise TimeoutError(
        f"printk banner/boot_info not seen; debugcon={seen!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    debug = directory / "debug.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256",
               "-display", "none", "-no-reboot", "-serial", "none",
               "-debugcon", f"file:{debug}",
               "-drive", f"format=raw,file={disk},if=ide,index=0",
               "-boot", "order=c"]
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL)
    try:
        seen = wait_for_printk(debug, process)
        # Ядро дошло до shell и ждёт ввод: QEMU жив, triple fault'а нет.
        check(process.poll() is None, "QEMU died after kernel start")
        banner_line = BANNER.search(seen).group().decode().strip()
        print(f"PASS: printk banner in debugcon after K/C markers: "
              f"{banner_line!r}", flush=True)
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-printk-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
