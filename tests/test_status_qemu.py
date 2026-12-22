#!/usr/bin/env python3
"""Headless status-bar and shell integration test; only Python stdlib is needed.

Run from any directory: python3 tests/test_status_qemu.py
Requires make, nasm, a x86_64 GCC/binutils, and qemu-system-x86_64.
QEMU and TIMEOUT_SCALE can be set in the environment. The build, FAT32 disk,
serial log, QMP socket and screenshots live in a temporary directory; no data
image is attached. TIMEOUT_SCALE increases timeouts on slower CI machines.
"""

import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = b"deltaos> "
PROMPT_PREFIX_RE = re.compile(rb"\[[^\[\]\r\n]*\] deltaos> $")
CELL_HEIGHT = 24
SCREEN_W = 1280
SCREEN_H = 1024


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def check(condition, message):
    if not condition:
        raise AssertionError(message)


class QMP:
    def __init__(self, path, process):
        until = deadline(30)
        while True:
            if process.poll() is not None:
                raise RuntimeError(f"QEMU exited early ({process.returncode})")
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.connect(str(path))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                self.sock.close()
                if time.monotonic() >= until:
                    raise TimeoutError("QMP socket did not appear")
                time.sleep(0.05)
        self.sock.settimeout(20 * SCALE)
        self.reader = self.sock.makefile("rb")
        greeting = json.loads(self.reader.readline())
        check("QMP" in greeting, f"bad QMP greeting: {greeting}")
        self.command("qmp_capabilities")

    def command(self, name, args=None):
        request = {"execute": name}
        if args is not None:
            request["arguments"] = args
        self.sock.sendall(json.dumps(request).encode() + b"\n")
        while True:
            line = self.reader.readline()
            if not line:
                raise RuntimeError("QMP disconnected")
            reply = json.loads(line)
            if "event" in reply:
                continue
            if "error" in reply:
                raise RuntimeError(f"QMP {name}: {reply['error']}")
            return reply["return"]

    def close(self):
        self.reader.close()
        self.sock.close()


class Guest:
    def __init__(self, qmp, serial, process, directory):
        self.qmp, self.serial, self.process, self.directory = qmp, serial, process, directory
        self.pos = 0
        self.screenshot_number = 0

    @staticmethod
    def _strip_perf_lines(raw):
        """Return serial text without METEORIT_PERF diagnostics and a map
        from visible byte offsets to raw offsets. Diagnostics may be
        interleaved inside a shell line, so the marker is removed anywhere."""
        marker = b"METEORIT_PERF"
        out = bytearray()
        ends = []
        i = 0
        n = len(raw)
        while i < n:
            if raw.startswith(marker, i):
                nl = raw.find(b"\n", i)
                if nl < 0:
                    break
                i = nl + 1
                continue
            tail = raw[i:]
            if len(tail) > 1 and len(tail) < len(marker) and marker.startswith(tail):
                break
            out.append(raw[i])
            ends.append(i + 1)
            i += 1
        return bytes(out), ends

    def wait_for(self, pattern, seconds=20):
        until = deadline(seconds)
        data = b""
        while time.monotonic() < until:
            if self.process.poll() is not None:
                raise RuntimeError(f"QEMU exited ({self.process.returncode})")
            data = self.serial.read_bytes() if self.serial.exists() else b""
            visible, ends = self._strip_perf_lines(data[self.pos:])
            match = re.search(pattern, visible)
            if match:
                if match.end() > 0:
                    self.pos += ends[match.end() - 1]
                return visible[:match.end()]
            time.sleep(0.05)
        tail = data[max(0, self.pos - 100):][-1000:]
        raise TimeoutError(f"serial wait for {pattern!r} timed out; tail={tail!r}")

    def key(self, name, shifted=False):
        names = (["shift"] if shifted else []) + [name]
        self.qmp.command("send-key", {
            "keys": [{"type": "qcode", "data": n} for n in names],
            "hold-time": 50,
        })

    def type_command(self, text):
        # Serial echo is a handshake for every make code. Wait for the break
        # code as well, so successive keys (especially Shift) don't overlap.
        special = {" ": ("spc", False), "+": ("equal", True),
                   "%": ("5", True), ".": ("dot", False), "/": ("slash", False),
                   ":": ("semicolon", True), "-": ("minus", False),
                   "'": ("apostrophe", False)}
        for ch in text:
            if ch in special:
                name, shifted = special[ch]
            elif ch.isascii() and ch.isalpha():
                name, shifted = ch.lower(), ch.isupper()
            elif ch.isascii() and ch.isdigit():
                name, shifted = ch, False
            else:
                raise ValueError(f"no QEMU key mapping for {ch!r}")
            self.key(name, shifted)
            self.wait_for(re.escape(ch.encode()))
            time.sleep(0.09 * SCALE)
        self.key("ret")
        self.wait_for(b"\n")
        result = self.wait_for(re.escape(PROMPT), seconds=35)
        time.sleep(0.09 * SCALE)
        result = result.replace(b"\r", b"")
        if PROMPT_PREFIX_RE.search(result):
            result = PROMPT_PREFIX_RE.sub(b"", result, count=1)
        return result

    def screenshot(self):
        self.screenshot_number += 1
        path = self.directory / f"screen-{self.screenshot_number}.ppm"
        self.qmp.command("screendump", {"filename": str(path)})
        return read_ppm(path)


