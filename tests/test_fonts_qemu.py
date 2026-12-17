#!/usr/bin/env python3
"""QEMU integration test for the DeltaOS font system.

Checks:
  * boot stage `fonts` loads /system/fonts/latin.dfnt and cyrillic.dfnt;
  * shell `fonts` reports builtin/loaded/file/glyph-cache statistics;
  * shell `fonttest` outputs UTF-8 (Latin + Cyrillic) through both VGA and serial;
  * the framebuffer screenshot contains the exact Latin and Cyrillic glyph
    masks from the loaded .dfnt files at the expected cells.
"""

import os
import re
import shutil
import struct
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
SAMPLE = "FONT TEST: Привет, мир! Ёжик №1\n"
CELL_W = 12
CELL_H = 24


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def load_dfnt(path):
    data = path.read_bytes()
    check(data[:4] == b"DFNT" and data[4] == 1 and data[5] == CELL_W and
          data[6] == CELL_H and data[7] == 8,
          f"{path.name}: bad DFNT header")
    count = struct.unpack_from("<I", data, 8)[0]
    stride = 4 + CELL_W * CELL_H
    check(len(data) == 16 + count * stride,
          f"{path.name}: bad DFNT size for {count} glyphs")
    glyphs = {}
    off = 16
    for _ in range(count):
        cp = struct.unpack_from("<I", data, off)[0]
        off += 4
        glyphs[chr(cp)] = data[off:off + CELL_W * CELL_H]
        off += CELL_W * CELL_H
    return glyphs


def pixel_at(pixels, x, y):
    pos = (y * T.SCREEN_W + x) * 3
    return tuple(pixels[pos:pos + 3])


def check_glyph(pixels, glyphs, ch, col, row, bg):
    check(ch in glyphs, f"glyph {ch!r} missing from loaded font")
    mask = glyphs[ch]
    errors = 0
    lit = 0
    for i, alpha in enumerate(mask):
        if 0 < alpha < 200:
            continue
        x = col * CELL_W + i % CELL_W
        y = row * CELL_H + i // CELL_W
        is_bg = pixel_at(pixels, x, y) == bg
        if alpha == 0 and not is_bg:
            errors += 1
        if alpha >= 200 and is_bg:
            errors += 1
        if alpha >= 200:
            lit += 1
    check(lit > 0, f"glyph {ch!r} has no opaque pixels")
    check(errors <= 6, f"glyph {ch!r} at cell ({col},{row}) does not match DFNT mask: {errors} errors")


def start_vm(directory, disk):
    serial = directory / "serial-fonts.log"
    qmp_path = directory / "qmp-fonts.sock"
    qemu_log = directory / "qemu-fonts.log"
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
    return process, qmp, guest, log, serial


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


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "fonts-disk.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log, serial = start_vm(directory, disk)
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)
        boot = serial.read_bytes()
        check(b"[done] load fonts" in boot,
              f"boot did not report loaded fonts: {boot[-1500:]!r}")
        check(b"BOOT SELF-TEST: PASS" in boot,
              f"boot self-test failed: {boot[-1500:]!r}")

        out = guest.type_command("/programs/debug/testmenu.elf fonts")
        check(b"FONTS: builtin=95 loaded=293 files=2 cell=12x24" in out,
              f"unexpected fonts stats: {out!r}")

        out = guest.type_command("ls /system/fonts")
        low = out.lower()
        check(b"latin.dfnt" in low and b"cyrillic.dfnt" in low,
              f"/system/fonts listing incomplete: {out!r}")

        out = guest.type_command("/programs/debug/testmenu.elf fonttest")
        check(SAMPLE.encode("utf-8") in out,
              f"fonttest UTF-8 output missing: {out!r}")

        pixels = guest.screenshot()
        latin = load_dfnt(ROOT / "assets/fonts/latin.dfnt")
        cyrillic = load_dfnt(ROOT / "assets/fonts/cyrillic.dfnt")
        glyphs = dict(latin)
        glyphs.update(cyrillic)
        bg = pixel_at(pixels, 60 * CELL_W + 6, 2 * CELL_H + CELL_H // 2)
        # fonttest sets cursor to row 2, col 0 before printing the sample.
        check_glyph(pixels, glyphs, "F", 0, 2, bg)
        for idx, ch in enumerate("Привет"):
            check_glyph(pixels, glyphs, ch, 11 + idx, 2, bg)
        print("PASS: Latin/Cyrillic .dfnt loaded, UTF-8 decoded and rendered", flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-fonts-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
