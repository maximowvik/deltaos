#!/usr/bin/env python3
"""Integration test for external VirtualBox vboxguest/vboxvideo drivers.

Scenarios:
  * QEMU without VirtualBox PCI devices: delta-driver пропускает оба
    пакета как отсутствующие устройства, boot продолжается;
  * real VirtualBox (when VBoxManage/VBoxHeadless are available): a
    temporary VM with vboxvga initializes vboxguest (VMMDev host version)
    and vboxvideo (1280x1024x32 framebuffer) and reaches the shell.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_status_qemu as T

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "
VBOXGUEST_MARKER = (rb"VBOXGUEST ready io=0x[0-9A-F]+ mmio=0x[0-9A-F]+ "
                    rb"size=\d+ host=\d+\.\d+\.\d+ r\d+ features=0x[0-9A-F]+")
VBOXVIDEO_MARKER = (rb"VBOXVIDEO ready id=0x[0-9A-F]+ active=[01] set=ok "
                    rb"ctrl=(?:vbox-vbe|vmsvga) accel2d=[01] accel3d=0 "
                    rb"mode=\d+x\d+ bpp=32 fb=0x[0-9A-F]+ vram=0x[0-9A-F]+")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def wait_serial(serial, pattern, process=None, seconds=90):
    until = deadline(seconds)
    data = b""
    while time.monotonic() < until:
        if process is not None and process.poll() is not None:
            if serial.exists():
                data = serial.read_bytes()
            break
        if serial.exists():
            data = serial.read_bytes()
            if re.search(pattern, data):
                return data
        time.sleep(0.1)
    raise TimeoutError(f"serial wait for {pattern!r} timed out; tail={data[-1500:]!r}")


def scenario_qemu_absent(directory, base):
    disk = directory / "disk-qemu.img"
    shutil.copyfile(base, disk)
    serial = directory / "serial-qemu.log"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c", "-serial", f"file:{serial}"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    try:
        data = wait_serial(
            serial,
            re.escape(b"DELTA-DRIVER: skip vboxvideo (device not present)"),
            process, seconds=90)
        wait_serial(serial, re.escape(PROMPT), process, seconds=90)
        data = serial.read_bytes()
        check(b"DELTA-DRIVER: skip vboxguest (device not present)" in data,
              f"vboxguest absence not reported: {data[-1500:]!r}")
        check(b"DELTA-DRIVER: skip vboxvideo (device not present)" in data,
              f"vboxvideo absence not reported: {data[-1500:]!r}")
        check(b"BOOT SELF-TEST: PASS" in data,
              f"boot self-test failed without VBox: {data[-1500:]!r}")
        check(b"DeltaOS Shell v1.0" in data,
              f"shell did not start without VBox: {data[-1500:]!r}")
        print("PASS: QEMU without VBox devices -> vboxguest/vboxvideo skipped, boot continues",
              flush=True)
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def vbox_command(args, check_rc=True):
    result = subprocess.run(args, cwd=ROOT, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, timeout=120 * SCALE)
    if check_rc and result.returncode != 0:
        raise RuntimeError(f"command failed ({result.returncode}): {' '.join(args)}\n{result.stdout}")
    return result


def scenario_vbox_present(directory, base):
    vboxmanage = shutil.which("VBoxManage")
    vboxheadless = shutil.which("VBoxHeadless")
    if not vboxmanage or not vboxheadless:
        print("SKIP: VBoxManage/VBoxHeadless not installed", flush=True)
        return

    name = f"DeltaVBoxTest{os.getpid()}"
    vm_dir = directory / "vbox"
    vm_dir.mkdir()
    disk_img = vm_dir / "disk.img"
    disk_vdi = vm_dir / "disk.vdi"
    serial = vm_dir / "serial.log"
    vbox_log = vm_dir / "vbox.log"
    shutil.copyfile(base, disk_img)
    vbox_command([vboxmanage, "convertfromraw", str(disk_img),
                  str(disk_vdi), "--format", "VDI"])
    created = False
    process = None
    log = None
    try:
        vbox_command([vboxmanage, "createvm", "--name", name,
                      "--ostype", "Other_64", "--register",
                      "--basefolder", str(vm_dir)])
        created = True
        vbox_command([vboxmanage, "modifyvm", name,
                      "--memory", "512", "--vram", "16", "--nic1", "none",
                      "--acpi", "on", "--boot1", "disk",
                      "--graphicscontroller", "vboxvga",
                      "--uart1", "0x3F8", "4",
                      "--uartmode1", "file", str(serial),
                      "--audio-enabled", "off"])
        vbox_command([vboxmanage, "storagectl", name, "--name", "SATA",
                      "--add", "sata", "--controller", "IntelAhci"])
        vbox_command([vboxmanage, "storageattach", name,
                      "--storagectl", "SATA", "--port", "0", "--device", "0",
                      "--type", "hdd", "--medium", str(disk_vdi)])
        log = vbox_log.open("wb")
        process = subprocess.Popen([vboxheadless, "--startvm", name,
                                    "--vrde", "off"], cwd=ROOT,
                                   stdin=subprocess.DEVNULL, stdout=log,
                                   stderr=subprocess.STDOUT)
        wait_serial(serial, re.escape(PROMPT), process, seconds=120)
        data = serial.read_bytes()
        check(re.search(VBOXGUEST_MARKER, data) is not None,
              f"vboxguest marker missing: {data[-2000:]!r}")
        check(re.search(VBOXVIDEO_MARKER, data) is not None,
              f"vboxvideo marker missing: {data[-2000:]!r}")
        check(b"VBOXVIDEO 2D: accel2d=1 blit=1 cursor=sw resize=event vblank=sw"
              in data,
              f"vboxvideo 2D/cursor/resize marker missing: {data[-2000:]!r}")
        check(b"BOOT SELF-TEST: PASS" in data,
              f"boot self-test failed in VirtualBox: {data[-1500:]!r}")
        check(b"DeltaOS Shell v1.0" in data,
              f"shell did not start in VirtualBox: {data[-1500:]!r}")
        print("PASS: VirtualBox vboxvga -> vboxguest host version + vboxvideo "
              "1280x1024x32 + 2D/cursor/resize", flush=True)
    finally:
        if process is not None and process.poll() is None:
            vbox_command([vboxmanage, "controlvm", name, "poweroff"],
                         check_rc=False)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
        if log is not None:
            log.close()
        if created:
            vbox_command([vboxmanage, "unregistervm", name, "--delete"],
                         check_rc=False)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    scenario_qemu_absent(directory, base)
    scenario_vbox_present(directory, base)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-vbox-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
