#!/usr/bin/env python3
"""Этап 1 / T2 Meteorit: горячий перезапуск видеодрайвера и fallback на stdvga.

Сценарий 1 (горячий перезапуск):
  * boot с qemu-vga + drm-kms;
  * `delta-driver restart qemu-vga` перезапускает драйвер без перезагрузки;
  * DriverEvent restart, новый pid, DRM/card0 и drmtest продолжают работать.

Сценарий 2 (сломанный драйвер):
  * qemu-vga.drv заменяется на ELF, сразу завершающийся с ошибкой;
  * usrdrv делает crash-restart до лимита, затем заменяет драйвер на stdvga;
  * ядро поднимает стандартный framebuffer/DRM, паники нет.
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

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "
PART_OFFSET = 2048 * 512


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def start_vm(directory, disk, tag):
    serial = directory / f"serial-{tag}.log"
    qmp_path = directory / f"qmp-{tag}.sock"
    qemu_log = directory / f"qemu-{tag}.log"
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


def check_no_panic(data, tag):
    check(b"PANIC" not in data and b"BSOD" not in data and
          b"DELTAOS_BSOD" not in data,
          f"{tag}: kernel panic/BSOD detected: {data[-3000:]!r}")


def scenario_hot_restart(directory, base):
    disk = directory / "hotrestart.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log, serial = start_vm(directory, disk, "hotrestart")
    try:
        guest.wait_for(PROMPT, seconds=90)
        out = guest.type_command("/system/bin/delta-driver.elf list")
        m = re.search(rb"PKG qemu-vga 1\.0\.0 .*?state=RUNNING pid=(\d+)", out)
        check(m is not None, f"qemu-vga not running before restart: {out!r}")
        old_pid = int(m.group(1))
        check(b"PKG stdvga 1.0.0 type=2 state=STOPPED" in out,
              f"stdvga must stay stopped normally: {out!r}")

        out = guest.type_command("/system/bin/delta-driver.elf restart qemu-vga")
        check(b"PKG restarted: qemu-vga state=RUNNING" in out,
              f"hot restart qemu-vga failed: {out!r}")

        out = guest.type_command("/system/bin/delta-driver.elf list")
        m = re.search(rb"PKG qemu-vga 1\.0\.0 .*?state=RUNNING pid=(\d+)", out)
        check(m is not None, f"qemu-vga not running after restart: {out!r}")
        new_pid = int(m.group(1))
        check(new_pid != old_pid,
              f"qemu-vga pid did not change after hot restart: {old_pid}")

        out = guest.type_command("/programs/debug/testmenu.elf drm")
        check(b"DRM: card0 driver=bochs-vbe" in out and
              b"mode=1280x1024x32" in out,
              f"DRM card0 broken after hot restart: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drmtest")
        check(b"DRM TEST: PASS" in out and b"FAIL:" not in out,
              f"drmtest failed after hot restart: {out!r}")

        data = serial.read_bytes()
        check_no_panic(data, "hot-restart")
        check(data.count(b"QEMU-VGA ready") >= 2,
              f"qemu-vga did not reinitialize: {data[-2500:]!r}")
        check(b"METEORIT_PERF op=driver_event driver=qemu-vga event=restart" in data,
              f"hot restart DriverEvent missing: {data[-2500:]!r}")
        print("PASS: video adapter hot restart", flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_fallback(directory, base):
    disk = directory / "fallback.img"
    shutil.copyfile(base, disk)
    bad = ROOT / "programs" / "badvga.elf"
    check(bad.is_file(), f"broken driver helper missing: {bad}")
    tool = Path(base).parent / "exfatfs"
    result = subprocess.run(
        [str(tool), "put", str(disk), str(PART_OFFSET), str(bad),
         "/system/drivers/qemu-vga/qemu-vga.drv"], cwd=ROOT,
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True, timeout=60 * SCALE)
    check(result.returncode == 0, f"exfatfs put broken qemu-vga failed: {result.stdout}")

    process, qmp, guest, log, serial = start_vm(directory, disk, "fallback")
    try:
        guest.wait_for(PROMPT, seconds=120)
        out = guest.type_command("/system/bin/delta-driver.elf list")
        check(b"PKG qemu-vga 1.0.0 type=2 state=FAILED" in out,
              f"broken qemu-vga not FAILED: {out!r}")
        check(b"PKG stdvga 1.0.0 type=2 state=RUNNING" in out,
              f"stdvga fallback not running: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drm")
        check(b"DRM: card0 driver=bochs-vbe" in out and
              b"mode=1280x1024x32" in out,
              f"DRM fallback card0 not available: {out!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drmtest")
        check(b"DRM TEST: PASS" in out and b"FAIL:" not in out,
              f"drmtest failed after stdvga fallback: {out!r}")

        data = serial.read_bytes()
        check_no_panic(data, "fallback")
        check(b"BROKEN-VGA-TEST: exit with error" in data,
              f"broken driver was not started: {data[-3000:]!r}")
        check(b"METEORIT_PERF op=driver_event driver=qemu-vga event=crash" in data,
              f"crash DriverEvent missing: {data[-3000:]!r}")
        check(b"METEORIT_PERF op=driver_event driver=qemu-vga event=restart" in data,
              f"auto-restart DriverEvent missing: {data[-3000:]!r}")
        check(b"METEORIT_PERF op=driver_event driver=qemu-vga event=failed" in data,
              f"failed DriverEvent missing: {data[-3000:]!r}")
        check(b"METEORIT_PERF op=driver_event driver=qemu-vga event=fallback" in data,
              f"fallback DriverEvent missing: {data[-3000:]!r}")
        check(b"STDVGA ready" in data,
              f"stdvga initialization marker missing: {data[-3000:]!r}")
        print("PASS: broken video adapter replaced by standard stdvga", flush=True)
    finally:
        stop_vm(process, qmp, log)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    scenario_hot_restart(directory, base)
    scenario_fallback(directory, base)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-video-recovery-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
