#!/usr/bin/env python3
"""UEFI boot integration test: OVMF -> BOOTX64.EFI -> KERNEL.BIN -> shell.

Builds the ESP image with `make uefi` (clang/lld-link required), boots it
under qemu-system-x86_64 with OVMF and checks, via debugcon, the ordered
stage markers of both bootloaders and the kernel:

    U  efi_main entered        F  KERNEL.BIN read from ESP
    G  GOP located             X  ExitBootServices done
    P  switched to PM32        K/C kernel _start / before main

Then takes a QMP screendump and checks that the kernel actually rendered
its GOP 32bpp console (dark-blue background distinct colours and the
cyan summary text), i.e. the framebuffer handed over in boot_info was
used instead of the machine being left in the firmware console.

Run from any directory: python3 tests/test_uefi_qemu.py
QEMU_X64, OVMF_FD and TIMEOUT_SCALE can be set in the environment.
"""

import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_status_qemu as T

SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU_X64", "qemu-system-x86_64")
MARKERS = b"UFGXPKC"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def find_ovmf(directory):
    """Return QEMU args for firmware: combined fd via -bios if present,
    otherwise a pflash CODE/VARS pair with a writable copy of VARS."""
    env_fd = os.environ.get("OVMF_FD")
    candidates = []
    if env_fd:
        candidates.append(Path(env_fd))
    candidates += [
        Path("/usr/share/ovmf/x64/OVMF.4m.fd"),
        Path("/usr/share/OVMF/x64/OVMF.4m.fd"),
        Path("/usr/share/qemu/OVMF.fd"),
    ]
    for cand in candidates:
        if cand.is_file():
            return ["-bios", str(cand)]
    for base in (Path("/usr/share/ovmf/x64"), Path("/usr/share/OVMF/x64"),
                 Path("/usr/share/qemu")):
        code = base / "OVMF_CODE.4m.fd"
        vars_ = base / "OVMF_VARS.4m.fd"
        if code.is_file() and vars_.is_file():
            writable_vars = directory / "OVMF_VARS.fd"
            shutil.copyfile(vars_, writable_vars)
            return [
                "-drive", f"if=pflash,format=raw,readonly=on,file={code}",
                "-drive", f"if=pflash,format=raw,file={writable_vars}",
            ]
    raise AssertionError("OVMF firmware not found (set OVMF_FD)")


class QMP:
    def __init__(self, path, process):
        until = deadline(30)
        while True:
            check(process.poll() is None, f"QEMU exited early ({process.returncode})")
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.connect(str(path))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                self.sock.close()
                check(time.monotonic() < until, "QMP socket did not appear")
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
            check(bool(line), "QMP disconnected")
            reply = json.loads(line)
            if "event" in reply:
                continue
            check("error" not in reply, f"QMP {name}: {reply.get('error')}")
            return reply["return"]

    def close(self):
        self.reader.close()
        self.sock.close()


def wait_markers(debug_path, process):
    until = deadline(60)
    seen = b""
    while time.monotonic() < until:
        check(process.poll() is None, f"QEMU exited early ({process.returncode})")
        try:
            seen = debug_path.read_bytes()
        except FileNotFoundError:
            seen = b""
        # Ordered subsequence U F G X P K C in the debugcon stream.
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
    raise TimeoutError(f"UEFI boot markers {MARKERS!r} not seen; debugcon={seen!r}")


def wait_prompt(serial_path, process):
    """Wait until the shell prompt appears on serial: the cyan CPU/RAM/Disk
    summary is drawn on the GOP console before the first prompt, so a
    screendump taken right after the boot markers can race ahead of it
    (AHCI probing happens in between)."""
    until = deadline(60)
    seen = b""
    while time.monotonic() < until:
        check(process.poll() is None, f"QEMU exited early ({process.returncode})")
        try:
            seen = serial_path.read_bytes()
        except FileNotFoundError:
            seen = b""
        if b"deltaos> " in seen:
            return
        time.sleep(0.1)
    raise TimeoutError(f"shell prompt not seen on serial; tail={seen[-500:]!r}")


def parse_ppm(path):
    data = path.read_bytes()
    check(data[:2] == b"P6", "screendump is not P6 PPM")
    # Header: magic, width, height, maxval (whitespace/comments allowed),
    # then a single whitespace byte before the raster.
    tokens = []
    i = 2
    while len(tokens) < 3:
        while i < len(data) and data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b"#":
            while i < len(data) and data[i:i + 1] != b"\n":
                i += 1
            continue
        j = i
        while j < len(data) and not data[j:j + 1].isspace():
            j += 1
        tokens.append(int(data[i:j]))
        i = j
    i += 1  # single whitespace after maxval
    width, height, _maxval = tokens
    raster = data[i:]
    check(len(raster) >= width * height * 3, "short PPM raster")
    return width, height, raster


