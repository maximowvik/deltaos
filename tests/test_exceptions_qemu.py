#!/usr/bin/env python3
"""QEMU-тест исключений CPU (TODO 1.3.2).

Собирает FAT32-образ, грузится под QEMU (SeaBIOS, debugcon 0xE9, serial,
QMP для send-key) и для каждого фатального исключения в отдельной
загрузке вводит shell-команду `fault KIND`:
    div0 -> #DE: debugcon содержит "divide-error" и дамп регистров;
    gp   -> #GP: "general-protection" + "selector=0xfffc" (CPU маскирует биты);
    pf   -> #PF по guard-странице стека: "page-fault" + "stack-overflow".
Каждое срабатывание останавливает ядро, поэтому нужен reboot на кейс.
Предварительно проверяются маркеры GMAPKCYVEHI и строка
"[exc] stack ... guard=0x...(on)" в debugcon. Только stdlib.
"""

import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = b"deltaos> "
MARKERS = b"GMAPKCYVEHI"
EXC_READY = re.compile(rb"\[exc\] stack 0x[0-9a-f]+-0x[0-9a-f]+ "
                       rb"guard=0x[0-9a-f]+\(on\) canary=ok\n")

CASES = [
    ("div0", [re.compile(rb"!\[exc\] divide-error vector=0"),
              re.compile(rb"!\[exc\] regs rip=0x[0-9a-f]+")]),
    ("gp", [re.compile(rb"!\[exc\] general-protection vector=13"),
            # CPU маскирует младшие биты селектора: 0xffff -> err 0xfffc.
            re.compile(rb"selector=0xfffc")]),
    ("pf", [re.compile(rb"!\[exc\] page-fault vector=14"),
            re.compile(rb"!\[exc\] stack-overflow.*guard page")]),
]


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def deadline(seconds):
    return time.monotonic() + seconds * SCALE


def read(path):
    try:
        return path.read_bytes()
    except FileNotFoundError:
        return b""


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
        check("QMP" in greeting, "bad QMP greeting")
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

    def key(self, name, shifted=False):
        names = (["shift"] if shifted else []) + [name]
        self.command("send-key", {
            "keys": [{"type": "qcode", "data": n} for n in names],
            "hold-time": 50,
        })


class Guest:
    def __init__(self, qmp, serial, debug, process):
        self.qmp, self.serial, self.debug, self.process = qmp, serial, debug, process
        self.pos = 0

    def wait_serial(self, pattern, seconds=60):
        until = deadline(seconds)
        regex = re.compile(pattern)
        while time.monotonic() < until:
            check(self.process.poll() is None,
                  f"QEMU exited ({self.process.returncode}) while waiting serial")
            data = read(self.serial)
            match = regex.search(data[self.pos:])
            if match:
                self.pos += match.end()
                return match.group()
            time.sleep(0.05)
        raise TimeoutError(f"serial wait {pattern!r} timed out; tail={read(self.serial)[-800:]!r}")

    def wait_debug(self, patterns, seconds=40):
        until = deadline(seconds)
        while time.monotonic() < until:
            check(self.process.poll() is None,
                  f"QEMU exited ({self.process.returncode}) while waiting debugcon")
            data = read(self.debug)
            if all(p.search(data) for p in patterns):
                return data
            time.sleep(0.05)
        raise TimeoutError(
            f"debugcon patterns {patterns!r} not seen; tail={read(self.debug)[-1500:]!r}")

    def wait_boot(self):
        self.wait_serial(re.escape(PROMPT), seconds=90)
        self.wait_debug([re.compile(rb"\[exc\] stack")], seconds=10)
        data = read(self.debug)
        check(EXC_READY.search(data) is not None,
              f"[exc] ready line missing; debugcon={data!r}")
        pos = -1
        for marker in MARKERS:
            nxt = data.find(bytes([marker]), pos + 1)
            check(nxt >= 0, f"marker {chr(marker)!r} missing in {data!r}")
            pos = nxt

    def type_fault_command(self, text):
        """Ввести текст с эхо-подтверждением по serial, без ожидания prompt."""
        special = {" ": "spc", "/": "slash", ".": "dot"}
        for ch in text:
            name = special.get(ch, ch.lower() if ch.isalpha() else ch)
            self.qmp.key(name)
            self.wait_serial(re.escape(ch.encode()), seconds=20)
            time.sleep(0.09 * SCALE)
        self.qmp.key("ret")
        self.wait_serial(rb"\n", seconds=20)


def boot_once(label, directory, build, kind, patterns):
    serial = directory / f"serial-{label}.log"
    debug = directory / f"debug-{label}.log"
    qmp_path = directory / f"qmp-{label}.sock"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-display", "none",
               "-monitor", "none", "-no-reboot", "-snapshot",
               "-drive", f"file={build / 'simple_disk.img'},format=raw,if=ide,index=0",
               "-boot", "order=c", "-serial", f"file:{serial}",
               "-debugcon", f"file:{debug}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    qmp = None
    try:
        qmp = QMP(qmp_path, process)
        guest = Guest(qmp, serial, debug, process)
        guest.wait_boot()
        guest.type_fault_command(f"/programs/debug/testmenu.elf fault {kind}")
        guest.wait_debug(patterns, seconds=40)
        check(process.poll() is None, f"{label}: QEMU died after exception dump")
        print(f"PASS: {label}: fault {kind} dumped in debugcon", flush=True)
    finally:
        if qmp is not None:
            qmp.close()
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    check((build / "simple_disk.img").is_file(), "simple_disk.img was not created")
    for kind, patterns in CASES:
        boot_once(kind, directory, build, kind, patterns)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-exc-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: QEMU exception handlers (div0/gp/pf)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
