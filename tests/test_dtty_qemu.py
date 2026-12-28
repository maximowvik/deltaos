#!/usr/bin/env python3
"""QEMU-тест графической сессии: boot -> deltaInit -> meteoritd/WM -> dtty -> shell.

Проверяет:
  * deltaInit автоматически запускает meteoritd (WM) на уровне graphics;
  * dtty открывает центрированное окно командной строки с заголовком и
    кнопками управления, используя /etc/dtty.conf;
  * deltaos_comand_line_interpretator.elf — отдельный стандартный обработчик команд (потомок dtty);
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
        for needle in (b"[deltaInit] session=cmd.elf",
                       b"[cmd] starting",
                       b"[cmd] deltaos_comand_line_interpretator.elf started pid="):
            check(needle in boot,
                  f"boot chain marker missing {needle!r}: {boot[-3000:]!r}")
        order = [
            boot.find(b"[deltaInit] session=cmd.elf"),
            boot.find(b"[cmd] starting"),
            boot.find(b"[cmd] deltaos_comand_line_interpretator.elf started pid="),
        ]
        check(order == sorted(order) and all(x >= 0 for x in order),
              f"boot chain order incorrect: {order!r}")
        for needle in (b"[deltaInit] OpenRC service started: meteoritd",
                       b"METEORITD READY",
                       b"[deltaInit] session=cmd.elf",
                       b"[cmd] starting",
                       b"[cmd] deltaos_comand_line_interpretator.elf started pid="):
            check(needle in boot,
                  f"graphics chain marker missing {needle!r}: {boot[-3000:]!r}")
        chain = [
            boot.find(b"[deltaInit] OpenRC service started: meteoritd"),
            boot.find(b"METEORITD READY"),
            boot.find(b"[deltaInit] session=cmd.elf"),
            boot.find(b"[cmd] starting"),
            boot.find(b"[cmd] deltaos_comand_line_interpretator.elf started pid="),
        ]
        check(chain == sorted(chain) and all(x >= 0 for x in chain),
              f"graphics chain order incorrect: {chain!r}")
        check(b"OpenRC service started: compositor" not in boot,
              f"legacy compositor should not autostart: {boot[-3000:]!r}")
        check(b"rc-status stopped: compositor" in boot and
              b"rc-status started: meteoritd" in boot,
              f"rc-status for graphics services unexpected: {boot[-3000:]!r}")

        out = guest.type_command("cat /etc/dtty.conf")
        check(b"width=960" in out and b"height=624" in out and
              b"title=DeltaOS Terminal" in out,
              f"/etc/dtty.conf missing or unexpected: {out!r}")
        out = guest.type_command("cat /etc/wm.css")
        check(b"--desktop-bg" in out and b"--title-active-bg" in out and
              b"--taskbar-bg" in out,
              f"/etc/wm.css missing or unexpected: {out!r}")

        pix = guest.screenshot()
        w = T.SCREEN_W
        bg = pix[0:3]
        def px(x, y):
            o = (y * w + x) * 3
            return pix[o:o + 3]
        # Win98 decorations: content 960x624 at (160,200), border 4px and
        # titlebar 32px => outer rect (156,166)-(1123,827).
        check(px(155, 400) == bg and px(156, 400) != bg and
              px(1123, 400) != bg and px(1124, 400) == bg and
              px(600, 165) == bg and px(600, 166) != bg and
              px(600, 827) != bg and px(600, 828) == bg,
              "WM window with Win98 border/titlebar is not at expected rect")
        title_navy = title_gray = glyph_dark = 0
        for y in range(183, 198):
            for x in range(1098, 1118):
                r, g, b = px(x, y)
                if b > 100 and r < 40 and g < 40:
                    title_navy += 1
                if abs(r - 192) < 20 and abs(g - 192) < 20 and abs(b - 192) < 20:
                    title_gray += 1
                if r < 40 and g < 40 and b < 40:
                    glyph_dark += 1
        check(title_gray > 40 and glyph_dark > 5,
              f"Win98 title-bar buttons missing: gray={title_gray} dark={glyph_dark}")
        taskbar_gray = taskbar_navy = taskbar_text = 0
        for y in range(996, 1024):
            for x in range(0, w):
                r, g, b = px(x, y)
                if abs(r - 192) < 20 and abs(g - 192) < 20 and abs(b - 192) < 20:
                    taskbar_gray += 1
                if b > 100 and r < 40 and g < 40:
                    taskbar_navy += 1
                if x > 1050 and r < 60 and g < 60 and b < 60:
                    taskbar_text += 1
        check(taskbar_gray > 10000 and taskbar_navy > 500 and taskbar_text > 30,
              f"Win98 taskbar/system summary missing: gray={taskbar_gray} "
              f"navy={taskbar_navy} text={taskbar_text}")
        cursor_px = yellow_cursor = 0
        for y in range(480, 545):
            for x in range(610, 675):
                r, g, b = px(x, y)
                if r > 230 and g > 230 and b > 230:
                    cursor_px += 1
                if r > 240 and 190 < g < 230 and b < 90:
                    yellow_cursor += 1
        for y in range(200, 824):
            for x in range(160, 1120):
                r, g, b = px(x, y)
                if r > 240 and 190 < g < 230 and b < 90:
                    yellow_cursor += 1
        check(cursor_px > 20, f"WM cursor not visible at pointer: {cursor_px}")
        check(yellow_cursor == 0, f"legacy shell cursor still drawn: {yellow_cursor}")

        dmesg = guest.type_command("dmesg")
        for needle in (b"[prog] pid=1 start /system/bin/deltainit.elf",
                       b"start /system/bin/meteorit/meteorit-wm.elf",
                       b"start /system/bin/cmd.elf",
                       b"start /system/bin/deltaos_comand_line_interpretator.elf"):
            check(needle in dmesg,
                  f"program start marker missing {needle!r}: {dmesg[-3000:]!r}")
        prog_order = [
            dmesg.find(b"start /system/bin/deltainit.elf"),
            dmesg.find(b"start /system/bin/meteorit/meteorit-wm.elf"),
            dmesg.find(b"start /system/bin/cmd.elf"),
            dmesg.find(b"start /system/bin/deltaos_comand_line_interpretator.elf"),
        ]
        check(prog_order == sorted(prog_order) and all(x >= 0 for x in prog_order),
              f"program start order incorrect: {prog_order!r}")
        check(b"start /system/services/compositor" not in dmesg,
              f"legacy compositor should not autostart: {dmesg[-3000:]!r}")

        out = guest.type_command("ls /system/bin")
        check(b"cmd.elf" in out and b"deltaos_comand_line_interpretator.elf" in out,
              f"/system/bin lacks cmd/shell: {out!r}")
        out = guest.type_command("ls /etc/services")
        check(b"cmd.link" in out and b"deltaos_comand_line_interpretator.link" in out,
              f"/etc/services lacks cmd/shell links: {out!r}")
        out = guest.type_command("cat /etc/services/cmd.link")
        check(b"exec=/system/bin/cmd.elf" in out and b"session=1" in out,
              f"cmd.link content unexpected: {out!r}")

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
        print("PASS: deltaInit -> meteoritd/WM -> dtty -> shell, centered "
              "window and command handler", flush=True)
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
