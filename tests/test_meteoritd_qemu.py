#!/usr/bin/env python3
"""QEMU-тест загрузки Meteorit/WM (meteoritd) и окна командной строки.

Проверяется:
  * meteoritd установлен в /system/services/meteoritd, сервис meteoritd.link
    имеет уровень graphics и автоматически стартует вместе с deltaInit;
  * демон берёт DRM-lease, делает page flip и публикует pid;
  * в центре экрана открывается окно dtty с заголовком/кнопками управления,
    внутри работает deltaos_comand_line_interpretator.elf;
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
ACCEL = os.environ.get("METEORIT_QEMU_ACCEL", "tcg").strip().lower()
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
    if ACCEL == "kvm":
        command = [QEMU, "-enable-kvm", "-machine", "pc,accel=kvm",
                   "-cpu", "host"]
    else:
        command = [QEMU, "-machine", "pc,accel=tcg"]
    command += ["-m", "256", "-vga", "std",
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
               "-": ("minus", False), "_": ("minus", True)}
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


def send_key_burst(qmp, text, release=True):
    """Инъекция строки одним QMP-пакетом (проверка всплеска ввода)."""
    special = {" ": "spc", "/": "slash", ".": "dot", "-": "minus",
               "\n": "ret"}
    events = []
    for ch in text:
        qcode = special.get(ch, ch.lower() if ch.isalpha() else ch)
        events.append({"type": "key", "data": {
            "down": True, "key": {"type": "qcode", "data": qcode}}})
        if release:
            events.append({"type": "key", "data": {
                "down": False, "key": {"type": "qcode", "data": qcode}}})
    qmp.command("input-send-event", {"events": events})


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
        for needle in (b"[deltaInit] OpenRC service started: meteoritd",
                       b"METEORITD READY lease=",
                       b"rc-status started: meteoritd",
                       b"[cmd] deltaos_comand_line_interpretator.elf started pid=",
                       b"METEORIT_PERF op=page_flip",
                       b"QEMU-VGA 2D: fill=1 copy=1 blit=1 cursor=sw vblank=sw",
                       b"DRM-KMS: planes primary=1 cursor=0 overlay=0 accel2d=1 vblank=sw",
                       b"METEORITD VBLANK: ok"):
            check(needle in boot,
                  f"meteoritd autostart marker missing {needle!r}: {boot[-3000:]!r}")
        check(b"OpenRC service started: compositor" not in boot,
              f"legacy compositor should not autostart: {boot[-3000:]!r}")
        check(b"METEORITD CURSOR: plane=1 hw=0" not in boot,
              f"software cursor plane must not be advertised: {boot[-3000:]!r}")
        check(b"METEORITD CURSOR: plane=0 fallback" not in boot,
              f"cursor plane unexpectedly fell back to software: {boot[-3000:]!r}")
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in boot, f"kernel failure marker {bad!r}: {boot[-2500:]!r}")

        out = guest.type_command("ls /system/services/meteoritd")
        check(b"meteoritd.elf" in out, f"/system/services/meteoritd missing elf: {out!r}")
        out = guest.type_command("cat /system/services/meteoritd/pid")
        check(out.strip().isdigit(), f"meteoritd pid file invalid: {out!r}")
        out = guest.type_command("ls /etc/services")
        check(b"meteoritd.link" in out.lower(),
              f"meteoritd.link missing: {out!r}")
        out = guest.type_command("cat /etc/services/meteoritd.link")
        check(b"level=graphics" in out,
              f"meteoritd.link should be level=graphics: {out!r}")
        if ACCEL == "kvm":
            # В KVM длинный `cat /etc/wm.css` (>1024 байт) обрывается в
            # serial и на образе до 9.6.4; проверяем файл через ls.
            out = guest.type_command("ls /etc")
            check(b"wm.css" in out, f"/etc/wm.css missing in ls: {out!r}")
        else:
            out = guest.type_command("cat /etc/wm.css")
            check(b"--desktop-bg" in out and b"--titlebar-h" in out,
                  f"/etc/wm.css missing or unexpected: {out!r}")

        width, height, pixels = screenshot(guest, "meteoritd-window")
        check((width, height) == (1280, 1024),
              f"unexpected mode: {width}x{height}")
        bg = pixels[0:3]
        def px(x, y):
            o = (y * width + x) * 3
            return pixels[o:o + 3]
        check(bg == b"\x00\x80\x80",
              f"Win98 desktop background is not teal: {bg!r}")
        check(px(155, 400) == bg and px(156, 400) != bg and
              px(1123, 400) != bg and px(1124, 400) == bg and
              px(600, 165) == bg and px(600, 166) != bg and
              px(600, 827) != bg and px(600, 828) == bg,
              "centered decorated command-line window missing on screen")
        check(px(600, 190) == b"\x00\x00\x80",
              f"Win98 active titlebar not navy: {px(600,190)!r}")
        gray = navy = teal = 0
        for y in range(0, height, 2):
            for x in range(0, width, 2):
                r, g, b = px(x, y)
                if abs(r - 192) < 20 and abs(g - 192) < 20 and abs(b - 192) < 20:
                    gray += 1
                if r < 30 and g < 30 and b > 100:
                    navy += 1
                if r < 20 and abs(g - 128) < 20 and abs(b - 128) < 20:
                    teal += 1
        check(gray > 1000 and navy > 100 and teal > 1000,
              f"Win98 chrome colors missing: gray={gray} navy={navy} teal={teal}")

        out = guest.type_command("/programs/fastfetch.elf")
        check(b"Resolution: 1280x1024" in out,
              f"DRM mode was not preserved after boot: {out[-1200:]!r}")

        # 9.1.4: perf-гейт. Запрашиваем компактную сводку drmperf (COM1),
        # проверяем наличие всех стадий 9.1.1 и верхние границы времени
        # кадра/RPC с запасом для QEMU TCG.
        serial_path = directory / "serial-meteoritd.log"
        perf_start = len(serial_path.read_bytes())
        out = guest.type_command("drmperf")
        check(b"DRMPERF" in out, f"drmperf command failed: {out!r}")
        perf_deadline = time.monotonic() + 15.0 * SCALE
        perf = b""
        while time.monotonic() < perf_deadline:
            perf = serial_path.read_bytes()[perf_start:]
            if b"METEORIT_PERF op=report ticks=" in perf:
                break
            time.sleep(0.05)
        check(b"METEORIT_PERF op=report ticks=" in perf,
              f"drmperf report timeout: {perf[-1200:]!r}")
        for stage in (
                "client_draw_us", "client_present_call_us", "ipc_queue_wait_us",
                "server_commit_handle_us", "apply_pending_us", "compose_us",
                "clear_us", "draw_surfaces_us", "cursor_us", "copy_back_us",
                "flip_rpc_us", "vblank_wait_us", "fence_wait_us",
                "input_to_present_us"):
            check(f"op={stage} count=".encode() in perf,
                  f"perf stage {stage} missing in drmperf report: {perf[-2000:]!r}")
        m = re.search(rb"METEORIT_PERF op=summary frames=(\d+) fps_x100=(\d+) "
                      rb"frame_us_avg=(\d+)", perf)
        check(m is not None and int(m.group(1)) > 0,
              f"perf summary missing: {perf[-1200:]!r}")
        frame_avg = int(m.group(3))
        check(0 < frame_avg < 5_000_000,
              f"frame_us_avg outside TCG gate: {frame_avg} us")
        for stage, limit in (("client_present_call_us", 5_000_000),
                             ("compose_us", 5_000_000)):
            sm = re.search(b"METEORIT_PERF op=" + stage.encode() +
                           rb" count=(\d+) .*?avg_us=(\d+)", perf)
            if sm and int(sm.group(1)) > 0:
                check(int(sm.group(2)) < limit,
                      f"{stage} avg_us {sm.group(2).decode()} exceeds gate {limit}")

        # 9.6.1: прокрутка shell. 3x help даёт вывод с прокруткой консоли,
        # PageUp/PageDown — прокрутку истории (sb_view). Отдельный счётчик
        # scroll_us подтверждает, что damage ограничен строками, а не
        # полным экраном 1280x1024x32.
        for _ in range(3):
            out = guest.type_command("help")
            check(b"help" in out.lower(), f"help output missing: {out[:200]!r}")
        for _ in range(2):
            guest.key("pgup")
            time.sleep(0.25 * SCALE)
        for _ in range(2):
            guest.key("pgdn")
            time.sleep(0.25 * SCALE)
        perf_start2 = len(serial_path.read_bytes())
        out = guest.type_command("drmperf")
        check(b"DRMPERF" in out, f"second drmperf failed: {out!r}")
        perf_deadline = time.monotonic() + 15.0 * SCALE
        perf2 = b""
        while time.monotonic() < perf_deadline:
            perf2 = serial_path.read_bytes()[perf_start2:]
            if b"METEORIT_PERF op=report ticks=" in perf2:
                break
            time.sleep(0.05)
        check(b"METEORIT_PERF op=report ticks=" in perf2,
              f"second drmperf report timeout: {perf2[-1200:]!r}")
        sm = re.search(rb"METEORIT_PERF op=scroll_us count=(\d+) "
                       rb"total_us=(\d+) avg_us=(\d+) p95_us=(\d+) "
                       rb"min_us=(\d+) max_us=(\d+) bytes=(\d+)", perf2)
        check(sm is not None and int(sm.group(1)) > 0,
              f"scroll_us counter missing after shell scroll: {perf2[-2000:]!r}")
        scroll_count = int(sm.group(1))
        scroll_bytes = int(sm.group(7))
        scroll_avg = int(sm.group(3))
        full_screen_bytes = 1280 * 1024 * 4
        check(scroll_bytes < scroll_count * full_screen_bytes,
              f"scroll damage is not row-limited: bytes={scroll_bytes} "
              f"count={scroll_count}")
        width, height, pixels = screenshot(guest, "meteoritd-scroll")
        check((width, height) == (1280, 1024),
              f"scroll screenshot size unexpected: {width}x{height}")
        counts = {}
        for y in range(215, 790, 4):
            for x in range(170, 1110, 4):
                o = (y * width + x) * 3
                key = (pixels[o] >> 4, pixels[o + 1] >> 4,
                       pixels[o + 2] >> 4)
                counts[key] = counts.get(key, 0) + 1
        total = sum(counts.values())
        dominant = max(counts.values()) if counts else 0
        check(total - dominant > 200,
              f"scroll screen content looks blank after scrolling: "
              f"non_bg={total - dominant}")

        # 9.6.4: задержка input→present. В TCG допускаем минимально
        # возможную величину (проверяем, что замер реальный и ограничен);
        # в KVM/на железе цель — не более одного кадра 60 Гц (16.7 мс).
        im = re.search(rb"METEORIT_PERF op=input_to_present_us count=(\d+) "
                       rb"total_us=\d+ avg_us=(\d+) p95_us=(\d+)", perf2)
        check(im is not None and int(im.group(1)) > 0,
              f"input_to_present_us missing: {perf2[-2000:]!r}")
        input_count = int(im.group(1))
        input_avg = int(im.group(2))
        input_p95 = int(im.group(3))
        if ACCEL == "kvm":
            check(input_p95 <= 16700,
                  f"KVM input_to_present p95 {input_p95} us exceeds 16.7 ms")
        else:
            check(input_p95 < 5_000_000,
                  f"TCG input_to_present p95 {input_p95} us exceeds gate")

        # 9.6.4: всплеск ввода одним QMP-пакетом — команда должна дойти
        # целиком, без потери и удвоения символов.
        burst_text = "ls /etc/services"
        burst_start = len(serial_path.read_bytes())
        # Только make-коды: QEMU PS/2-очередь 16 байт; down+up на 16
        # символов дал бы 32 байта и потерялся бы в эмуляторе QEMU, а не
        # в гостевом конвейере. Ядро само синтезирует release.
        send_key_burst(guest.qmp, burst_text, release=False)
        time.sleep(0.05 * SCALE)
        send_key_burst(guest.qmp, "\n", release=False)
        guest.wait_for(rb"meteoritd\.link", seconds=60)
        guest.wait_for(re.escape(PROMPT), seconds=60)
        burst = serial_path.read_bytes()[burst_start:]
        check(burst.count(burst_text.encode()) == 1,
              f"input burst echo lost/duplicated: "
              f"{burst[:1200]!r}")
        check(b"meteoritd.link" in burst,
              f"input burst command output missing: {burst[:1200]!r}")

        # 9.6.3: COMMIT без ответа — p95 обработки commit на сервере < 1 мс
        # на TCG, обратное копирование отсутствует.
        cm = re.search(rb"METEORIT_PERF op=server_commit_handle_us count=(\d+) "
                       rb"total_us=\d+ avg_us=\d+ p95_us=(\d+)", perf2)
        check(cm is not None and int(cm.group(1)) > 0,
              f"server_commit_handle_us missing: {perf2[-2000:]!r}")
        commit_p95 = int(cm.group(2))
        check(commit_p95 < 1000,
              f"server commit p95 {commit_p95} us exceeds 1 ms target")
        copy = re.search(rb"METEORIT_PERF op=copy_back_us count=(\d+)", perf2)
        check(copy is not None and int(copy.group(1)) == 0,
              f"copy_back_us expected 0: {copy.group(0) if copy else None!r}")

        # 9.6.3: windows_gl_cube 256x192 — рост FPS >= 2x от baseline
        # fps_x10=125 (порог 250 на TCG). Первый запуск после загрузки
        # включает холодную JIT-трансляцию QEMU TCG для DGL (20 кадров
        # дают ~70); короткий прогрев переводит код в установившийся режим
        # (~300), поэтому измеряем сразу после него.
        warm = guest.type_command(
            "/programs/windows_gl_cube.elf --frames 5 --size 256x192")
        check(b"GLCUBE: frame=256x192 frames=5" in warm,
              f"glcube warmup output missing: {warm[-600:]!r}")
        raw = guest.type_command(
            "/programs/windows_gl_cube.elf --frames 20 --size 256x192")
        gm = re.search(rb"GLCUBE: frame=256x192 frames=20 triangles=\d+ "
                       rb"fps_x10=(\d+)", raw)
        check(gm is not None,
              f"glcube 256x192 output missing: {raw[-600:]!r}")
        glcube_fps = int(gm.group(1))
        check(glcube_fps >= 250,
              f"glcube fps_x10={glcube_fps} below 2x baseline 125")

        serial = serial_path.read_bytes()
        for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD"):
            check(bad not in serial,
                  f"kernel failure marker {bad!r}: {serial[-2500:]!r}")
        success = True
        print("PASS: meteoritd autostart/WM, centered dtty window, "
              "deltaos_comand_line_interpretator.elf handler, DRM page flips, cursor plane and perf gate "
              f"(accel={ACCEL}, frame_us_avg={frame_avg}, "
              f"scroll_us count={scroll_count} avg={scroll_avg} "
              f"bytes={scroll_bytes}, input count={input_count} "
              f"avg={input_avg} p95={input_p95}, "
              f"commit_p95={commit_p95}, glcube_fps_x10={glcube_fps})",
              flush=True)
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
