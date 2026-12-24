#!/usr/bin/env python3
"""Baseline 9.1.3: сценарии производительности Meteorit в QEMU.

Запускает матрицу сценариев в одном QEMU-прогоне:
  1) shell scroll/ввод (3x help);
  2) mc и nano TUI;
  3) windows_gl_cube 256x192, 640x480 и fullscreen;
  4) два перекрывающихся окна с частичным damage (meteorit_bench windows);
  5) режимы 800x600/1024x768/1280x1024/1368x768 (meteorit_bench modes).

По умолчанию TCG; METEORIT_BASELINE_ACCELS=tcg,kvm запускает оба.
Сырые снимки drmperf сохраняются в METEORIT_BASELINE_JSON при задании.
"""
import json
import os
import re
import shutil
import socket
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
PROMPT = b"deltaos> "
ACCELS = [a.strip() for a in
          os.environ.get("METEORIT_BASELINE_ACCELS", "tcg").split(",") if a.strip()]


class QMP2:
    def __init__(self, path, process):
        until = time.monotonic() + 30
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
        self.sock.settimeout(30)
        self.reader = self.sock.makefile("rb")
        while True:
            line = self.reader.readline()
            if not line:
                raise RuntimeError("QMP disconnected before greeting")
            obj = json.loads(line)
            if "QMP" in obj:
                break
        self.command("qmp_capabilities")

    def command(self, name, args=None):
        req = {"execute": name}
        if args is not None:
            req["arguments"] = args
        self.sock.sendall(json.dumps(req).encode() + b"\n")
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


def type_raw(g, text):
    special = {" ": ("spc", False), ".": ("dot", False),
               "/": ("slash", False), "-": ("minus", False),
               "_": ("minus", True), "=": ("equal", False)}
    for ch in text:
        if ch in special:
            name, shifted = special[ch]
        elif ch.isascii() and ch.isalpha():
            name, shifted = ch.lower(), ch.isupper()
        elif ch.isascii() and ch.isdigit():
            name, shifted = ch, False
        else:
            raise ValueError(f"no QEMU key mapping for {ch!r}")
        ok = False
        for _ in range(3):
            g.key(name, shifted)
            try:
                g.wait_for(re.escape(ch.encode()), seconds=10)
                ok = True
                break
            except TimeoutError:
                time.sleep(0.5)
        if not ok:
            raise TimeoutError(f"echo timeout for {ch!r}")
        time.sleep(0.08 * SCALE)


def type_cmd(g, text, prompt_seconds=120):
    time.sleep(0.4 * SCALE)
    type_raw(g, text)
    g.key("ret")
    g.wait_for(b"\n", seconds=30)
    g.wait_for(re.escape(PROMPT), seconds=prompt_seconds)
    time.sleep(0.25 * SCALE)


def parse_perf(raw):
    text = raw.decode("latin1", errors="replace")
    out = {"ops": {}}
    m = re.search(r"METEORIT_PERF op=summary frames=(\d+) fps_x100=(\d+) "
                  r"frame_us_avg=(\d+) frame_us_last=(\d+)", text)
    if m:
        out["summary"] = {
            "frames": int(m.group(1)), "fps_x100": int(m.group(2)),
            "frame_us_avg": int(m.group(3)), "frame_us_last": int(m.group(4))}
    for m in re.finditer(
            r"METEORIT_PERF op=(\w+) count=(\d+) total_us=(\d+) avg_us=(\d+) "
            r"p95_us=(\d+) min_us=(\d+) max_us=(\d+) bytes=(\d+)", text):
        out["ops"][m.group(1)] = {
            "count": int(m.group(2)), "total_us": int(m.group(3)),
            "avg_us": int(m.group(4)), "p95_us": int(m.group(5)),
            "min_us": int(m.group(6)), "max_us": int(m.group(7)),
            "bytes": int(m.group(8))}
    return out


def parse_glcube(raw):
    text = raw.decode("latin1", errors="replace")
    m = re.search(r"GLCUBE: frame=(\d+)x(\d+) frames=(\d+) "
                  r"triangles=(\d+) fps_x10=(\d+)", text)
    if not m:
        return None
    return {"width": int(m.group(1)), "height": int(m.group(2)),
            "frames": int(m.group(3)), "triangles": int(m.group(4)),
            "fps_x10": int(m.group(5))}


