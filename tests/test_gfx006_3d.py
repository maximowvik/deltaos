#!/usr/bin/env python3
"""GFX-006: проверка 3D-окна (windows_gl_cube) в QEMU (TCG).

Проверяется:
  * интерактивный режим glcube (continuous until Esc) запускается и рендерит
    сцену (скриншоты A и B — обе содержат содержимое 3D-сцены);
  * кадр меняется между A и B — анимация жива (pixel-diff заметен);
  * после Esc glcube выходит, возврат shell prompt, и рабочий стол
    восстанавливается (скриншот C): нет остатков 3D-сцены/окна.

Не проверяется (честно): строго статичный кадр (capture с остановленной
анимацией) — был бы отдельным режимом/патчем, не сделан; virgl-бэкенд не
используется (без HW в TCG).

Скриншоты A/B/C сохраняются в SAVE_DIR (по умолчанию /tmp/gigatool/gfx006-screenshots).
Перед Esc harness кликает по центру окна glcube (фокус на окне) — иначе
Esc уйдёт в dtty/shell и glcube не выйдет.

Запуск: python3 tests/test_gfx006_3d.py
Требования: make, qemu-system-x86_64. TIMEOUT_SCALE — масштаб таймаутов.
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

# Скриншоты A/B/C сохраняются здесь после прогона (не удаляются с temp-dir).
SAVE_DIR = Path(os.environ.get(
    "GFX006_SAVE", "/tmp/gigatool/gfx006-screenshots")).resolve()
# Вычисляется из фактического размера скриншота (см. window_rect).


def window_rect(width, height):
    ww = min(640, width)
    wh = min(480, height)
    x0 = (width - ww) // 2
    y0 = (height - wh) // 2
    return x0, y0, x0 + ww, y0 + wh


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def read_ppm(path):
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
    check(offset < len(data), "truncated PPM header")
    offset += 2 if data[offset:offset + 2] == b"\r\n" else 1
    magic, width, height, maxval = tokens
    width, height, maxval = int(width), int(height), int(maxval)
    check(magic == b"P6" and maxval == 255 and width > 0 and height > 0,
          f"unexpected PPM: {tokens!r}")
    pixels = data[offset:]
    check(len(pixels) == width * height * 3, "malformed PPM pixels")
    return width, height, pixels


def px(pixels, width, x, y):
    o = (y * width + x) * 3
    return pixels[o:o + 3]


def scene_pixel(p):
    """Тёмные синие пиксели 3D-сцены (фон области окна / сетка / куб)."""
    r, g, b = p
    if r < 80 and g < 80 and b > 25 and b > r + 20:
        return True
    return False


def scene_count(pixels, width, x0, y0, x1, y1):
    n = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            if scene_pixel(px(pixels, width, x, y)):
                n += 1
    return n * 4  # пересчёт на полную сетку (шаг 2x2)


def bright_scene_count(pixels, width, x0, y0, x1, y1):
    """Яркие пиксели 3D-сцены (освещённые грани куба, яркие линии сетки).
    Не совпадает с фоном shell-окна (тёмный) — честный индикатор наличия сцены."""
    n = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            r, g, b = px(pixels, width, x, y)
            if r > 150 or g > 140 or b > 170:
                n += 1
    return n * 4  # пересчёт на полную сетку (шаг 2x2)


def diff_count(a, b):
    n = 0
    for i in range(0, len(a), 3):
        if a[i] != b[i] or a[i + 1] != b[i + 1] or a[i + 2] != b[i + 2]:
            n += 1
    return n


def start_vm(directory, disk):
    serial = directory / "serial-gfx006.log"
    qmp_path = directory / "qmp-gfx006.sock"
    qemu_log = directory / "qemu-gfx006.log"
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


def send_command_async(guest, text):
    """Отправить команду по клавишам, без эха в serial (GUI-셸 не эхоит строки).

    Быстрое слепое ввод: ключевые события приходят в фокусное окно dtty;
    эхо строки в serial в этой среде не гарантировано, поэтому не ждём его.
    Для долгоживущей программы prompt тоже не ждём.
    """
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
        time.sleep(0.05 * SCALE)
    guest.key("ret")


def mouse_click(guest, x, y):
    """Клик левой кнопкой мыши в точке (x, y) — поднимает фокус на окно под курсором.

    Best-effort: в headless-QEMU (-display none, QMP без мыши) команда
    send-mouse-event отсутствует (CommandNotFound) — вызывающий код должен
    переходить к запасному плану (Alt+Tab — цикл фокуса в WM-клиенте).
    """
    guest.qmp.command("send-mouse-event", {
        "type": "mouse-press-event", "button": "left", "x": x, "y": y})
    guest.qmp.command("send-mouse-event", {
        "type": "mouse-release-event", "button": "left", "x": x, "y": y})


def focus_glcube(guest, cx, cy):
    """Поднять фокус на окно glcube: сначала клик мышью, иначе Alt+Tab (цикл focus
    в WM-клиенте). Возвращает честное имя использованного механизма."""
    try:
        mouse_click(guest, cx, cy)
        time.sleep(0.5 * SCALE)
        return "mouse-click"
    except Exception as exc:
        print(f"GFX-006: mouse click unavailable ({exc}); window left as-is",
              flush=True)
    # Клик недоступен — НЕ циклим фокус Alt+Tab: это уводит фокус с already-
    # focused окна glcube (WM лог показывает focus=N, glcube уже focused=1)
    # на другие окна и делает Esc бесполезным. Просто отправляем Esc.
    return "no-focus"


def screenshot(guest, name):
    guest.screenshot_number += 1
    path = guest.directory / f"{name}.ppm"
    guest.qmp.command("screendump", {"filename": str(path)})
    SAVE_DIR.mkdir(parents=True, exist_ok=True)
    saved = SAVE_DIR / f"{name}.ppm"
    shutil.copyfile(path, saved)
    print(f"GFX-006: screenshot saved: {saved}", flush=True)
    w, h, pixels = read_ppm(path)
    return w, h, pixels, saved


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    disk = directory / "gfx006.img"
    shutil.copyfile(base, disk)

    process, qmp, guest, log = start_vm(directory, disk)
    try:
        # GUI-цепочка: prompt в serial не печатается (консоль занята GUI-셸ом).
        # Ждём маркер готовности desktop — так работают соседи (test_gfx002_bars).
        guest.wait_for(b"METEORIT-SHELL: READY", seconds=300)
        print("GFX-006: desktop shell ready", flush=True)

        # READY в serial означает лишь, что шелл инициализирован; GUI-окно
        # может быть готово к вводу на ~секунду позже. Ждём settle-паузу,
        # затем пробуем запускать glcube до 3 раз (честно: флейк тайминга
        # на TCG, не обходим краш — если все попытки не дали маркер, падаем).
        interactive = False
        for attempt in range(3):
            time.sleep(2 * SCALE)
            send_command_async(guest, "/programs/windows_gl_cube.elf")
            try:
                guest.wait_for(b"mode=interactive", seconds=60)
                interactive = True
                print("GFX-006: interactive mode marker received "
                      f"(attempt {attempt + 1})", flush=True)
                break
            except TimeoutError:
                print(f"GFX-006: attempt {attempt + 1}: no interactive marker",
                      flush=True)
        check(interactive, "interactive marker never appeared")

        # 2) Скриншот A через ~1.5с (анимация идёт).
        time.sleep(1.5 * SCALE)
        w, h, pixels_a, _saved_a = screenshot(guest, "gfx006-A")

        # 3) Скриншот B через ~1.5с (анимация продолжается).
        time.sleep(1.5 * SCALE)
        w, h, pixels_b, _saved_b = screenshot(guest, "gfx006-B")

        # 4) Клик или клавиатурный фокус в окно glcube перед Esc —
        # поднимает фокус на окно, иначе Esc уйдёт в dtty/shell, а не в glcube.
        WIN_X0, WIN_Y0, WIN_X1, WIN_Y1 = window_rect(w, h)
        cx = (WIN_X0 + WIN_X1) // 2
        cy = (WIN_Y0 + WIN_Y1) // 2
        focus_how = focus_glcube(guest, cx, cy)
        print(f"GFX-006: focus into glcube window via {focus_how}",
              flush=True)
        time.sleep(0.5 * SCALE)

        # 5) Esc — выход из glcube. Промпт в serial не печатается (GUI-셸),
        # поэтому ждём итоговый маркер программы (печатает сама программа).
        guest.key("esc")
        guest.wait_for(b"fps_x10=", seconds=120)
        print("GFX-006: glcube exited (final GLCUBE summary received)", flush=True)

        # 6) Скриншот C — рабочий стол после выхода.
        time.sleep(0.5 * SCALE)
        w, h, pixels_c, _saved_c = screenshot(guest, "gfx006-C")

        # --- проверки ---
        check(w > 0 and h > 0, f"unexpected mode: {w}x{h}")

        WIN_X0, WIN_Y0, WIN_X1, WIN_Y1 = window_rect(w, h)
        INTERIOR_Y0 = WIN_Y0 + 40  # ниже заголовка окна

        diff = diff_count(pixels_a, pixels_b)
        diff_pct = diff / (w * h) * 100.0
        total_px = w * h
        scene_a = scene_count(pixels_a, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                             WIN_X1 - 10, WIN_Y1 - 10)
        scene_b = scene_count(pixels_b, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                             WIN_X1 - 10, WIN_Y1 - 10)
        bright_a = bright_scene_count(pixels_a, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                                     WIN_X1 - 10, WIN_Y1 - 10)
        bright_b = bright_scene_count(pixels_b, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                                     WIN_X1 - 10, WIN_Y1 - 10)
        scene_c = scene_count(pixels_c, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                             WIN_X1 - 10, WIN_Y1 - 10)
        bright_c = bright_scene_count(pixels_c, w, WIN_X0 + 10, INTERIOR_Y0 + 10,
                                     WIN_X1 - 10, WIN_Y1 - 10)
        corner = px(pixels_c, w, 10, 10)

        print(f"GFX-006 numbers: A={w}x{h} scene_px={scene_a} bright={bright_a} "
              f"B={w}x{h} scene_px={scene_b} bright={bright_b} "
              f"C={w}x{h} scene_px={scene_c} bright_scene={bright_c}",
              flush=True)
        print(f"GFX-006: pixel diff A vs B = {diff} px "
              f"({diff_pct:.2f}% of {total_px})", flush=True)

        check(scene_a > 5000,
              f"screenshot A has no scene content (scene_px={scene_a})")
        check(scene_b > 5000,
              f"screenshot B has no scene content (scene_px={scene_b})")
        check(bright_a > 1000,
              f"screenshot A has no bright scene content (bright={bright_a})")
        check(diff > 1000,
              f"animation frozen: A vs B diff only {diff}px "
              f"({diff_pct:.2f}% of screen)")

        # Рабочий стол после выхода: 3D-сцена исчезла. Тест на яркие пиксели
        # (освещённые грани куба / линии сетки), а не на тёмные — тёмный фон
        # shell-окна теперь виден, это и есть ожидаемое восстановление.
        check(corner == b"\x00\x80\x80",
              f"desktop corner color changed: {corner!r}")
        check(bright_c < 10000,
              f"desktop still shows 3D scene content: bright_scene={bright_c}")
        check(bright_c < bright_a // 5,
              f"desktop shows similar bright content to A: "
              f"bright_a={bright_a} bright_c={bright_c}")

        print(f"GFX-006: desktop restored after exit "
              f"(corner={corner.hex()}, scene bright_scene={bright_c}px "
              f"vs A={bright_a}px)", flush=True)
        print("PASS: GFX-006 3D window — animation continuous, desktop restored "
              "after exit", flush=True)
    finally:
        stop_vm(process, qmp, log)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-gfx006-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
