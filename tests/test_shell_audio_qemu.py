#!/usr/bin/env python3
"""Headless QEMU test for meteorit-shell audio startup.

Checks:
  * meteoritd launches meteorit-shell from /system/bin/meteorit/meteorit-shell.elf;
  * meteorit-shell prints METEORIT-SHELL: READY;
  * meteorit-shell starts meteorit-audio and meteorit-shell-sound from /system/bin/meteorit;
  * meteorit-audio prints subsystem ready theme=default;
  * meteorit-shell-sound decodes shell_startup from the default audio theme
    (MP3 file) and prints a non-empty rendered frame count;
  * no startup/decode failure markers are present.

Only Python's standard library is used. Run from any directory:
python3 tests/test_shell_audio_qemu.py
QEMU, TIMEOUT_SCALE and TMPDIR can be set in the environment.
"""

import os
import re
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

CHILD_SHELL = re.compile(
    rb"METEORITD CHILD: /system/bin/meteorit/meteorit-shell\.elf pid=[1-9]\d*\n")
CHILD_AUDIO = re.compile(
    rb"METEORITD CHILD: /system/bin/meteorit/meteorit-audio\.elf pid=[1-9]\d*\n")
SHELL_READY = re.compile(rb"METEORIT-SHELL: READY\n")
AUDIO_READY = re.compile(
    rb"METEORIT-AUDIO: subsystem ready theme=default\n")
AUDIO_THREAD = re.compile(rb"METEORIT-AUDIO: playback thread ready\n")
DECODER_READY = re.compile(rb"METEORIT-AUDIO-DECODER: ready\n")
SOUND_PLAY = re.compile(
    rb"METEORIT-AUDIO: event=shell_startup format=mp3 frames=(\d+) "
    rb"rate=48000 s16stereo\n")
OLD_CHILD = re.compile(
    rb"METEORITD CHILD: /system/bin/shell/meteorit-[\w.-]*\.elf")
FAILURES = (
    rb"METEORIT-SHELL: FAIL ",
    rb"METEORIT-AUDIO: event decode failed",
    rb"METEORIT-AUDIO: thread create failed",
    rb"METEORIT-AUDIO: queue full",
    rb"METEORIT-SHELL-SOUND: decode failed",
    rb"METEORIT-SHELL-SOUND: missing event",
)


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def wait_serial_patterns(serial, patterns, seconds):
    """Wait until every regex matches anywhere in serial.log."""
    until = T.deadline(seconds)
    last = b""
    while time.monotonic() < until:
        last = serial.read_bytes() if serial.exists() else b""
        if all(p.search(last) for p in patterns):
            return last
        time.sleep(0.1)
    tail = last[-3000:]
    missing = [p.pattern.decode("latin1") for p in patterns if not p.search(last)]
    raise TimeoutError(f"serial patterns missing {missing!r}; tail={tail!r}")


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=360 * SCALE)
    disk = build / "simple_disk.img"
    check(disk.is_file(), "simple_disk.img was not created")

    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = T.QMP(qmp_path, process)
            guest = T.Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=120)

            data = wait_serial_patterns(
                serial, (CHILD_AUDIO, CHILD_SHELL, SHELL_READY, AUDIO_READY,
                         AUDIO_THREAD, DECODER_READY, SOUND_PLAY), 90)
            check(not OLD_CHILD.search(data),
                  "meteoritd still spawns children from /system/bin/shell")
            for needle in FAILURES:
                check(needle not in data,
                      f"unexpected failure marker {needle!r} in serial log")
            frames = int(SOUND_PLAY.search(data).group(1))
            check(frames > 0, f"shell sound rendered no frames: {frames}")
            print("PASS: meteorit-shell + meteorit-audio + meteorit-shell-sound",
                  flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-2500:]!r}",
                      file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-2000:]}",
                  file=sys.stderr)
            raise
        finally:
            if qmp is not None:
                qmp.close()
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-shell-audio-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: meteorit-shell audio startup in QEMU", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
