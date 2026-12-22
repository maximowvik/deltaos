#!/usr/bin/env python3
"""QEMU-тест разделения shell и tty: boot -> kernel -> deltaInit -> dtty -> shell.

Проверяет:
  * deltaInit запускает сессию dtty.elf, dtty запускает shell.elf;
  * shell.elf — отдельный процесс-обработчик команд (является потомком dtty);
  * графические сервисы (compositor/meteoritd) не стартуют автоматически;
  * prompt и история команд принадлежат dtty (обновление пути, Up+Enter);
  * команды через shell работают (ls, cd, pwd, help).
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
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img missing")
    disk = directory / "dtty.img"
    shutil.copyfile(base, disk)
    serial = directory / "serial-dtty.log"
    qmp_path = directory / "qmp-dtty.sock"
    qemu_log = directory / "qemu-dtty.log"
    cmd = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
           "-display", "none", "-monitor", "none", "-no-reboot",
           "-drive", f"file={disk},format=raw,if=ide,index=0",
           "-boot", "order=c",
           "-rtc", "base=2026-12-22T10:00:00,clock=vm",
           "-serial", f"file:{serial}",
           "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(PROMPT, seconds=90)
        boot = serial.read_bytes()
        for needle in (b"[deltaInit] session=dtty.elf",
                       b"[dtty] starting",
                       b"[dtty] shell.elf started pid="):
            check(needle in boot,
                  f"boot chain marker missing {needle!r}: {boot[-3000:]!r}")
        order = [
            boot.find(b"[deltaInit] session=dtty.elf"),
            boot.find(b"[dtty] starting"),
            boot.find(b"[dtty] shell.elf started pid="),
        ]
        check(order == sorted(order) and all(x >= 0 for x in order),
              f"boot chain order incorrect: {order!r}")
        for forbidden in (b"[deltaInit] OpenRC service started: meteoritd",
                          b"[deltaInit] OpenRC service started: compositor",
                          b"METEORITD READY"):
            check(forbidden not in boot,
                  f"graphics started automatically: {forbidden!r}")
        check(b"rc-status stopped: meteoritd" in boot,
              f"meteoritd should be reported stopped: {boot[-3000:]!r}")

        dmesg = guest.type_command("dmesg")
        for needle in (b"[prog] pid=1 start /system/bin/deltainit.elf",
                       b"start /system/bin/dtty.elf",
                       b"start /system/bin/shell.elf"):
            check(needle in dmesg,
                  f"program start marker missing {needle!r}: {dmesg[-3000:]!r}")
        prog_order = [
            dmesg.find(b"start /system/bin/deltainit.elf"),
            dmesg.find(b"start /system/bin/dtty.elf"),
            dmesg.find(b"start /system/bin/shell.elf"),
        ]
        check(prog_order == sorted(prog_order) and all(x >= 0 for x in prog_order),
              f"program start order incorrect: {prog_order!r}")
        for forbidden in (b"start /system/services/meteoritd",
                          b"start /system/services/compositor"):
            check(forbidden not in dmesg,
                  f"graphics program started automatically: {forbidden!r}")

        out = guest.type_command("ls /system/bin")
        check(b"dtty.elf" in out and b"shell.elf" in out,
              f"/system/bin lacks dtty/shell: {out!r}")
        out = guest.type_command("ls /etc/services")
        check(b"dtty.link" in out and b"shell.link" in out,
              f"/etc/services lacks dtty/shell links: {out!r}")
        out = guest.type_command("cat /etc/services/dtty.link")
        check(b"exec=/system/bin/dtty.elf" in out and b"session=1" in out,
              f"dtty.link content unexpected: {out!r}")

        out = guest.type_command("help")
        check(b"Available commands:" in out, f"help failed: {out!r}")

        check(guest.type_command("cd /system") == b"",
              "cd /system produced unexpected output")
        check(b"[sda:/system] deltaos> " in serial.read_bytes(),
              "dtty prompt did not update cwd after cd")
        out = guest.type_command("pwd")
        check(out == b"sda:/system\n", f"pwd after cd: {out!r}")

        before = serial.read_bytes().count(b"sda:/system\n")
        guest.key("up")
        guest.key("ret")
        guest.wait_for(PROMPT, seconds=10)
        after = serial.read_bytes().count(b"sda:/system\n")
        check(after > before,
              "dtty history Up+Enter did not re-run previous command")

        data = serial.read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in data, f"kernel failure marker {bad!r}")
        print("PASS: deltaInit -> dtty -> shell, text tty and command handler",
              flush=True)
    finally:
        if qmp is not None:
            try:
                qmp.close()
            except Exception:
                pass
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log.close()


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-dtty-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
