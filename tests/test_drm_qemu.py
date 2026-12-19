#!/usr/bin/env python3
"""QEMU integration test for the DeltaOS DRM/KMS core (TODO 4.1.1).

Checks:
  * `drm` reports card0 (bochs-vbe), 1280x1024, preferred mode and caps;
  * `drmtest` passes buffer management, direct GPU mapping, page flipping
    and mode switching checks;
  * `drmtest small` really changes the QEMU display to 800x600, and
    `drmtest restore` returns to 1280x1024 with a working status bar;
  * `drmtest hold` puts a mapped VRAM buffer onto the screen via hardware
    page flip (solid green screendump), and `restore` brings the console
    back.
"""

import os
import re
import shutil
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


def start_vm(directory, disk):
    serial = directory / "serial-drm.log"
    qmp_path = directory / "qmp-drm.sock"
    qemu_log = directory / "qemu-drm.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = T.QMP(qmp_path, process)
    guest = T.Guest(qmp, serial, process, directory)
    return process, qmp, guest, log


def stop_vm(process, qmp, log):
    try:
        if qmp is not None:
            qmp.close()
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def read_ppm_any(path):
    data = path.read_bytes()
    offset = 0
    tokens = []
    while len(tokens) < 4:
        while offset < len(data) and data[offset] in b" \t\r\n":
            offset += 1
        if offset < len(data) and data[offset] == ord("#"):
            offset = data.index(b"\n", offset) + 1
            continue
        start = offset
        while offset < len(data) and data[offset] not in b" \t\r\n":
            offset += 1
        tokens.append(data[start:offset])
    offset += 2 if data[offset:offset + 2] == b"\r\n" else 1
    magic, width, height, maxval = tokens
    width, height, maxval = int(width), int(height), int(maxval)
    check(magic == b"P6" and maxval == 255,
          f"unexpected PPM header: {tokens!r}")
    pixels = data[offset:]
    check(len(pixels) == width * height * 3, "malformed PPM pixel data")
    return width, height, pixels


def screenshot_any(guest):
    guest.screenshot_number += 1
    path = guest.directory / f"drm-screen-{guest.screenshot_number}.ppm"
    guest.qmp.command("screendump", {"filename": str(path)})
    return read_ppm_any(path)


def green_ratio(pixels):
    total = len(pixels) // 3
    green = 0
    for i in range(0, len(pixels), 3):
        if pixels[i] == 0 and pixels[i + 1] == 255 and pixels[i + 2] == 0:
            green += 1
    return green / total


def pixel_at(pixels, width, x, y):
    idx = (y * width + x) * 3
    return tuple(pixels[idx:idx + 3])


def color_ratio(pixels, rgb):
    total = len(pixels) // 3
    match = 0
    for i in range(0, len(pixels), 3):
        if tuple(pixels[i:i + 3]) == rgb:
            match += 1
    return match / total


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "drm-disk.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log = start_vm(directory, disk)
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)

        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"drm-kms 1.0.0 type=2 state=RUNNING" in out,
              f"drm-kms external driver not running: {out!r}")
        out = guest.type_command("ls /system/drivers/drm-kms")
        for name in (b"drm-kms.drv", b"driver_manifest.json"):
            check(name in out.lower(),
                  f"{name!r} missing from drm-kms package: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drm")
        check(b"DRM: card0 driver=bochs-vbe" in out and
              b"mode=1280x1024x32" in out and b"caps=" in out,
              f"DRM info missing/unexpected: {out!r}")
        check(b"DRM: mode[4]=1280x1024@60 bpp=32 preferred" in out,
              f"preferred mode entry missing: {out!r}")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest")
        check(b"DRM TEST: PASS" in out and b"FAIL:" not in out,
              f"drmtest failed: {out!r}")

        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"after drmtest screen is {width}x{height}, expected 1280x1024")
        T.verify_bar(pixels, "after drmtest")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest small")
        check(b"DRM MODE: 800x600 bpp=32 pitch=3200" in out and
              b"FAIL:" not in out,
              f"drmtest small failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (800, 600),
              f"QEMU screen stayed {width}x{height} instead of 800x600")
        non_bg = sum(1 for i in range(0, len(pixels), 3)
                     if pixels[i:i + 3] != pixels[:3])
        check(non_bg > 100, "800x600 screen is blank after modeset")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest restore")
        check(b"DRM RESTORE: ok mode=1280x1024" in out and
              b"FAIL:" not in out,
              f"drmtest restore failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"screen did not return to 1280x1024: {width}x{height}")
        T.verify_bar(pixels, "after restore")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest hold")
        check(b"DRM HOLD: active=1 id=" in out and b"FAIL:" not in out,
              f"drmtest hold failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"hold screen is {width}x{height}, expected 1280x1024")
        ratio = green_ratio(pixels)
        check(ratio > 0.995,
              f"page flip did not show green VRAM buffer: ratio={ratio:.4f}")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest restore")
        check(b"DRM RESTORE: ok mode=1280x1024" in out and
              b"FAIL:" not in out,
              f"restore after hold failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"restored screen is {width}x{height}")
        ratio = green_ratio(pixels)
        check(ratio < 0.5, f"console not restored after page flip: {ratio:.4f}")
        T.verify_bar(pixels, "after page flip restore")

        # 4.1.2 rendering + 4.1.3 window manager: drmtest wm runs all
        # internal pixel assertions and leaves a showcase composite on
        # screen at 640x480 for an external screendump check.
        out = guest.type_command("/programs/debug/testmenu.elf drmtest wm")
        check(b"DRM WM TEST: PASS" in out and b"FAIL:" not in out,
              f"drmtest wm failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (640, 480),
              f"wm screen is {width}x{height}, expected 640x480")
        check(pixel_at(pixels, width, 500, 400) == (0, 0, 0),
              "wm showcase background not black")
        check(pixel_at(pixels, width, 60, 200) == (0, 0, 255),
              "wm showcase blue window missing")
        check(pixel_at(pixels, width, 150, 260) == (128, 0, 127),
              "wm showcase alpha blend pixel wrong")
        check(pixel_at(pixels, width, 38, 240) == (255, 255, 255),
              "wm showcase decorated border wrong")
        check(pixel_at(pixels, width, 80, 170) == (255, 255, 255),
              "wm showcase title bar wrong")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest wmfull")
        check(b"DRM WM FULL: active=1 id=" in out and b"FAIL:" not in out,
              f"drmtest wmfull failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (640, 480),
              f"fullscreen screen is {width}x{height}, expected 640x480")
        ratio = color_ratio(pixels, (255, 128, 0))
        check(ratio > 0.995,
              f"fullscreen window does not cover screen: ratio={ratio:.4f}")

        out = guest.type_command("/programs/debug/testmenu.elf drmtest wmrestore")
        check(b"DRM WM RESTORE: ok mode=1280x1024" in out and
              b"FAIL:" not in out,
              f"drmtest wmrestore failed: {out!r}")
        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"wmrestore screen is {width}x{height}, expected 1280x1024")
        T.verify_bar(pixels, "after wmrestore")

        out = guest.type_command("/programs/debug/testmenu.elf drm")
        check(b"DRM: card0 driver=bochs-vbe" in out and
              b"mode=1280x1024x32" in out and b"fb_count=1" in out,
              f"final DRM info unexpected: {out!r}")
        m = re.search(rb"mode_sets=(\d+) flips=(\d+)", out)
        check(m is not None and int(m.group(1)) >= 2 and
              int(m.group(2)) >= 3,
              f"mode/flip counters not updated: {out!r}")

        print("PASS: DRM/KMS modeset, page flip and VRAM buffers", flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-drm-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
