#!/usr/bin/env python3
"""GFX-004 — диагностика framebuffer patterns (статичное изображение).

Загружает distr/deltaos.iso в QEMU с принудительно включённым gfx_test
(временное изменение: kernel/kernel.c вызывает boot_gfx_test_static
прямо при boot), ждёт маркера "[video] gfx_test: drawing static image",
делает screenshot через QMP и анализирует пиксели:

  mode 0 fill        — вся поверхность одного цвета
  mode 1 vbars       — вертикальные полосы (16 штук, полная высота)
  mode 2 hbars       — горизонтальные полосы (16 штук, полная ширина)
  mode 3 checkerboard — шахматная сетка (32px, белый/чёрный)
  mode 4 border      — чёрный фон + рамка по периметру (16px белым)
  mode 5 rgb         — чёрный фон + сетка 4x2 известных цветов
  mode 6 composite   — чёрный фон + vbars (лево-верх) + hbars (право-верх)
                        + checkerboard (лево-низ) + rgb (право-низ) + border

Запуск: python3 tests/test_gfx004_diag.py --mode 6 [--iso path]
Требуется: qemu-system-x86_64.
"""

import argparse
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
SCREEN_W = 1280
SCREEN_H = 1024


def deadline(seconds):
    return time.monotonic() + seconds


def check(condition, message):
    if not condition:
        raise AssertionError(message)


class QMP:
    def __init__(self, path, process):
        until = deadline(30)
        while True:
            if process.poll() is not None:
                raise RuntimeError(f"QEMU exited early ({process.returncode})")
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.connect(str(path))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                self.sock.close()
                if time.monotonic() >= until:
                    raise TimeoutError("QMP socket did not appear")
                time.sleep(0.05)
        self.sock.settimeout(20)
        self.reader = self.sock.makefile("rb")
        greeting = json.loads(self.reader.readline())
        check("QMP" in greeting, f"bad QMP greeting: {greeting}")
        self.command("qmp_capabilities")

    def command(self, name, args=None):
        request = {"execute": name}
        if args is not None:
            request["arguments"] = args
        self.sock.sendall(json.dumps(request).encode() + b"\n")
        while True:
            line = self.reader.readline()
            if not line:
                raise RuntimeError("QMP disconnected")
            reply = json.loads(line)
            if "event" in reply:
                continue
            if "error" in reply:
                raise RuntimeError(f"QMP {name}: {reply['error']}")
            return reply["return"]

    def close(self):
        self.reader.close()
        self.sock.close()


def read_ppm(path):
    data = Path(path).read_bytes()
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
    check(magic == b"P6" and maxval == 255,
          f"expected P6 8-bit PPM, got {tokens!r}")
    check(width > 0 and height > 0, f"bad PPM dimensions: {tokens!r}")
    pixels = data[offset:]
    check(len(pixels) == width * height * 3, "truncated or malformed PPM pixels")
    return pixels, width, height


def pixel(pixels, width, height, x, y):
    off = (y * width + x) * 3
    return pixels[off], pixels[off + 1], pixels[off + 2]


def rgb_distance(a, b):
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))


def mean_distance(pixels, width, height, target):
    total = 0
    for y in range(height):
        for x in range(width):
            d = rgb_distance(pixel(pixels, width, height, x, y), target)
            total += d
    return total / (width * height)


def count_colors(pixels, width, height, tol=12, max_colors=64):
    colors = {}
    for y in range(height):
        for x in range(width):
            p = pixel(pixels, width, height, x, y)
            found = None
            for base in colors:
                if rgb_distance(p, base) <= tol:
                    found = base
                    break
            if found is None:
                if len(colors) >= max_colors:
                    return None, max_colors
                colors[p] = colors.get(p, 0) + 1
            else:
                colors[found] = colors.get(found, 0) + 1
    return len(colors), None


