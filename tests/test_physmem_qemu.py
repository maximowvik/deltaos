#!/usr/bin/env python3
"""Physical memory (TODO 1.2.1) boot integration test.

Builds the FAT32 disk image with `make all` (into a temporary BUILD_DIR),
boots it under qemu-system-x86_64 with SeaBIOS, and checks via debugcon
(port 0xE9) the ordered stage markers of the legacy boot chain:

    G  VBE switch enabled later by kernel before shell
    M  E820 memory map gave usable RAM (boot/biosinfo.asm)
    A  ACPI RSDP found by the bootloader scan (boot/biosinfo.asm)
    P  switched to 32-bit protected mode (mov_to_pm)
    K/C kernel _start / right before main (kernel/entry.asm)
    Y  kernel/physmem.c initialised the bitmap allocator from the
       bootloader memory map and a probe alloc/free succeeded
       (init failure emits 'N' instead; then 'Y' never shows up).

That proves the whole 1.2.1 chain end to end: the legacy bootloader
stores the normalized memory map at MEMMAP_ADDR (boot/biosinfo.asm),
the kernel consumes it (kernel/physmem.c), and allocator state is
sane enough to hand out and reclaim a page.

Run from any directory: python3 tests/test_physmem_qemu.py
QEMU and TIMEOUT_SCALE can be set in the environment.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
# 'Y' is emitted by kernel.c only after a successful physmem_init()
# (probe alloc/free); failure emits 'N' instead and 'Y' never appears,
# so the ordered-subsequence check below also covers the failure case.
MARKERS = b"GMAPKCY"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def wait_markers(debug_path, process, label):
    until = deadline(60)
    seen = b""
    while time.monotonic() < until:
        check(process.poll() is None,
              f"{label}: QEMU exited early ({process.returncode})")
        try:
            seen = debug_path.read_bytes()
        except FileNotFoundError:
            seen = b""
        # Ordered subsequence G M A P K C Y in the debugcon stream.
        pos = -1
        ok = True
        for marker in MARKERS:
            nxt = seen.find(bytes([marker]), pos + 1)
            if nxt < 0:
                ok = False
                break
            pos = nxt
        if ok:
            return seen
        time.sleep(0.1)
    raise TimeoutError(
        f"{label}: physmem boot markers {MARKERS!r} not seen; "
        f"debugcon={seen!r}")


def boot_and_check(label, qemu_args, directory):
    debug = directory / f"debug-{label}.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256",
               "-display", "none", "-no-reboot", "-serial", "none",
               "-debugcon", f"file:{debug}"] + qemu_args
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL)
    try:
        wait_markers(debug, process, label)
        # Kernel reached the shell: QEMU must still be running.
        check(process.poll() is None, f"{label}: QEMU died after kernel start")
        print(f"PASS: {label}: markers {MARKERS.decode()} in debugcon "
              f"(physmem init OK)", flush=True)
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all", "iso"],
                   cwd=ROOT, check=True, timeout=300 * SCALE)
    disk = build / "simple_disk.img"
    iso = build / "deltaos.iso"
    check(disk.is_file(), "simple_disk.img was not created")
    check(iso.is_file(), "deltaos.iso was not created")

    boot_and_check("fat32-hdd",
                   ["-drive", f"format=raw,file={disk},if=ide,index=0",
                    "-boot", "order=c"],
                   directory)
    boot_and_check("iso-cdrom",
                   ["-cdrom", str(iso), "-boot", "order=d"],
                   directory)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-physmem-",
                                        dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
