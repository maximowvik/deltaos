#!/usr/bin/env python3
"""QEMU boot smoke test для CI (TEST-002).

Загружает собранный образ DeltaOS (HDD exFAT и/или ISO) в headless QEMU,
ждёт ожидаемые boot-маркеры ядра/shell в serial/debugcon и всегда сохраняет
serial, debugcon и qemu-логи в --log-dir (по умолчанию
distr/test-logs/ci-boot-smoke). При ошибке печатает хвосты логов и выходит
с кодом 1.

Пример:
  python3 tests/ci_boot_smoke.py --hdd distr/simple_disk.img \
      --iso distr/deltaos.iso --log-dir distr/test-logs/ci-boot-smoke
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
DEFAULT_MARKERS = ("BOOT SELF-TEST: PASS",)


def resolve_path(value: str) -> Path:
    path = Path(value).expanduser()
    if not path.is_absolute():
        candidate = Path.cwd() / path
        if candidate.exists():
            return candidate
        return ROOT / path
    return path


def tail(path: Path, limit: int = 3000) -> bytes:
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        return b""
    return data[-limit:]


def wait_for_markers(serial: Path, debug: Path, process, markers: list[bytes],
                     timeout_s: float) -> tuple[bool, list[bytes]]:
    until = time.monotonic() + timeout_s * SCALE
    missing = list(markers)
    while time.monotonic() < until:
        data = b""
        for path in (serial, debug):
            try:
                data += path.read_bytes()
            except FileNotFoundError:
                pass
        missing = [marker for marker in markers if marker not in data]
        if not missing:
            return True, []
        if process.poll() is not None:
            # Процесс завершился: читаем логи ещё раз и выходим.
            data = b""
            for path in (serial, debug):
                try:
                    data += path.read_bytes()
                except FileNotFoundError:
                    pass
            missing = [marker for marker in markers if marker not in data]
            return (not missing), missing
        time.sleep(0.1)
    return False, missing


def boot_one(label: str, qemu_args: list[str], log_dir: Path,
             timeout_s: int, markers: list[bytes]) -> bool:
    serial = log_dir / f"{label}.serial.log"
    debug = log_dir / f"{label}.debug.log"
    qemu_log = log_dir / f"{label}.qemu.log"
    command_log = log_dir / f"{label}.command.txt"
    for path in (serial, debug, qemu_log, command_log):
        if path.exists():
            path.unlink()

    command = [
        QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-display", "none",
        "-monitor", "none", "-no-reboot",
        "-serial", f"file:{serial}",
        "-debugcon", f"file:{debug}",
        "-global", "isa-debugcon.iobase=0xE9",
    ] + qemu_args
    command_log.write_text(" ".join(command) + "\n", encoding="utf-8")

    rc = None
    with qemu_log.open("wb") as out:
        process = subprocess.Popen(
            command, cwd=str(ROOT), stdin=subprocess.DEVNULL,
            stdout=out, stderr=subprocess.STDOUT,
        )
        try:
            ok, missing = wait_for_markers(serial, debug, process, markers,
                                           timeout_s)
            rc = process.returncode
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)

    marker_text = ", ".join(m.decode("utf-8", "replace") for m in markers)
    if ok:
        print(f"PASS: boot smoke {label}: markers [{marker_text}] "
              f"(serial: {serial})", flush=True)
        return True

    print(f"FAIL: boot smoke {label}: markers not seen: "
          f"{[m.decode('utf-8', 'replace') for m in missing]} "
          f"(qemu rc={rc})", file=sys.stderr)
    print(f"  serial log: {serial}", file=sys.stderr)
    print(f"  debug log:  {debug}", file=sys.stderr)
    print(f"  qemu log:   {qemu_log}", file=sys.stderr)
    serial_tail = tail(serial)
    if serial_tail:
        print(f"--- serial tail ({label}) ---\n"
              f"{serial_tail.decode('utf-8', 'replace')}", file=sys.stderr)
    debug_tail = tail(debug)
    if debug_tail:
        print(f"--- debugcon tail ({label}) ---\n"
              f"{debug_tail.decode('utf-8', 'replace')}", file=sys.stderr)
    qemu_tail = tail(qemu_log)
    if qemu_tail:
        print(f"--- qemu tail ({label}) ---\n"
              f"{qemu_tail.decode('utf-8', 'replace')}", file=sys.stderr)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description="QEMU boot smoke test (CI)")
    parser.add_argument("--hdd", action="append", default=[],
                        help="загрузочный exFAT-образ (можно несколько)")
    parser.add_argument("--iso", action="append", default=[],
                        help="загрузочный ISO-образ (можно несколько)")
    parser.add_argument("--log-dir", default="distr/test-logs/ci-boot-smoke",
                        help="каталог для serial/debug/qemu логов")
    parser.add_argument("--timeout", type=int, default=120,
                        help="таймаут одного запуска, секунд (TIMEOUT_SCALE)")
    parser.add_argument("--marker", action="append", default=[],
                        help="ожидаемый маркер (можно несколько; по умолчанию "
                             f"{', '.join(DEFAULT_MARKERS)})")
    args = parser.parse_args()

    if not shutil.which(QEMU):
        print(f"Ошибка: не найден {QEMU} в PATH", file=sys.stderr)
        return 2

    hdds = [resolve_path(p) for p in args.hdd]
    isos = [resolve_path(p) for p in args.iso]
    if not hdds and not isos:
        default_hdd = ROOT / "distr" / "simple_disk.img"
        default_iso = ROOT / "distr" / "deltaos.iso"
        if default_hdd.exists():
            hdds.append(default_hdd)
        if default_iso.exists():
            isos.append(default_iso)
        if not hdds and not isos:
            print("Ошибка: укажите --hdd/--iso или соберите образы "
                  "(make all iso)", file=sys.stderr)
            return 2

    log_dir = Path(args.log_dir)
    if not log_dir.is_absolute():
        log_dir = ROOT / log_dir
    log_dir.mkdir(parents=True, exist_ok=True)

    markers = [m.encode("utf-8") for m in (args.marker or DEFAULT_MARKERS)]
    ok = True
    for hdd in hdds:
        if not hdd.is_file() or hdd.stat().st_size == 0:
            print(f"FAIL: HDD-образ отсутствует или пуст: {hdd}",
                  file=sys.stderr)
            ok = False
            continue
        ok &= boot_one(
            f"hdd-{hdd.stem}",
            ["-drive", f"file={hdd},format=raw,if=ide,index=0",
             "-boot", "order=c"],
            log_dir, args.timeout, markers,
        )
    for iso in isos:
        if not iso.is_file() or iso.stat().st_size == 0:
            print(f"FAIL: ISO-образ отсутствует или пуст: {iso}",
                  file=sys.stderr)
            ok = False
            continue
        ok &= boot_one(
            f"iso-{iso.stem}",
            ["-cdrom", str(iso), "-boot", "order=d"],
            log_dir, args.timeout, markers,
        )
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
