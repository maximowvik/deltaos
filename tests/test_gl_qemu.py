#!/usr/bin/env python3
"""QEMU integration test for DeltaOS OpenGL 1.1 software stack (/system/src/meteorit, /system/lib, /system/include).

Checks:
  * /system/{bin,lib,include,src/meteorit} are populated from the disk image
    (libGL.dlib, headers, исходники);
  * `testmenu.elf gltest` passes all internal pixel/GL checks and prints GL PERF;
  * `programs/glcube.elf` renders a textured 3D cube via DRM page flip and
    reports its frame/FPS metrics.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_status_qemu as T
from test_drm_qemu import read_ppm_any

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
    serial = directory / "serial-gl.log"
    qmp_path = directory / "qmp-gl.sock"
    qemu_log = directory / "qemu-gl.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-19T10:00:00,clock=vm",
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


def screenshot_any(guest):
    guest.screenshot_number += 1
    path = guest.directory / f"gl-screen-{guest.screenshot_number}.ppm"
    guest.qmp.command("screendump", {"filename": str(path)})
    return read_ppm_any(path)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "gl-disk.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log = start_vm(directory, disk)
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)

        def type_raw(text, expect_prompt=True):
            special = {".": ("dot", False), "/": ("slash", False),
                       " ": ("spc", False), "-": ("minus", False),
                       "=": ("equal", False)}
            for ch in text:
                if ch in special:
                    name, shifted = special[ch]
                elif ch.isascii() and ch.isalpha():
                    name, shifted = ch.lower(), ch.isupper()
                else:
                    name, shifted = ch, False
                guest.key(name, shifted)
                guest.wait_for(re.escape(ch.encode()))
                time.sleep(0.05 * SCALE)
            guest.key("ret")
            guest.wait_for(b"\n")
            if expect_prompt:
                return guest.wait_for(re.escape(PROMPT), seconds=35)
            return b""

        out = guest.type_command("ls /system/src/meteorit")
        for name in (b"readme.md", b"mesa", b"dgl.c"):
            check(name in out.lower(), f"{name!r} missing from /system/src/meteorit: {out!r}")
        out = guest.type_command("ls /system/lib")
        check(b"libgl.dlib" in out.lower() and b"libmeteorit.dlib" in out.lower(),
              f"libGL.dlib/libmeteorit.dlib missing: {out!r}")
        out = guest.type_command("ls /system/include/GL")
        for name in (b"gl.h", b"glu.h", b"dgl.h"):
            check(name in out.lower(), f"{name!r} missing from /system/include/GL: {out!r}")

        out = guest.type_command("/programs/debug/testmenu.elf gltest")
        check(b"GL TEST: PASS" in out and b"FAIL:" not in out,
              f"gltest failed: {out!r}")
        check(b"GL VERSION: 1.1" in out, f"GL version missing: {out!r}")
        m = re.search(rb"GL PERF: clear_ms=(\d+) fill_ms=(\d+) frames=(\d+) triangles=(\d+) ms=(\d+)", out)
        check(m is not None, f"GL PERF line missing: {out!r}")
        clear_ms, fill_ms, frames, triangles, ms = map(int, m.groups())
        check(frames > 0 and triangles > 0 and ms > 0,
              f"bad perf metrics: {m.groups()!r}")
        check(clear_ms < 10000 and fill_ms < 10000 and ms < 20000,
              f"GL performance too slow: clear={clear_ms} fill={fill_ms} ms={ms}")
        print(f"GL PERF: clear={clear_ms}ms fill={fill_ms}ms 3d={ms}ms frames={frames} tris={triangles}", flush=True)

        out = type_raw("/programs/glcube.elf --frames=12")
        check(b"GLCUBE: frame=1280x1024" in out and b"FAIL" not in out,
              f"glcube failed: {out!r}")
        m = re.search(rb"GLCUBE: frame=1280x1024 frames=(\d+) triangles=(\d+) fps_x10=(\d+)", out)
        check(m is not None, f"glcube metrics missing: {out!r}")
        frames, triangles, fps_x10 = map(int, m.groups())
        check(frames >= 12 and triangles > 0 and fps_x10 > 0,
              f"glcube bad metrics: {m.groups()!r}")

        width, height, pixels = screenshot_any(guest)
        check((width, height) == (1280, 1024),
              f"glcube screen is {width}x{height}, expected 1280x1024")
        nonblack = sum(1 for i in range(0, len(pixels), 3)
                       if pixels[i] + pixels[i + 1] + pixels[i + 2] > 40)
        colored = sum(1 for i in range(0, len(pixels), 3)
                      if max(pixels[i], pixels[i+1], pixels[i+2]) -
                      min(pixels[i], pixels[i+1], pixels[i+2]) > 40)
        ratio = nonblack / (width * height)
        cratio = colored / (width * height)
        check(ratio > 0.10, f"glcube screen mostly black: {ratio:.4f}")
        check(cratio > 0.05, f"glcube screen not colored: {cratio:.4f}")
        print(f"GLCUBE SCREEN: nonblack={ratio:.3f} colored={cratio:.3f} fps_x10={fps_x10}", flush=True)

        # Interactive mode: the cube spins until Esc, then returns to the shell.
        type_raw("/programs/glcube.elf", expect_prompt=False)
        guest.wait_for(rb"GLCUBE: frame=1280x1024 mode=interactive", seconds=30)
        time.sleep(0.5 * SCALE)
        _, _, spin_a = screenshot_any(guest)
        changed = 0
        until = time.monotonic() + 10.0 * SCALE
        while time.monotonic() < until:
            time.sleep(0.4 * SCALE)
            _, _, spin_b = screenshot_any(guest)
            changed = sum(1 for a, b in zip(spin_a, spin_b) if a != b)
            if changed > 100000:
                break
        check(changed > 100000, f"interactive glcube is not animating: {changed}")
        guest.key("esc")
        guest.wait_for(re.escape(PROMPT), seconds=30)
        print(f"GLCUBE INTERACTIVE: animated bytes={changed}", flush=True)

        out = guest.type_command("/programs/debug/testmenu.elf drmtest restore")
        check(b"DRM RESTORE: ok mode=1280x1024" in out and b"FAIL:" not in out,
              f"drmtest restore failed: {out!r}")
        print("PASS: OpenGL software pipeline, gltest and glcube", flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    with tempfile.TemporaryDirectory(prefix="gl-qemu-", dir=temp_base) as tmp:
        run(Path(tmp))


if __name__ == "__main__":
    main()