def quadrant_dominant(pixels, width, height, x0, x1, y0, y1):
    """Возвращает доминирующий цвет (по occurences) в области."""
    from collections import Counter
    cnt = Counter()
    for y in range(y0, y1):
        for x in range(x0, x1):
            p = pixel(pixels, width, height, x, y)
            # quantized by nearest 16 in each channel
            cnt[((p[0] >> 4) << 4, (p[1] >> 4) << 4, (p[2] >> 4) << 4)] += 1
    if not cnt:
        return None
    return cnt.most_common(1)[0][0]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default=str(ROOT / "distr" / "deltaos.iso"))
    parser.add_argument("--tag", default="gfx004")
    parser.add_argument("--mode", default="6",
                        help="expected mode: 0=fill 1=vbars 2=hbars 3=checkerboard 4=border 5=rgb 6=composite")
    parser.add_argument("--report", default=None)
    args = parser.parse_args()

    expected_mode = int(args.mode)

    iso = Path(args.iso)
    check(iso.exists(), f"ISO not found: {iso} (build it first)")

    with tempfile.TemporaryDirectory(prefix="gfx004-") as td:
        directory = Path(td)
        serial = directory / f"serial-{args.tag}.log"
        qmp_path = directory / f"qmp-{args.tag}.sock"
        qemu_log = directory / f"qemu-{args.tag}.log"
        command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
                   "-display", "none", "-monitor", "none", "-no-reboot", "-snapshot",
                   "-cdrom", str(iso), "-boot", "order=d",
                   "-serial", f"file:{serial}",
                   "-qmp", f"unix:{qmp_path},server=on,wait=off"]
        process = None
        try:
            with qemu_log.open("wb") as log:
                process = subprocess.Popen(command, cwd=str(ROOT), stdin=subprocess.DEVNULL,
                                           stdout=log, stderr=subprocess.STDOUT)
                qmp = QMP(qmp_path, process)
                print("Waiting for gfx_test static image marker...", flush=True)
                serial_bytes = b""
                until = deadline(120)
                while time.monotonic() < until:
                    if process.poll() is not None:
                        break
                    serial_bytes = serial.read_bytes() if serial.exists() else b""
                    if re.search(rb"\[video\] gfx_test: drawing static image", serial_bytes):
                        break
                    time.sleep(0.2)
                check(re.search(rb"\[video\] gfx_test: drawing static image", serial_bytes),
                      f"gfx_test marker not found in serial log")
                match = re.search(rb"gfx_test: drawing static image, mode=(\d+)", serial_bytes)
                check(match, "mode not found in marker")
                marker_mode = int(match.group(1))
                check(marker_mode == expected_mode,
                      f"marker mode {marker_mode} != expected {expected_mode}")
                # params log line
                params = re.search(rb"params framebuffer: base=0x([0-9a-fA-F]+) w=(\d+) h=(\d+) pitch=(\d+) bpp=(\d+) format=(\S+)", serial_bytes)
                print("Marker found, taking screenshot...", flush=True)
                path = directory / "screen.ppm"
                qmp.command("screendump", {"filename": str(path)})
                qmp.close()
        finally:
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)

        pixels, width, height = read_ppm(path)
        report_lines = [
            "# GFX-004 — диагностические framebuffer patterns",
            "",
            f"**ISO:** {iso}",
            f"**Разрешение:** {width}x{height}",
            "",
        ]

        # Params from serial
        if params:
            fb_base, fb_w, fb_h, fb_pitch, fb_bpp, fb_fmt = (
                params.group(1).decode(), params.group(2).decode(),
                params.group(3).decode(), params.group(4).decode(),
                params.group(5).decode(), params.group(6).decode())
            report_lines += [
                "## Параметры framebuffer (из serial-лога)",
                "",
                f"| base | width | height | pitch | bpp | format |",
                f"|---|---|---|---|---|---|",
                f"| 0x{fb_base} | {fb_w} | {fb_h} | {fb_pitch} | {fb_bpp} | {fb_fmt} |",
                "",
            ]

        # Pixel analysis
        report_lines += ["## Анализ пикселей", ""]

        if expected_mode == 0:
            # Fill: every pixel within tolerance of one color
            color = pixel(pixels, width, height, width // 2, height // 2)
            report_lines += [f"Центр: RGB {color}", ""]
            offs = []
            for y in range(0, height, max(1, height // 20)):
                for x in range(0, width, max(1, width // 20)):
                    p = pixel(pixels, width, height, x, y)
                    offs.append(rgb_distance(p, color))
            max_off = max(offs) if offs else 0
            mean_off = sum(offs) / len(offs) if offs else 0
            report_lines += [
                f"Макс. отклонение по сетке: {max_off}",
                f"Среднее отклонение: {mean_off:.1f}",
                "",
                "**PASS** — однородная заливка" if max_off <= 20 else "**FAIL** — разнообразие цветов",
            ]
        elif expected_mode == 1:
            # vbars: column-wise color diversity, full height
            # expected 16 vertical bars; count distinct colors in a middle row
            row = pixels[(height // 2) * width * 3:(height // 2 + 1) * width * 3]
            distinct = set()
            for x in range(0, width, 10):
                p = (row[x * 3], row[x * 3 + 1], row[x * 3 + 2])
                distinct.add(((p[0] >> 4) << 4, (p[1] >> 4) << 4, (p[2] >> 4) << 4))
            report_lines += [
                f"Число цветов в центральной строке (шаг 10px): {len(distinct)}",
                "",
                "**PASS** — полосы различимы" if len(distinct) >= 4 else "**FAIL** — полосы не различаются",
            ]
        elif expected_mode == 2:
            # hbars: row-wise color diversity, full width
            distinct = set()
            for y in range(0, height, max(1, height // 32)):
                p = pixel(pixels, width, height, width // 2, y)
                distinct.add(((p[0] >> 4) << 4, (p[1] >> 4) << 4, (p[2] >> 4) << 4))
            report_lines += [
                f"Число цветов в центральной колонке (шаг ~{height // 32}px): {len(distinct)}",
                "",
                "**PASS** — полосы различимы" if len(distinct) >= 4 else "**FAIL** — полосы не различаются",
            ]
        elif expected_mode == 3:
            # checkerboard: checkerboard-ish — measure block structure
            p00 = pixel(pixels, width, height, 20, 20)
            p1x = pixel(pixels, width, height, 20 + 32, 20)
            p_diag = pixel(pixels, width, height, 20 + 32 * 2, 20 + 32 * 2)
            p_adj = pixel(pixels, width, height, 20 + 32, 20 + 32)
            distinct_corner = {p00, p1x, p_diag, p_adj}
            # checkerboard: opposite corners of a cell differ; adjacent cell along diagonal is same-shade
            same_diag = rgb_distance(p00, p_diag) <= 32
            adj_differ = rgb_distance(p00, p_adj) > 16
            report_lines += [
                f"Цвет (20,20): {p00}",
                f"Цвет (20+32,20): {p1x}",
                f"Цвет (20+32,20+32): {p_adj}",
                f"Цвет (20+64,20+64): {p_diag}",
                f"Дуга по диагонали (одна и та же клетка): same={same_diag}",
                f"Соседняя клетка по диагонали отличается: {adj_differ}",
                "",
                "**PASS** — шахматная сетка" if same_diag and adj_differ else "**FAIL**",
            ]
        elif expected_mode == 4:
            # border: edges bright, center dark, frame consistent
            white_corner = pixel(pixels, width, height, 8, 8)
            black_center = pixel(pixels, width, height, width // 2, height // 2)
            center_dist = rgb_distance(black_center, (0, 0, 0))
            corner_brightness = sum(white_corner) / 3
            report_lines += [
                f"Угол (8,8): {white_corner}",
                f"Центр: {black_center}",
                f"Яркость угла: {corner_brightness:.0f} (белый/серый expected)",
                f"Яркость центра: {sum(black_center)/3:.0f} (чёрный expected)",
                "",
                "**PASS** — рамка по периметру + чёрный фон"
                if corner_brightness > 100 and sum(black_center) / 3 < 80 else "**FAIL**",
            ]
        elif expected_mode == 5:
            # rgb: known colors grid 4x2
            q_w = width // 4
            q_h = height // 2
            colors_seen = {}
            for j in range(2):
                for i in range(4):
                    cx = q_w * i + q_w // 2
                    cy = q_h * j + q_h // 2
                    p = pixel(pixels, width, height, cx, cy)
                    colors_seen[(i, j)] = p
            known_red = (192, 32, 32)
            known_green = (48, 158, 48)
            known_blue = (32, 32, 192)
            known_yellow = (192, 192, 32)
            known_cyan = (32, 192, 192)
            known_magenta = (192, 32, 192)
            known_white = (192, 192, 192)
            known_black = (0, 0, 0)
            report_lines += ["Кнопочки сетки 4x2 (i=колонка, j=строка):", ""]
            for (j, i), p in colors_seen.items():
                report_lines.append(f"- ({i},{j}): {p}")
            # Проверяем известные цвета: R-блок (в левом верхнем ueue) должен быть красный, G зелёный
            # Порядок в коде: [4]=red,[2]=green,[1]=blue,[15]=white,[0]=black,[14]=yellow,[3]=cyan,[5]=magenta
            r_match = rgb_distance(colors_seen[(0, 0)], known_red) <= 40
            g_match = rgb_distance(colors_seen[(1, 0)], known_green) <= 40
            b_match = rgb_distance(colors_seen[(2, 0)], known_blue) <= 40
            white_match = rgb_distance(colors_seen[(3, 0)], known_white) <= 40
            report_lines += [
                "",
                f"Красный (кол. 0): match={r_match}, Зелёный (кол. 1): match={g_match}",
                f"Синий (кол. 2): match={b_match}, Белый (кол. 3): match={white_match}",
                "",
                "**PASS** — известные цвета отображаются" if (r_match and g_match and b_match and white_match) else "**FAIL**",
            ]
        elif expected_mode == 6:
            # composite: black bg + vbars top-left + hbars top-right + checkerboard bottom-left + rgb bottom-right + border
            border_color = pixel(pixels, width, height, 8, 8)
            center_color = pixel(pixels, width, height, width // 2, height // 2)
            top_left = pixel(pixels, width, height, width // 4, height // 4)
            top_right = pixel(pixels, width, height, 3 * width // 4, height // 4)
            bottom_left = pixel(pixels, width, height, width // 4, 3 * height // 4)
            bottom_right = pixel(pixels, width, height, 3 * width // 4, 3 * height // 4)
            report_lines += [
                f"Рамка (угол): {border_color}",
                f"Центр: {center_color}",
                f"Верх-лево (vbars): {top_left}",
                f"Верх-право (hbars): {top_right}",
                f"Низ-лево (checkerboard): {bottom_left}",
                f"Низ-право (rgb): {bottom_right}",
                "",
                f"Яркость рамки: {sum(border_color)/3:.0f} (белый/яркий expected)",
                "",
            ]
            # composite has 4 quadrants of different kinds of content
            border_bright = sum(border_color) / 3 > 100
            quadrant_colors = {top_left, top_right, bottom_left, bottom_right}
            report_lines += [
                f"Разнообразие цветов квадрантов (distinct): {len(quadrant_colors)}",
                f"(слева-вверху/справа-вверху/слева-внизу/справа-внизу)",
                "",
                "**PASS** — composite (рамка + 4 квадранта + контраст)" if (border_bright and len(quadrant_colors) >= 2) else "**FAIL**",
            ]
        else:
            report_lines += [f"Неизвестный режим {expected_mode}"]

        report_lines += ["", "---", f"Статус: ожидан режим {expected_mode}; открыт кадр: {width}x{height}"]

        report_path = Path(args.report) if args.report else (ROOT / "distr" / "gfx004-diag-report.md")
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text("\n".join(report_lines) + "\n")
        print("\n".join(report_lines))


if __name__ == "__main__":
    main()