def read_ppm(path):
    """Read a binary P6 image, without treating binary whitespace as header."""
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
    check(offset < len(data), "truncated PPM header")
    # P6 specifies one whitespace delimiter after maxval. Accept CRLF too.
    offset += 2 if data[offset:offset + 2] == b"\r\n" else 1
    magic, width, height, maxval = tokens
    width, height, maxval = int(width), int(height), int(maxval)
    check((magic, width, height, maxval) == (b"P6", SCREEN_W, SCREEN_H, 255),
          f"expected {SCREEN_W}x{SCREEN_H} P6 framebuffer, got {tokens!r}")
    pixels = data[offset:]
    check(len(pixels) == width * height * 3, "truncated or malformed PPM pixels")
    return pixels


def region(pixels, x1, y1, x2, y2):
    return b"".join(pixels[(y * SCREEN_W + x1) * 3:(y * SCREEN_W + x2) * 3]
                    for y in range(y1, y2))


def has_deltaos_label(pixels, bg):
    # Compare the unambiguous (transparent/opaque) portions of the project's
    # actual framebuffer font. This avoids an OCR dependency and prevents a
    # random non-uniform first row from masquerading as the left label.
    font = (ROOT / "drivers/video/fbfont.h").read_text(encoding="utf-8")
    glyphs = {}
    pattern = r"\{\s*((?:\{[0-9, \t]+\},\s*){24})\},\s*/\* 0x([0-9a-fA-F]{2})"
    for rows, code in re.findall(pattern, font):
        glyphs[chr(int(code, 16))] = [int(n) for n in re.findall(r"\d+", rows)]
    check(all(ch in glyphs for ch in "DeltaOS"), "cannot read framebuffer font")
    for start_cell in range(0, 19):
        errors = 0
        for cell, ch in enumerate("DeltaOS"):
            for i, alpha in enumerate(glyphs[ch]):
                if alpha != 0 and alpha < 200:
                    continue
                x = (start_cell + cell) * 12 + i % 12
                y = i // 12
                pos = (y * SCREEN_W + x) * 3
                is_bg = pixels[pos:pos + 3] == bg
                errors += (alpha == 0 and not is_bg) or (alpha >= 200 and is_bg)
        if errors <= 7:
            return True
    return False


