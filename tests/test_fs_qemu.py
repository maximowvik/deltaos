#!/usr/bin/env python3
"""Headless QEMU test: shell filesystem commands on both IDE disks.

Boots a freshly built image (primary master, index=0) with a second
FAT32 image on the secondary master (index=2, logical drive 1), then
drives the PS/2 shell over QMP: root shows system/programs, /system holds kernel and shell,
mkdir/touch/cd/pwd must work relative and absolute, `sdb:/...` must
address the data disk (boot disk is sda), `cd -` must return across
drives, and created entries must be visible on the host images afterwards.

Run from any directory: python3 tests/test_fs_qemu.py
Only Python stdlib plus the tools `make all` already needs (and mtools,
used to seed/check the images) are required. QEMU and TIMEOUT_SCALE
behave as in test_status_qemu.py, whose QMP/Guest helpers are reused.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_status_qemu as T

ROOT = T.ROOT
SCALE = T.SCALE


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run_image_tool(*args):
    result = subprocess.run(args, capture_output=True, text=True, timeout=60)
    check(result.returncode == 0, f"{args[0]} failed: {result.stderr.strip()}")
    return result.stdout


def scenario(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE, capture_output=True)
    boot = build / "simple_disk.img"
    check(boot.exists(), "boot image was not built")

    data = directory / "data.img"
    subprocess.run(["truncate", "-s", "64M", str(data)], check=True)
    subprocess.run(["mkfs.fat", "-F", "32", str(data)], check=True,
                   capture_output=True)
    run_image_tool("mmd", "-i", str(data), "::TEST")
    hello = directory / "hello.txt"
    hello.write_text("hello data disk\n")
    run_image_tool("mcopy", "-i", str(data), str(hello), "::HELLO.TXT")

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    command = [T.QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={boot},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-drive", f"file={data},format=raw,if=ide,index=2",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(re.escape(T.PROMPT), seconds=60)
        print("Booted and reached shell", flush=True)

        out = guest.type_command("ls")
        check(b"[dir]  system\n" in out and b"[dir]  programs\n" in out,
              f"ls on the boot drive must show system/programs, got {out!r}")
        out = guest.type_command("ls /system")
        for name in (b"[dir]  boot\n", b"[file] KERNEL.BIN\n",
                     b"[dir]  bin\n", b"[dir]  lib\n", b"[dir]  services\n",
                     b"[dir]  include\n", b"[dir]  src\n", b"[dir]  drivers\n"):
            check(name in out, f"ls /system missing {name!r}: {out!r}")
        out = guest.type_command("ls /system/bin")
        check(b"[file] deltaos_comand_line_interpretator.elf\n" in out,
              f"ls /system/bin missing deltaos_comand_line_interpretator.elf: {out!r}")
        out = guest.type_command("ls /system/boot")
        check(b"[file] BOOT.BIN\n" in out,
              f"ls /system/boot missing BOOT.BIN: {out!r}")

        check(guest.type_command("mkdir NEWDIR") == b"", "mkdir printed unexpectedly")
        check(guest.type_command("touch NEWDIR/NOTE.TXT") == b"",
              "touch printed unexpectedly")
        out = guest.type_command("ls NEWDIR")
        check(b"[file] NOTE.TXT\n" in out, f"ls NEWDIR missing NOTE.TXT: {out!r}")

        check(guest.type_command("cd NEWDIR") == b"", "cd printed unexpectedly")
        out = guest.type_command("pwd")
        check(out == b"sda:/NEWDIR\n", f"pwd after cd NEWDIR: {out!r}")
        guest.type_command("cd ..")
        out = guest.type_command("pwd")
        check(out == b"sda:/\n", f"pwd after cd ..: {out!r}")

        out = guest.type_command("ls sdb:/")
        check(b"[dir]  TEST\n" in out and b"[file] HELLO.TXT\n" in out,
              f"ls sdb:/ missing data-disk entries: {out!r}")
        guest.type_command("cd sdb:/TEST")
        out = guest.type_command("pwd")
        check(out == b"sdb:/TEST\n", f"pwd on the data drive: {out!r}")
        check(guest.type_command("touch SECOND.TXT") == b"",
              "touch on the data drive printed unexpectedly")

        out = guest.type_command("cd -")
        check(out == b"sda:/\n", f"cd - back to the boot drive: {out!r}")
        out = guest.type_command("ls")
        check(b"[dir]  NEWDIR\n" in out, f"ls after cd - missing NEWDIR: {out!r}")
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)

    listing = subprocess.run(
        [str(build / "exfatfs"), "ls", str(boot), str(1048576), "/NEWDIR"],
        check=True, capture_output=True, text=True).stdout
    check("NOTE.TXT" in listing,
          f"NOTE.TXT not persisted on the boot image:\n{listing}")
    listing = run_image_tool("mdir", "-i", str(data), "::TEST")
    check("SECOND" in listing and "TXT" in listing,
          f"SECOND.TXT not persisted on the data image:\n{listing}")


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-fs-", dir=temp_base) as tmp:
            scenario(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: headless QEMU filesystem commands on both drives")
    return 0


if __name__ == "__main__":
    sys.exit(main())
