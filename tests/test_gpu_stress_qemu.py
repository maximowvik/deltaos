#!/usr/bin/env python3
"""Этап 7 / 7.1.4 / 7.T1: стресс-тест GPU/DRM в QEMU.

Проверяет повторные циклы modeset/page-flip (drmtest stress), многократный
hot-restart qemu-vga, сохранение DRM card0 и ввода shell, отсутствие
BSOD/паники и возврат консольного режима 1280x1024.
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


def start_vm(directory, disk):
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
    T.check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "stress.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log, serial = start_vm(directory, disk)
    try:
        guest.wait_for(re.escape(PROMPT), seconds=90)
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        T.check(b"drm-kms 1.0.0 type=2 state=RUNNING" in out,
                f"drm-kms not running: {out!r}")

        for i in range(3):
            out = guest.type_command("/programs/debug/testmenu.elf drmtest stress")
            T.check(b"DRM STRESS:" in out and b"PASS" in out and
                    b"FAIL:" not in out,
                    f"stress iteration {i} failed: {out!r}")
            out = guest.type_command("/programs/debug/testmenu.elf drm")
            T.check(b"DRM: card0" in out and b"mode=1280x1024x32" in out,
                    f"DRM info after stress {i}: {out!r}")
            out = guest.type_command("date +%F")
            T.check(b"2026-12-15" in out,
                    f"shell input lost after stress {i}: {out!r}")
            if i < 2:
                out = guest.type_command(
                    "/system/bin/delta-driver.elf restart qemu-vga")
                T.check(b"PKG restarted: qemu-vga state=RUNNING" in out,
                        f"qemu-vga restart {i} failed: {out!r}")

        out = guest.type_command("/system/bin/delta-driver.elf list")
        T.check(b"PKG qemu-vga 1.0.0 type=2 state=RUNNING" in out,
                f"qemu-vga not running after stress: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drmtest stress")
        T.check(b"DRM STRESS:" in out and b"PASS" in out and
                b"FAIL:" not in out,
                f"final stress failed: {out!r}")

        pixels = guest.screenshot()
        T.verify_bar(pixels, "gpu stress final")

        data = serial.read_bytes()
        T.check(b"PANIC" not in data and b"BSOD" not in data and
                b"DELTAOS_BSOD" not in data,
                "kernel panic/BSOD detected during GPU stress")
        T.check(data.count(b"QEMU-VGA ready") >= 3,
                f"qemu-vga reinitialized fewer than 3 times: {data[-3000:]!r}")
        T.check(data.count(b"event=restart") >= 2,
                f"DriverEvent restart records missing: {data[-3000:]!r}")
        print("PASS: GPU stress (modeset/flip/restart/input, QEMU)")
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-gpu-stress-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