def run_one(accel, disk, directory):
    serial = directory / f"serial-{accel}.log"
    debugcon = directory / f"debugcon-{accel}.log"
    qmp_path = directory / f"qmp-{accel}.sock"
    qlog = directory / f"qemu-{accel}.log"
    cmd = [QEMU]
    if accel == "kvm":
        cmd += ["-enable-kvm", "-machine", "pc,accel=kvm", "-cpu", "host"]
    else:
        cmd += ["-machine", "pc,accel=tcg"]
    cmd += ["-m", "256", "-vga", "std", "-display", "none", "-monitor", "none",
            "-no-reboot", "-drive", f"file={disk},format=raw,if=ide,index=0",
            "-boot", "order=c", "-rtc", "base=2026-12-15T10:00:00,clock=vm",
            "-serial", f"file:{serial}",
            "-debugcon", f"file:{debugcon}",
            "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    res = {"accel": accel}
    with qlog.open("wb") as log:
        p = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL,
                             stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = QMP2(qmp_path, p)
            g = T.Guest(qmp, serial, p, directory)
            t0 = time.monotonic()
            g.wait_for(re.escape(PROMPT), seconds=180)
            res["boot_s"] = round(time.monotonic() - t0, 2)
            time.sleep(0.4 * SCALE)

            def capture(text, timeout=150):
                before = serial.stat().st_size if serial.exists() else 0
                type_cmd(g, text, timeout)
                return serial.read_bytes()[before:]

            def snapshot(name):
                raw = capture("drmperf", 60)
                res[name] = parse_perf(raw)
                if b"DRMPERF" not in raw:
                    raise AssertionError(f"{accel}/{name}: drmperf failed")

            snapshot("boot_perf")

            # 1) shell scroll/input
            for _ in range(3):
                type_cmd(g, "help", 60)
            snapshot("shell_scroll")

            # 2) mc TUI
            type_raw(g, "/programs/mc.elf")
            g.key("ret")
            g.wait_for(rb"MC READY /", seconds=60)
            time.sleep(0.3 * SCALE)
            g.key("f10")
            g.wait_for(re.escape(PROMPT), seconds=30)
            snapshot("mc_tui")

            # 2) nano TUI
            type_raw(g, "./nano.elf")
            g.key("ret")
            # Полноценное TUI-окно на TCG поднимается несколько секунд;
            # повторяем Ctrl+X, пока не вернётся prompt.
            time.sleep((8.0 if accel == "tcg" else 2.0) * SCALE)
            nano_exited = False
            for _ in range(30):
                qmp.command("send-key", {"keys": [
                    {"type": "qcode", "data": "ctrl"},
                    {"type": "qcode", "data": "x"}], "hold-time": 50})
                try:
                    g.wait_for(re.escape(PROMPT), seconds=2)
                    nano_exited = True
                    break
                except TimeoutError:
                    time.sleep(1.0 * SCALE)
            if not nano_exited:
                raise AssertionError(f"{accel}: nano TUI did not exit")
            snapshot("nano_tui")

            # 3) windows_gl_cube: 256x192, 640x480, fullscreen
            res["glcube_256"] = None
            raw = capture("/programs/windows_gl_cube.elf --frames 20 --size 256x192", 240)
            res["glcube_256"] = parse_glcube(raw)
            snapshot("glcube_256_perf")
            res["glcube_640"] = None
            raw = capture("/programs/windows_gl_cube.elf --frames 20 --size 640x480", 240)
            res["glcube_640"] = parse_glcube(raw)
            snapshot("glcube_640_perf")
            res["glcube_fullscreen"] = None
            raw = capture("/programs/windows_gl_cube.elf --frames 20 --fullscreen", 240)
            res["glcube_fullscreen"] = parse_glcube(raw)
            snapshot("glcube_fullscreen_perf")

            # 4) two overlapping windows with partial damage
            raw = capture("/programs/meteorit_bench.elf windows", 240)
            res["bench_windows"] = raw.decode("latin1", errors="replace")
            if b"BENCH WINDOWS: done" not in raw:
                raise AssertionError(f"{accel}: meteorit_bench windows failed")
            snapshot("two_windows_damage")

            # 5) display modes
            raw = capture("/programs/meteorit_bench.elf modes", 240)
            res["bench_modes"] = raw.decode("latin1", errors="replace")
            if b"BENCH MODES: done" not in raw:
                raise AssertionError(f"{accel}: meteorit_bench modes failed")
            snapshot("modes")

            serial_data = serial.read_bytes()
            for bad in (b"PANIC", b"BSOD", b"DELTAOS_BSOD",
                        b"TUI: window_create fail",
                        b"GLCUBE: FAIL window create"):
                if bad in serial_data:
                    raise AssertionError(f"{accel}: serial failure {bad!r}")
            res["ok"] = True
        except Exception as exc:
            res["error"] = str(exc)
            try:
                res["serial_tail"] = serial.read_bytes()[-2500:].decode(
                    "latin1", errors="replace")
            except Exception:
                pass
            try:
                res["debugcon_tail"] = debugcon.read_bytes()[-4000:].decode(
                    "latin1", errors="replace")
            except Exception:
                pass
        finally:
            if qmp is not None:
                qmp.close()
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
    return res


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "-j4", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    if not base.is_file():
        raise AssertionError("simple_disk.img not built")
    results = {}
    for accel in ACCELS:
        if accel not in ("tcg", "kvm"):
            raise ValueError(f"unsupported accel: {accel}")
        disk = directory / f"disk-{accel}.img"
        shutil.copyfile(base, disk)
        results[accel] = run_one(accel, disk, directory)
    out = os.environ.get("METEORIT_BASELINE_JSON")
    if out:
        Path(out).write_text(json.dumps(results, indent=2, ensure_ascii=False))
    for accel, res in results.items():
        if not res.get("ok"):
            raise AssertionError(f"{accel}: {res.get('error')}\n"
                                 f"{res.get('serial_tail','')}\n"
                                 f"{res.get('debugcon_tail','')}")
        for key_name in ("glcube_256", "glcube_640", "glcube_fullscreen"):
            if not res.get(key_name) or res[key_name]["frames"] != 20:
                raise AssertionError(f"{accel}: {key_name} failed")
        if "two_windows_damage" not in res or "modes" not in res:
            raise AssertionError(f"{accel}: baseline scenarios missing")
        if "BENCH MODES: done" not in res.get("bench_modes", ""):
            raise AssertionError(f"{accel}: modes failed")
        for req in ("req=800x600 rc=1", "req=1024x768 rc=1",
                    "req=1280x1024 rc=1", "req=1368x768 rc=1"):
            if req not in res.get("bench_modes", ""):
                raise AssertionError(f"{accel}: modes missing {req}")
    print(f"PASS: baseline 9.1.3 ({', '.join(ACCELS)})", flush=True)
    if out:
        print(f"JSON: {out}", flush=True)


def main():
    base = os.environ.get("TMPDIR")
    if base is None and Path("/tmp/gigatool").is_dir():
        base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-baseline-913-",
                                         dir=base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
