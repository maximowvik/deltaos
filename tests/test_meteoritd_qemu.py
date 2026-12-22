#!/usr/bin/env python3
"""QEMU-тест этапа 3 Meteorit: системный композитор meteoritd.

Проверяется:
  * meteoritd установлен в /system/services/meteoritd, а сервис meteoritd.link
    имеет уровень graphics и не стартует автоматически в текстовом режиме;
  * одноразовая сцена (`once`) рисует перекрывающиеся окна, курсор и
    делает page flip (screendump содержит цвета окон);
  * `test-scene` проходит Z-order/damage/focus/implicit grab;
  * `test-mem` проверяет DeltaMemObject zero-copy;
  * `test-modeset` атомарно меняет режимы 800x600..1368x768 и возвращает
    исходный 1280x1024;
  * отсутствуют PANIC/BSOD.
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


def check(condition, message):
    if not condition:
        raise AssertionError(message)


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


def start_vm(directory, disk):
    serial = directory / "serial-meteoritd.log"
    qmp_path = directory / "qmp-meteoritd.sock"
    qemu_log = directory / "qemu-meteoritd.log"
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


def screenshot(guest, name):
    guest.screenshot_number += 1
    path = guest.directory / f"{name}.ppm"
    guest.qmp.command("screendump", {"filename": str(path)})
    return read_ppm_any(path)



def send_command_async(guest, text):
    """Отправить команду shell, не дожидаясь приглашения (для screendump)."""
    special = {" ": ("spc", False), ".": ("dot", False), "/": ("slash", False),
               "-": ("minus", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        elif ch.isascii() and ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isascii() and ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(f"no QEMU key mapping for {ch!r}")
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.08 * SCALE)
    guest.key("ret")
    guest.wait_for(b"\n")


def count_colors(pixels):
    colored = 0
    red = green = blue = 0
    for i in range(0, len(pixels), 3):
        r, g, b = pixels[i], pixels[i + 1], pixels[i + 2]
        mx, mn = max(r, g, b), min(r, g, b)
        if mx - mn > 40:
            colored += 1
        if r > 140 and g < 110 and b < 90:
            red += 1
        if g > 130 and r < 110 and b < 130:
            green += 1
        if b > 130 and r < 110 and g < 140:
            blue += 1
    return colored, red, green, blue


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "meteoritd.img"
    shutil.copyfile(base, disk)

    process, qmp, guest, log = start_vm(directory, disk)
    success = False
    try:
        guest.wait_for(PROMPT, seconds=90)
        boot = (directory / "serial-meteoritd.log").read_bytes()
        check(b"[deltaInit] rc-status stopped: meteoritd" in boot,
              f"meteoritd must not autostart (graphics level): {boot[-2500:]!r}")
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in boot, f"kernel failure marker {bad!r}: {boot[-2500:]!r}")

        out = guest.type_command("ls /system/services/meteoritd")
        check(b"meteoritd.elf" in out, f"/system/services/meteoritd missing elf: {out!r}")
        out = guest.type_command("ls /etc/services")
        check(b"meteoritd.link" in out.lower(),
              f"meteoritd.link missing: {out!r}")
        out = guest.type_command("cat /etc/services/meteoritd.link")
        check(b"level=graphics" in out,
              f"meteoritd.link should be level=graphics: {out!r}")

        # Отладочные режимы запускаем второй копией из /programs: shell и
        # kernel не дают запускать системный образ дважды, но ringpolicy
        # по-прежнему узнаёт meteoritd.elf и выдаёт класс service.
        guest.type_command("cp /system/services/meteoritd/meteoritd.elf /programs/meteoritd.elf")
        out = guest.type_command("ls /programs")
        check(b"meteoritd.elf" in out.lower(),
              f"/programs/meteoritd.elf copy missing: {out!r}")

        send_command_async(guest, "/programs/meteoritd.elf once")
        guest.wait_for(b"METEORITD SCENE: PASS", seconds=30)
        guest.wait_for(b"METEORITD READY", seconds=30)
        guest.wait_for(b"ipc=ok", seconds=30)
        guest.wait_for(b"METEORITD STOP frames=", seconds=30)
        width, height, pixels = screenshot(guest, "meteoritd-scene")
        check((width, height) == (1280, 1024),
              f"unexpected mode after meteoritd scene: {width}x{height}")
        colored, red, green, blue = count_colors(pixels)
        check(colored > 5000 and red > 1000 and green > 1000 and blue > 1000,
              f"composited windows missing from screen: colored={colored} "
              f"r={red} g={green} b={blue}")
        guest.wait_for(PROMPT, seconds=30)
        time.sleep(0.2)

        out = guest.type_command("/programs/meteoritd.elf test-scene")
        check(b"METEORITD SCENE: PASS" in out and b"grab=ok" in out,
              f"meteoritd test-scene failed: {out[-1500:]!r}")

        # Этап 4: DGL рисует в DeltaMemObject, meteoritd читает zero-copy.
        send_command_async(guest, "/programs/meteoritd.elf test-mem")
        guest.wait_for(b"METEORITD MEM: PASS", seconds=30)
        width, height, pixels = screenshot(guest, "meteoritd-mem")
        check((width, height) == (1280, 1024),
              f"unexpected mode after meteoritd mem: {width}x{height}")
        colored, red, green, blue = count_colors(pixels)
        check(colored > 1000 and red > 500 and blue > 500,
              f"DeltaMemObject scene missing from screen: colored={colored} "
              f"r={red} g={green} b={blue}")
        guest.wait_for(PROMPT, seconds=30)
        time.sleep(0.2)
        serial = (directory / "serial-meteoritd.log").read_bytes()
        check(b"zero_copy=ok" in serial,
              f"zero-copy marker missing: {serial[-1500:]!r}")

        out = guest.type_command("/programs/meteoritd.elf test-modeset")
        check(b"METEORITD MODESET: PASS" in out,
              f"meteoritd test-modeset failed: {out[-1500:]!r}")
        out = guest.type_command("/programs/fastfetch.elf")
        check(b"Resolution: 1280x1024" in out,
              f"original mode not restored after modeset: {out[-1200:]!r}")

        serial = (directory / "serial-meteoritd.log").read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in serial,
                  f"kernel failure marker {bad!r}: {serial[-2500:]!r}")
        success = True
        print("PASS: meteoritd daemon, scene/z-order/damage/grab, cursor, "
              "atomic modeset and page flip", flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-meteoritd-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