def verify_bar(pixels, label):
    # Use the top-left pixel as the bar background. Check for actual glyphs
    # independently on both sides, and for a contrasting console background.
    bg = pixels[:3]
    left = region(pixels, 0, 0, 340, CELL_HEIGHT)
    right = region(pixels, SCREEN_W - 340, 0, SCREEN_W - 8, CELL_HEIGHT)
    for side, part in (("left", left), ("right", right)):
        non_bg = sum(part[i:i + 3] != bg for i in range(0, len(part), 3))
        check(non_bg >= 40, f"{label}: no visible {side} status text ({non_bg} pixels)")
    console_bg = pixels[(100 * SCREEN_W + SCREEN_W - 1) * 3:(100 * SCREEN_W + SCREEN_W - 1) * 3 + 3]
    check(bg != console_bg, f"{label}: status background is indistinguishable from console")
    check(has_deltaos_label(pixels, bg), f"{label}: DeltaOS label not visible")
    return left, right


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=180 * SCALE)
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    # A fresh boot disk is built in the temporary directory. Do not attach
    # data_256mb.img or use make run/run-headless's optional DATA_IMAGE.
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={build / 'simple_disk.img'},format=raw,if=ide,index=0",
               "-boot", "order=c", "-rtc", "base=2024-02-29T12:00:00,clock=vm",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = QMP(qmp_path, process)
            guest = Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)
            print("Booted and reached shell", flush=True)

            initial = guest.screenshot()
            left, right = verify_bar(initial, "initial")
            until = deadline(15)
            while True:
                current = guest.screenshot()
                current_left, current_right = verify_bar(current, "clock")
                check(current_left == left, "left status text changed while idle")
                if current_right != right:
                    break
                if time.monotonic() >= until:
                    raise AssertionError("right status clock did not change while idle")
                time.sleep(0.35 * SCALE)
            print("Status clock ticks; left side is stable", flush=True)

            output = guest.type_command("clear")
            check(output == b"", f"clear: unexpected serial output {output!r}")
            cleared = guest.screenshot()
            cleared_left, _ = verify_bar(cleared, "after clear")
            check(cleared_left == left, "clear damaged left status text")
            check(region(cleared, 0, CELL_HEIGHT, SCREEN_W - 8, SCREEN_H) !=
                  region(initial, 0, CELL_HEIGHT, SCREEN_W - 8, SCREEN_H), "clear did not change console")

            # Each help prints well over six console rows. Four calls overflow
            # the 31-row console even immediately after clear.
            for i in range(4):
                output = guest.type_command("help")
                check(b"Available commands:\n" in output,
                      f"help {i + 1}: unexpected serial output {output!r}")
            scrolled = guest.screenshot()
            scrolled_left, _ = verify_bar(scrolled, "after scroll")
            check(scrolled_left == left, "scroll damaged left status text")
            check(region(scrolled, 0, CELL_HEIGHT, SCREEN_W - 8, SCREEN_H) !=
                  region(cleared, 0, CELL_HEIGHT, SCREEN_W - 8, SCREEN_H), "help did not alter console")
            print("Status survived clear and repeated help/scroll", flush=True)

            # Fixed leap day is far from midnight, so elapsed wall time cannot
            # change the expected date. Echo checks include physical Shift+5.
            for command_text, expected in (("date +%F", b"2024-02-29\n"),
                                           ("date +%d.%m.%Y", b"29.02.2024\n"),
                                           ("date +%a", b"Thu\n"),
                                           ("date '+%d %B %Y'", b"29 February 2024\n")):
                output = guest.type_command(command_text)
                check(output == expected,
                      f"{command_text}: expected {expected!r}, got {output!r}")
                print(f"{command_text}: {output.decode().strip()}", flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-1500:]!r}", file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-2000:]}", file=sys.stderr)
            raise
        finally:
            if qmp is not None:
                qmp.close()
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-status-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: headless QEMU status integration")
    return 0


if __name__ == "__main__":
    sys.exit(main())
