#!/usr/bin/env python3
"""QEMU integration test for the DeltaOS Wayland protocol layer (TODO 4.2.1/4.2.2).

Runs `testmenu.elf waylandtest` twice: the suite exercises wire/loopback
wl_display/wl_registry, wl_surface/wl_buffer, wl_shm, wl_drm, xdg_shell
(configure/ack, title, maximize/fullscreen), xdg-decoration, wl_seat
input events, gtk_shell and integration with the DRM/WM compositor and
shared memory. The second run checks that cleanup leaves the DRM state
reusable; `drmtest wmrestore` verifies mode 1280x1024 and fb_count=1.
"""

import os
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
            guest.type_command("cd /programs/debug")
            for attempt in range(2):
                out = guest.type_command("./testmenu.elf waylandtest")
                check(b"WAYLAND TEST: PASS" in out,
                      f"waylandtest run {attempt + 1} failed: {out!r}")
                check(b"FAIL:" not in out,
                      f"waylandtest run {attempt + 1} reported failure: {out!r}")
            out = guest.type_command("./testmenu.elf drmtest wmrestore")
            check(b"DRM WM RESTORE: ok mode=1280x1024" in out,
                  f"DRM state not restored after Wayland test: {out!r}")
            print("PASS: Wayland protocol layer, SHM/DRM buffers, xdg_shell, "
                  "input, decorations and gtk_shell", flush=True)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-wayland-",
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
