#!/usr/bin/env python3
"""QEMU integration test for external driver packages (/system/drivers).

Scenarios:
  * empty /system/drivers (системные пакеты удалены): shell starts with
    built-in kernel drivers only;
  * valid package: qemu-vga + okdrv (разрешён в /etc/drivers.conf) loaded
    at boot; отсутствующие устройства пропускаются; okdrv виден через
    `drivers` (count=22) и /system/delta-driver.elf;
  * legacy package: manifest.json (без driver_manifest.json) загружается
    как fallback;
  * dependency package: depdrv (deps: [okdrv]) загружается после okdrv,
    выгрузка зависимости блокируется, ручная загрузка подтягивает deps;
  * hot-plug: фоновый watcher и `delta-driver hotplug --once` загружают
    присутствующий драйвер, выключенный из autoload;
  * broken manifest / broken ELF -> BSOD DRIVER_PACKAGE_INVALID (0xC0);
  * forbidden syscall -> BSOD DRIVER_SANDBOX_VIOLATION (0xC1);
  * driver returning/terminating -> BSOD DRIVER_CRASHED (0xC2).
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


def clear_system_drivers(image):
    subprocess.run(["mdeltree", "-i", f"{image}@@{PART_OFFSET}",
                    "::system/drivers"], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def inject_package(image, name, files):
    volume = f"{image}@@{PART_OFFSET}"
    subprocess.run(["mmd", "-i", volume, "::system"],
                   check=False, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    subprocess.run(["mmd", "-i", volume, "::system/drivers"],
                   check=False, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    subprocess.run(["mmd", "-i", volume, f"::system/drivers/{name}"],
                   check=False, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    for src, dst in files:
        subprocess.run(["mcopy", "-i", volume, str(src),
                        f"::system/drivers/{name}/{dst}"], check=True)


def package_files(directory):
    return [(p, p.name) for p in sorted(directory.iterdir())
            if p.is_file() and p.name != "package.stamp"]


def inject_drivers_conf(image, extra_lines):
    volume = f"{image}@@{PART_OFFSET}"
    conf = ROOT / "etc" / "drivers.conf"
    text = conf.read_text(encoding="utf-8") if conf.exists() else ""
    if extra_lines:
        text += "\n# test packages\n" + "\n".join(extra_lines) + "\n"
    tmp = Path(image).with_suffix(".drivers.conf")
    tmp.write_text(text, encoding="utf-8")
    subprocess.run(["mmd", "-i", volume, "::etc"],
                   check=False, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    subprocess.run(["mcopy", "-o", "-i", volume, str(tmp),
                    "::etc/drivers.conf"], check=True)


def scenario_empty(directory, base):
    disk = directory / "disk-empty.img"
    shutil.copyfile(base, disk)
    clear_system_drivers(disk)
    process, qmp, guest, log, _serial = start_vm(directory, disk, "empty")
    try:
        guest.wait_for(PROMPT, seconds=90)
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"DRIVERS: count=0" in out,
              f"empty /system/drivers should report count=0: {out!r}")
        check(b"only built-in kernel drivers active" in out,
              f"built-in shell fallback message missing: {out!r}")
        out = guest.type_command("help")
        check(b"drivers" in out, f"built-in shell not functional: {out!r}")
        out = guest.type_command("ls /system")
        check(b"delta-driver.elf" in out.lower(),
              f"/system/delta-driver.elf missing: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG count=0" in out,
              f"delta-driver list mismatch with empty packages: {out!r}")
        print("PASS: empty /system/drivers -> built-in shell with kernel drivers",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_valid(directory, base, pkgs):
    disk = directory / "disk-ok.img"
    shutil.copyfile(base, disk)
    inject_package(disk, "okdrv", package_files(pkgs / "okdrv"))
    inject_drivers_conf(disk, ["okdrv any auto"])
    process, qmp, guest, log, _serial = start_vm(directory, disk, "ok")
    try:
        guest.wait_for(rb"OKDRV ready", seconds=90)
        guest.wait_for(PROMPT, seconds=90)
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"DRIVERS: count=23" in out,
              f"system+test packages not reported: {out!r}")
        check(b"okdrv 1.0.0 type=4 state=RUNNING" in out,
              f"okdrv metadata/state missing: {out!r}")
        check(b"qemu-vga 1.0.0 type=2 state=RUNNING" in out,
              f"qemu-vga missing from drivers: {out!r}")
        check(b"drm-kms 1.0.0 type=2 state=RUNNING" in out,
              f"drm-kms external driver missing from drivers: {out!r}")
        check(b"qemu-ac97 1.0.0 type=3 state=STOPPED" in out,
              f"absent qemu-ac97 must not be loaded: {out!r}")
        check(b"vboxguest 1.0.0 type=0 state=STOPPED" in out,
              f"absent vboxguest must not be loaded: {out!r}")
        check(b"vboxvideo 1.0.0 type=2 state=STOPPED" in out,
              f"absent vboxvideo must not be loaded: {out!r}")
        check(b"intel-hda 1.0.0 type=3 state=STOPPED" in out,
              f"absent intel-hda must not be loaded: {out!r}")
        check(b"es1371 1.0.0 type=3 state=STOPPED" in out,
              f"absent es1371 must not be loaded: {out!r}")
        check(b"sb16 1.0.0 type=3 state=STOPPED" in out,
              f"absent sb16 must not be loaded: {out!r}")
        check(b"conf=okdrv.conf" in out,
              f"manifest conf not reported: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out,
              f"delta-driver list missing okdrv: {out!r}")
        check(b"PKG qemu-vga 1.0.0 type=2 state=RUNNING" in out,
              f"delta-driver list missing qemu-vga: {out!r}")
        check(b"PKG qemu-ac97 1.0.0 type=3 state=STOPPED" in out,
              f"delta-driver list should show qemu-ac97 stopped: {out!r}")
        out = guest.type_command("/system/delta-driver.elf load es1371")
        check(b"device not present" in out and b"state=STOPPED" not in out,
              f"delta-driver load must skip absent device: {out!r}")
        out = guest.type_command("/system/delta-driver.elf info okdrv")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out and
              b"path=/system/drivers/okdrv/okdrv.drv" in out and
              b"autoload=yes" in out,
              f"delta-driver info mismatch: {out!r}")
        out = guest.type_command("/system/delta-driver.elf unload okdrv")
        check(b"PKG unloaded: okdrv" in out,
              f"delta-driver unload failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=STOPPED" in out,
              f"okdrv should be stopped after unload: {out!r}")
        out = guest.type_command("/system/delta-driver.elf load okdrv")
        check(b"PKG loaded: okdrv" in out,
              f"delta-driver reload failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf disable okdrv")
        check(b"autoload disabled" in out,
              f"delta-driver disable failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out and
              b"autoload=no" in out,
              f"disable was not reflected in list/config: {out!r}")
        out = guest.type_command("/system/delta-driver.elf enable okdrv")
        check(b"autoload enabled" in out,
              f"delta-driver enable failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out and
              b"autoload=yes" in out,
              f"enable was not reflected in list/config: {out!r}")
        out = guest.type_command("ls /system/drivers/okdrv")
        for filename in (b"okdrv.drv", b"driver_manifest.json", b"okdrv.conf",
                         b"okdrv.dat"):
            check(filename.lower() in out.lower(),
                  f"{filename!r} not present in package dir: {out!r}")
        print("PASS: valid /system/drivers/okdrv package loaded at boot",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_dependency(directory, base, pkgs):
    disk = directory / "disk-dep.img"
    shutil.copyfile(base, disk)
    inject_package(disk, "okdrv", package_files(pkgs / "okdrv"))
    inject_package(disk, "depdrv", package_files(pkgs / "depdrv"))
    inject_drivers_conf(disk, ["okdrv any auto", "depdrv any auto"])
    process, qmp, guest, log, serial = start_vm(directory, disk, "dep")
    try:
        guest.wait_for(rb"DEPDRV ready", seconds=90)
        guest.wait_for(PROMPT, seconds=90)
        data = serial.read_bytes()
        check(b"OKDRV ready" in data and b"DEPDRV ready" in data,
              f"dependency markers missing: {data[-1200:]!r}")
        check(data.index(b"OKDRV ready") < data.index(b"DEPDRV ready"),
              "okdrv must be loaded before depdrv")
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"DRIVERS: count=24" in out,
              f"dependency packages not reported: {out!r}")
        check(b"okdrv 1.0.0 type=4 state=RUNNING" in out and
              b"depdrv 1.0.0 type=0 state=RUNNING" in out,
              f"dependency packages not running: {out!r}")
        out = guest.type_command("/system/delta-driver.elf info depdrv")
        check(b"deps=okdrv" in out,
              f"deps not reported by info: {out!r}")
        out = guest.type_command("/system/delta-driver.elf unload okdrv")
        check(b"PKG unload failed: okdrv" in out,
              f"running dependency should block unload: {out!r}")
        out = guest.type_command("/system/delta-driver.elf unload depdrv")
        check(b"PKG unloaded: depdrv" in out,
              f"depdrv unload failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf unload okdrv")
        check(b"PKG unloaded: okdrv" in out,
              f"okdrv unload failed after depdrv: {out!r}")
        out = guest.type_command("/system/delta-driver.elf load depdrv")
        check(b"PKG loaded: depdrv" in out,
              f"manual depdrv load failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out and
              b"PKG depdrv 1.0.0 type=0 state=RUNNING" in out,
              f"manual load did not load dependency: {out!r}")
        print("PASS: dependency ordering, unload guard and recursive load",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_hotplug(directory, base, pkgs):
    disk = directory / "disk-hotplug.img"
    shutil.copyfile(base, disk)
    inject_package(disk, "okdrv", package_files(pkgs / "okdrv"))
    inject_drivers_conf(disk, ["okdrv any manual"])
    process, qmp, guest, log, serial = start_vm(directory, disk, "hotplug")
    try:
        guest.wait_for(PROMPT, seconds=90)
        deadline = time.monotonic() + 30 * SCALE
        data = serial.read_bytes()
        while b"DELTA-HOTPLUG: watching" not in data:
            check(process.poll() is None,
                  f"QEMU exited while waiting for hotplug watcher ({process.returncode})")
            check(time.monotonic() < deadline,
                  f"hotplug watcher missing in serial: {data[-1200:]!r}")
            time.sleep(0.05)
            data = serial.read_bytes()
        out = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=STOPPED" in out,
              f"manual okdrv must stay stopped at boot: {out!r}")
        out = guest.type_command("/system/delta-driver.elf enable okdrv")
        check(b"autoload enabled" in out,
              f"hotplug enable failed: {out!r}")
        out = guest.type_command("/system/delta-driver.elf hotplug --once")
        out_list = guest.type_command("/system/delta-driver.elf list")
        check(b"PKG okdrv 1.0.0 type=4 state=RUNNING" in out_list,
              f"hotplug-loaded driver not running: {out!r} / {out_list!r}")
        if b"DELTA-HOTPLUG: loaded okdrv" in out:
            check(b"DELTA-HOTPLUG: scan loaded=1 failed=0" in out,
                  f"hotplug --once scan mismatch: {out!r}")
        print("PASS: hotplug watcher + on-demand device scan", flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_legacy(directory, base, pkgs):
    disk = directory / "disk-legacy.img"
    shutil.copyfile(base, disk)
    files = []
    for src, dst in package_files(pkgs / "okdrv"):
        if dst == "driver_manifest.json":
            dst = "manifest.json"
        files.append((src, dst))
    inject_package(disk, "okdrv", files)
    inject_drivers_conf(disk, ["okdrv any auto"])
    process, qmp, guest, log, _serial = start_vm(directory, disk, "legacy")
    try:
        guest.wait_for(rb"OKDRV ready", seconds=90)
        guest.wait_for(PROMPT, seconds=90)
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"DRIVERS: count=23" in out,
              f"legacy manifest package not reported: {out!r}")
        check(b"okdrv 1.0.0 type=4 state=RUNNING" in out,
              f"legacy manifest metadata/state missing: {out!r}")
        check(b"qemu-ac97 1.0.0 type=3 state=STOPPED" in out,
              f"legacy scenario must not load absent audio: {out!r}")
        out = guest.type_command("ls /system/drivers/okdrv")
        check(b"manifest.json" in out.lower(),
              f"legacy manifest not present in package dir: {out!r}")
        print("PASS: legacy manifest.json fallback loaded at boot",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def scenario_bsod(directory, name, files, tag, code, label):
    disk = directory / f"disk-{tag}.img"
    shutil.copyfile(directory / "disk-empty.img", disk)
    inject_package(disk, name, files)
    inject_drivers_conf(disk, [f"{name} any auto"])
    process, qmp, guest, log, _serial = start_vm(directory, disk, tag)
    try:
        marker = f"DELTAOS_BSOD: code=0x{code:08X} name={label}".encode()
        guest.wait_for(re.escape(marker), seconds=90)
        stop_marker = f"STOP CODE: 0x{code:08X}".encode()
        guest.wait_for(re.escape(stop_marker), seconds=10)
        print(f"PASS: {tag} -> BSOD {label} (0x{code:08X})", flush=True)
    finally:
        stop_vm(process, qmp, log)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all",
                    "test-driver-packages"], cwd=ROOT, check=True,
                   timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    pkgs = build / "test-drivers"
    for pkg in ("okdrv", "depdrv", "badcall", "crashdrv"):
        drv = pkgs / pkg / f"{pkg}.drv"
        check(drv.is_file() and drv.read_bytes()[:4] == b"\x7fELF",
              f"{pkg}.drv is not an ELF binary")

    scenario_empty(directory, base)
    scenario_valid(directory, base, pkgs)
    scenario_legacy(directory, base, pkgs)
    scenario_dependency(directory, base, pkgs)
    scenario_hotplug(directory, base, pkgs)

    bad_manifest = directory / "bad_manifest.json"
    bad_manifest.write_text('{"format": 1, "name": "broken"', encoding="ascii")
    dir_broken = directory / "broken.elf"
    dir_broken.write_bytes(b"this is not an ELF binary\n")
    scenario_bsod(directory, "broken", [
        (bad_manifest, "driver_manifest.json"),
        (dir_broken, "broken.drv"),
    ], "bad-manifest", 0xC0, "DRIVER_PACKAGE_INVALID")

    good_manifest = directory / "broken.json"
    good_manifest.write_text(
        '{"format":1,"name":"broken","version":"1.0.0"}\n', encoding="ascii")
    scenario_bsod(directory, "broken", [
        (good_manifest, "driver_manifest.json"),
        (dir_broken, "broken.drv"),
    ], "bad-elf", 0xC0, "DRIVER_PACKAGE_INVALID")

    scenario_bsod(directory, "badcall", package_files(pkgs / "badcall"),
                  "badcall", 0xC1, "DRIVER_SANDBOX_VIOLATION")
    scenario_bsod(directory, "crashdrv", package_files(pkgs / "crashdrv"),
                  "crashdrv", 0xC2, "DRIVER_CRASHED")


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-driverpkg-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