def check_screendump(path):
    width, height, raster = parse_ppm(path)
    colours = set()
    cyan = False
    # Sample every 7th pixel: palette text on dark background gives a
    # handful of colours; the cyan CPU/RAM/Disk summary must be present.
    for off in range(0, width * height * 3, 3 * 7):
        r, g, b = raster[off], raster[off + 1], raster[off + 2]
        colours.add((r, g, b))
        if r < 170 and g > 180 and b > 180:
            cyan = True
    check(len(colours) >= 4, f"screendump looks blank ({len(colours)} colours)")
    check(cyan, "cyan system summary not found on GOP framebuffer")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "uefi"], cwd=ROOT, check=True,
                   timeout=180 * SCALE)
    esp = build / "esp.img"
    check(esp.is_file(), "esp.img was not created")

    debug = directory / "debug.log"
    serial = directory / "serial.log"
    shot = directory / "shot.ppm"
    qmp_path = directory / "qmp.sock"
    command = [QEMU, "-machine", "q35,accel=tcg", "-m", "256", "-display", "none",
               "-monitor", "none", "-serial", f"file:{serial}", "-no-reboot", "-snapshot",
               "-vga", "std", "-drive", f"file={esp},format=raw,if=ide,index=0",
               "-boot", "order=c", "-debugcon", f"file:{debug}",
               "-qmp", f"unix:{qmp_path},server,nowait"]
    command[1:1] = find_ovmf(directory)
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL)
    qmp = None
    try:
        wait_markers(debug, process)
        print(f"PASS: markers {MARKERS.decode()} in debugcon", flush=True)
        wait_prompt(serial, process)
        serial_data = serial.read_bytes() if serial.exists() else b""
        check(b"Disk sda:" in serial_data,
              f"UEFI SATA disk summary missing: {serial_data[-800:]!r}")
        qmp = QMP(qmp_path, process)
        qmp.command("screendump", {"filename": str(shot)})
        check_screendump(shot)
        guest = T.Guest(qmp, serial, process, directory)
        guest.pos = len(serial_data)
        out = guest.type_command("ls")
        check(b"programs" in out.lower() and b"system" in out.lower(),
              f"SATA/AHCI root listing failed: {out!r}")
        guest.type_command("cd system")
        out = guest.type_command("ls")
        check(b"kernel.bin" in out.lower() and b"shell.elf" in out.lower(),
              f"SATA/AHCI /system listing failed: {out!r}")
        print("PASS: GOP 32bpp console rendered (cyan summary)", flush=True)
        print("PASS: UEFI GPT disk loaded over AHCI/SATA", flush=True)
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()

    subprocess.run(["make", f"BUILD_DIR={build}", "iso"], cwd=ROOT, check=True,
                   timeout=180 * SCALE)
    iso = build / "deltaos.iso"
    check(iso.is_file(), "deltaos.iso was not created")
    boot_iso_uefi(iso, directory)
    print("PASS: UEFI boot (GPT disk and SATA CD ISO)", flush=True)


def boot_iso_uefi(iso_path, directory):
    debug = directory / "iso-debug.log"
    serial = directory / "iso-serial.log"
    shot = directory / "iso-shot.ppm"
    qmp_path = directory / "iso-qmp.sock"
    command = [QEMU, "-machine", "q35,accel=tcg", "-m", "256", "-display", "none",
               "-monitor", "none", "-serial", f"file:{serial}", "-no-reboot",
               "-snapshot", "-vga", "std", "-cdrom", str(iso_path),
               "-boot", "order=d", "-debugcon", f"file:{debug}",
               "-qmp", f"unix:{qmp_path},server,nowait"]
    command[1:1] = find_ovmf(directory)
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL)
    qmp = None
    try:
        wait_markers(debug, process)
        wait_prompt(serial, process)
        serial_data = serial.read_bytes() if serial.exists() else b""
        check(b"CD/DVD" in serial_data and b"no FAT volume" not in serial_data,
              f"UEFI ISO/SATA CD summary missing CD/DVD: {serial_data[-800:]!r}")
        qmp = QMP(qmp_path, process)
        qmp.command("screendump", {"filename": str(shot)})
        check_screendump(shot)
        guest = T.Guest(qmp, serial, process, directory)
        guest.pos = len(serial_data)
        out = guest.type_command("ls")
        check(b"programs" in out.lower() and b"system" in out.lower(),
              f"UEFI ISO root listing lacks programs/system: {out!r}")
        guest.type_command("cd system")
        out = guest.type_command("ls")
        check(b"kernel.bin" in out.lower() and b"shell.elf" in out.lower(),
              f"UEFI ISO /system listing incomplete: {out!r}")
        guest.type_command("cd /programs")
        out = guest.type_command("ls")
        check(b"debug" in out.lower(),
              f"UEFI ISO /programs listing incomplete: {out!r}")
        guest.type_command("cd debug")
        out = guest.type_command("ls")
        check(b"testmenu.elf" in out.lower(),
              f"UEFI ISO /programs/debug listing incomplete: {out!r}")
        out = guest.type_command("./testmenu.elf deltafstest")
        check(b"DELTAFS TEST: PASS" in out and b"FAIL:" not in out,
              f"running program from UEFI ISO failed: {out!r}")
        print("PASS: UEFI ISO boots from SATA CD and /programs works", flush=True)
    finally:
        if qmp is not None:
            qmp.close()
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
        with tempfile.TemporaryDirectory(prefix="deltaos-uefi-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
