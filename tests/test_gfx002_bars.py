#!/usr/bin/env python3
"""GFX-002 — диагностика горизонтальных артефактов (полос) на входе
DeltaOS в QEMU.

Проверяет, видны ли тёмные горизонтальные полосы в цифровом изображении
(screenshot PPM), а не только на фотографии с камеры. Загружает distr/deltaos.iso
в QEMU с -boot order=d, ждёт shell-приглашения, делает screenshot и анализирует
пиксели:

  * для каждой строки: доля тёмных пикселей (sum RGB < 150), число разных
    цветов и стандартное отклонение яркости;
  * строки с высокой долей тёмных пикселей и малой разнообразием
    цветов — кандидаты в полосы;
  * соседние такие строки считаются одной полосой.

Запуск: python3 tests/test_gfx002_bars.py [--iso path] [--tag NAME]
Требуется: make, nasm, x86_64 GCC/binutils, qemu-system-x86_64.

Результат фиксируется в консоль/сериал и в файл screenshot-analysis.md
в директории отчёта (TEMP dir).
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
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = b"deltaos> "
SCREEN_W = 1280
SCREEN_H = 1024


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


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
        self.sock.settimeout(20 * SCALE)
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


class Guest:
    def __init__(self, qmp, serial, process, directory):
        self.qmp, self.serial, self.process, self.directory = qmp, serial, process, directory
        self.pos = 0
        self.screenshot_number = 0

    def wait_for(self, pattern, seconds=20):
        until = deadline(seconds)
        data = b""
        while time.monotonic() < until:
            if self.process.poll() is not None:
                raise RuntimeError(f"QEMU exited ({self.process.returncode})")
            data = self.serial.read_bytes() if self.serial.exists() else b""
            if re.search(pattern, data[self.pos:]):
                self.pos = len(data)
                return
            time.sleep(0.05)
        tail = data[max(0, self.pos - 100):][-1000:]
        raise TimeoutError(f"serial wait for {pattern!r} timed out; tail={tail!r}")

    def screenshot(self):
        self.screenshot_number += 1
        path = self.directory / f"screen-{self.screenshot_number}.ppm"
        self.qmp.command("screendump", {"filename": str(path)})
        return path.read_bytes()


def read_ppm(path):
    data = Path(path).read_bytes()
    # P6 with arbitrary dimensions: the desktop may run at any resolution.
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


def analyze(pixels, width, height, threshold_dark_sum=150):
    """Анализирует пиксели PPM: на каждой строке вычисляет долю тёмных
    пикселей, среднюю яркость, число цветов, stdev яркости.

    Возвращает список строгих полос (тройки (y_start, y_end, dark_frac)
    для непрерывных строк, удовлетворяющих критерию, плюс список
    подозрительных строк: тёмная средняя строка с малой разнообразием).
    """
    rows = []
    for y in range(height):
        row = pixels[y * width * 3:(y + 1) * width * 3]
        dark = 0
        colors = set()
        brightness = []
        for i in range(0, len(row), 3):
            r, g, b = row[i], row[i + 1], row[i + 2]
            total = r + g + b
            brightness.append(total)
            colors.add((r, g, b))
            if total < threshold_dark_sum:
                dark += 1
        dark_frac = dark / (width)
        mean_b = sum(brightness) / len(brightness)
        variance = sum((v - mean_b) ** 2 for v in brightness) / len(brightness)
        stdev = variance ** 0.5
        rows.append({
            "y": y,
            "dark_frac": dark_frac,
            "mean": mean_b,
            "stdev": stdev,
            "colors": len(colors),
        })

    # Полосы: строки с высокой долей тёмных пикселей и низким stdev
    # (плоская тёмная полоса). Группируем соседние строки.
    bars = []
    run_start = None
    run_fracs = []
    for r in rows:
        if r["dark_frac"] > 0.8 and r["stdev"] < 90:
            if run_start is None:
                run_start = r["y"]
                run_fracs = []
            run_fracs.append(r["dark_frac"])
        else:
            if run_start is not None:
                bars.append((run_start, r["y"] - 1, sum(run_fracs) / len(run_fracs)))
                run_start = None
                run_fracs = []
    if run_start is not None:
        bars.append((run_start, height - 1, sum(run_fracs) / len(run_fracs)))

    # Подозрительные строки: очень низкая средняя яркость при малом stdev
    # (может быть тёмная полоса / тёмный блок)
    dark_rows = [r for r in rows if r["mean"] < 200 and r["stdev"] < 90]
    return rows, bars, dark_rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default=str(ROOT / "distr" / "deltaos.iso"))
    parser.add_argument("--tag", default="gfx002")
    parser.add_argument("--report", default=None)
    args = parser.parse_args()

    iso = Path(args.iso)
    check(iso.exists(), f"ISO not found: {iso} (build it with `make iso`)")

    with tempfile.TemporaryDirectory(prefix="gfx002-") as td:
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
                guest = Guest(qmp, serial, process, directory)
                print("Waiting for desktop shell readiness...", flush=True)
                guest.wait_for(rb"METEORIT-SHELL: READY", seconds=300)
                time.sleep(2.0 * SCALE)
                print("Desktop ready, taking screenshot...", flush=True)
                shot1 = guest.screenshot()
                # Второй скриншот через ~2 с — проверка нестабильности (ключевой
                # тест GFX-002: мерцают ли полосы между кадрами).
                time.sleep(2.0 * SCALE)
                shot2 = guest.screenshot()
                pixels1, SCREEN_W, SCREEN_H = read_ppm(directory / "screen-1.ppm")
                pixels2, _w2, _h2 = read_ppm(directory / "screen-2.ppm")
                check(_w2 == SCREEN_W and _h2 == SCREEN_H,
                      f"PPM dims differ between frames: {_w2}x{_h2} vs {SCREEN_W}x{SCREEN_H}")
                qmp.close()
        finally:
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)

        rows1, bars1, dark_rows1 = analyze(pixels1, SCREEN_W, SCREEN_H)
        rows2, bars2, dark_rows2 = analyze(pixels2, SCREEN_W, SCREEN_H)

        differences = 0
        for off in range(0, len(pixels1), 3):
            if pixels1[off:off + 3] != pixels2[off:off + 3]:
                differences += 1

        report_path = Path(args.report) if args.report else (ROOT / "distr" / "gfx002-bars-report.md")
        report_path.parent.mkdir(parents=True, exist_ok=True)
        lines = [
            "# GFX-002 — горизонтальные артефакты: диагностика",
            "",
            f"**ISO:** {iso}",
            f"**Размер экрана:** {SCREEN_W}x{SCREEN_H}",
            "",
            "## Screenshot-дифференс (screen-1 vs screen-2)",
            "",
            f"Других пикселей между кадрами: **{differences}** из {SCREEN_W * SCREEN_H}",
            f"({100.0 * differences / (SCREEN_W * SCREEN_H):.3f}%)",
            "",
            "## Полосы в screen-1 (плоские тёмные строки)",
            "",
        ]
        if bars1:
            lines.append("| y_start | y_end | темность |")
            lines.append("|---|---|---|")
            for y0, y1, frac in bars1:
                lines.append(f"| {y0} | {y1} | {frac:.1%} |")
        else:
            lines.append("Тёмных полос с плоской малой яркостью **не обнаружено**.")
        lines += [
            "",
            "## Полосы в screen-2 (плоские тёмные строки)",
            "",
        ]
        if bars2:
            lines.append("| y_start | y_end | темность |")
            lines.append("|---|---|---|")
            for y0, y1, frac in bars2:
                lines.append(f"| {y0} | {y1} | {frac:.1%} |")
        else:
            lines.append("Тёмных полос с плоской малой яркостью **не обнаружено**.")
        lines += [
            "",
            "## Подозрительные строки (mean<200, stdev<90)",
            "",
            f"screen-1: {len(dark_rows1)} строк, screen-2: {len(dark_rows2)} строк",
            "",
            "## Вывод",
            "",
        ]
        summary = []
        if not bars1 and not bars2:
            summary.append(
                "Горизонтальных тёмных полос в цифровом изображении "
                "**не обнаружено** (ни в одном из двух кадров). Артефакты "
                "на фотографии видны не в PPM-screenshot'ах — кандидаты: "
                "rolling shutter / выдержка камеры, а не framebuffer bug."
            )
        else:
            summary.append(
                f"Обнаружены плоские тёмные строки: screen-1 ({len(bars1)} гр.), "
                f"screen-2 ({len(bars2)} гр.). Требуется сравнение с фото и "
                "реальным железом."
            )
        if differences == 0:
            summary.append("Кадры идентичны (0 отличающихся пикселей) — "
                           "на статичном экране мерцания в цифровом "
                           "изображении нет.")
        else:
            summary.append(f"Кадры отличаются на {differences} пикселей — "
                           "возможно, не статичная сцена (часы/курсор/WM).")
        lines.append("\n".join("- " + s for s in summary))
        lines.append("")
        report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

        print(f"\nScreenshot diff: {differences} pixels", flush=True)
        print(f"Bars screen-1: {len(bars1)} shrunk groups; screen-2: {len(bars2)}", flush=True)
        print(f"Suspicious rows: screen-1 {len(dark_rows1)}, screen-2 {len(dark_rows2)}", flush=True)
        print(f"Report saved: {report_path}", flush=True)
        for s in summary:
            print("- " + s, flush=True)


if __name__ == "__main__":
    main()
