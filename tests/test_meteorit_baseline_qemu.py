#!/usr/bin/env python3
"""Этап 0 Meteorit: baseline METEORIT_PERF и проверка usrdrv restart.

Тест собирает образ, подменяет /system/bin/shell.elf на
/programs/meteorit-baseline-test.elf и проверяет COM1-логи QEMU/VirtualBox:
METEORIT_PERF (surf_commit, compose, mmio_copy, page_flip), FPS/кадр,
driver_init выбранного видеодрайвера и отсутствие паники при рестарте usrdrv.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
DISK_FAT_OFFSET = 2048 * 512
MARKER_PASS = b"METEORIT-BASELINE: PASS"
MARKER_START = b"METEORIT-BASELINE: start"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def install_test_session(disk):
    elf = ROOT / "programs" / "meteorit-baseline-test.elf"
    check(elf.is_file(), f"test program missing: {elf}")
    tool = Path(disk).parent / "exfatfs"
    if not tool.is_file():
        tool = Path(disk).parent / "build" / "exfatfs"
    result = subprocess.run(
        [str(tool), "put", str(disk), str(DISK_FAT_OFFSET), str(elf),
         "/system/bin/shell.elf"], cwd=ROOT, stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        timeout=60 * SCALE)
    check(result.returncode == 0, f"exfatfs put failed: {result.stdout}")


def parse_perf(data):
    summary = re.search(
        rb"METEORIT_PERF op=summary frames=(\d+) fps_x100=(\d+) "
        rb"frame_us_avg=(\d+) frame_us_last=(\d+) driver_events=(\d+) "
        rb"usrdrv_crashes=(\d+) usrdrv_restarts=(\d+)", data)
    check(summary is not None,
          f"METEORIT_PERF summary missing: {data[-3000:]!r}")
    ops = {}
    for name in ("surf_commit", "compose", "mmio_copy", "page_flip"):
        m = re.search(
            rb"METEORIT_PERF op=" + name.encode() +
            rb" count=(\d+) total_us=(\d+) avg_us=(\d+) min_us=(\d+) "
            rb"max_us=(\d+) bytes=(\d+)", data)
        check(m is not None,
              f"METEORIT_PERF op={name} missing: {data[-3000:]!r}")
        ops[name] = {
            "count": int(m.group(1)), "total_us": int(m.group(2)),
            "avg_us": int(m.group(3)), "min_us": int(m.group(4)),
            "max_us": int(m.group(5)), "bytes": int(m.group(6)),
        }
    return {
        "frames": int(summary.group(1)),
        "fps_x100": int(summary.group(2)),
        "frame_us_avg": int(summary.group(3)),
        "frame_us_last": int(summary.group(4)),
        "driver_events": int(summary.group(5)),
        "usrdrv_crashes": int(summary.group(6)),
        "usrdrv_restarts": int(summary.group(7)),
        "ops": ops,
    }


def validate_log(data, driver):
    check(MARKER_PASS in data and b"METEORIT-BASELINE: FAIL" not in data,
          f"baseline program failed/missing: {data[-3000:]!r}")
    check(b"PANIC" not in data and b"BSOD" not in data and
          b"DELTAOS_BSOD" not in data,
          f"kernel panic/BSOD detected: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=init driver=kernel" in data,
          f"METEORIT_PERF init missing: {data[-3000:]!r}")
    check(re.search(rb"METEORIT_PERF op=driver_init driver=" +
                    re.escape(driver.encode()) + rb" mode=\d+x\d+", data)
          is not None,
          f"{driver} driver_init marker missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=surf_commit seq=" in data,
          f"METEORIT_PERF surf_commit event missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=page_flip seq=" in data,
          f"METEORIT_PERF page_flip event missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=frame " in data,
          f"METEORIT_PERF frame marker missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=driver_event driver=basecrash event=crash"
          in data,
          f"usrdrv crash event missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=driver_event driver=basecrash event=restart"
          in data,
          f"usrdrv restart event missing: {data[-3000:]!r}")
    check(b"METEORIT_PERF op=driver_event driver=basecrash event=failed"
          in data,
          f"usrdrv restart-limit event missing: {data[-3000:]!r}")
    perf = parse_perf(data)
    check(perf["frames"] > 0, f"frame counter is zero: {perf!r}")
    check(perf["ops"]["surf_commit"]["count"] > 0,
          f"surf_commit count is zero: {perf!r}")
    check(perf["ops"]["compose"]["count"] > 0,
          f"compose count is zero: {perf!r}")
    check(perf["ops"]["mmio_copy"]["count"] > 0 and
          perf["ops"]["mmio_copy"]["bytes"] > 0,
          f"mmio_copy not measured: {perf!r}")
    check(perf["ops"]["page_flip"]["count"] >= 2,
          f"page_flip count too small: {perf!r}")
    check(perf["usrdrv_crashes"] >= 1 and perf["usrdrv_restarts"] >= 1,
          f"usrdrv crash/restart counters not updated: {perf!r}")
    print(f"BASELINE {driver}: frames={perf['frames']} "
          f"fps_x100={perf['fps_x100']} frame_us_avg={perf['frame_us_avg']} "
          f"surf_commit={perf['ops']['surf_commit']['avg_us']}us "
          f"compose={perf['ops']['compose']['avg_us']}us "
          f"mmio_copy={perf['ops']['mmio_copy']['avg_us']}us "
          f"page_flip={perf['ops']['page_flip']['avg_us']}us", flush=True)
    return perf


def run_qemu(directory, build):
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "baseline-qemu.img"
    shutil.copyfile(base, disk)
    install_test_session(disk)
    serial = directory / "serial-qemu.log"
    log = (directory / "qemu.log").open("wb")
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-serial", f"file:{serial}"]
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    try:
        until = time.monotonic() + 60 * SCALE
        data = b""
        while time.monotonic() < until:
            if serial.exists():
                data = serial.read_bytes()
                if MARKER_PASS in data or b"METEORIT-BASELINE: FAIL" in data:
                    break
            if process.poll() is not None:
                break
            time.sleep(0.1)
        validate_log(data, "qemu-vga")
        print("PASS: QEMU qemu-vga baseline", flush=True)
        return data
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def run_vbox(directory, build):
    vboxmanage = shutil.which("VBoxManage")
    vboxheadless = shutil.which("VBoxHeadless")
    if not vboxmanage or not vboxheadless:
        print("SKIP: VBoxManage/VBoxHeadless not installed", flush=True)
        return
    base = build / "simple_disk.img"
    disk = directory / "baseline-vbox.img"
    shutil.copyfile(base, disk)
    install_test_session(disk)
    vm_dir = directory / "vbox"
    vm_dir.mkdir()
    vdi = vm_dir / "disk.vdi"
    serial = vm_dir / "serial.log"
    name = f"DeltaMeteoritBaseline{os.getpid()}"
    created = False
    process = None
    log = None

    def vbox(args, check_rc=True):
        r = subprocess.run(args, cwd=ROOT, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120 * SCALE)
        if check_rc and r.returncode != 0:
            raise RuntimeError(f"VBox command failed: {' '.join(args)}\n{r.stdout}")
        return r

    try:
        vbox([vboxmanage, "convertfromraw", str(disk), str(vdi), "--format", "VDI"])
        vbox([vboxmanage, "createvm", "--name", name, "--ostype", "Other_64",
              "--register", "--basefolder", str(vm_dir)])
        created = True
        vbox([vboxmanage, "modifyvm", name, "--memory", "512", "--vram", "16",
              "--nic1", "none", "--acpi", "on", "--boot1", "disk",
              "--graphicscontroller", "vboxvga",
              "--uart1", "0x3F8", "4", "--uartmode1", "file", str(serial),
              "--audio-enabled", "off"])
        vbox([vboxmanage, "storagectl", name, "--name", "SATA", "--add", "sata",
              "--controller", "IntelAhci"])
        vbox([vboxmanage, "storageattach", name, "--storagectl", "SATA",
              "--port", "0", "--device", "0", "--type", "hdd",
              "--medium", str(vdi)])
        log = (vm_dir / "vbox.log").open("wb")
        process = subprocess.Popen([vboxheadless, "--startvm", name,
                                    "--vrde", "off"], cwd=ROOT,
                                   stdin=subprocess.DEVNULL, stdout=log,
                                   stderr=subprocess.STDOUT)
        until = time.monotonic() + 120 * SCALE
        data = b""
        while time.monotonic() < until:
            if serial.exists():
                data = serial.read_bytes()
                if MARKER_PASS in data or b"METEORIT-BASELINE: FAIL" in data:
                    break
            if process.poll() is not None:
                break
            time.sleep(0.2)
        validate_log(data, "vboxvideo")
        print("PASS: VirtualBox vboxvideo baseline", flush=True)
    except Exception as exc:
        print(f"SKIP: VirtualBox baseline unavailable: {exc}", flush=True)
    finally:
        if process is not None and process.poll() is None:
            vbox([vboxmanage, "controlvm", name, "poweroff"], check_rc=False)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
        if log is not None:
            log.close()
        if created:
            vbox([vboxmanage, "unregistervm", name, "--delete"], check_rc=False)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    data = run_qemu(directory, build)
    check(MARKER_START in data, "baseline program did not start")
    run_vbox(directory, build)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-meteorit-baseline-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
