#!/usr/bin/env python3
"""QEMU integration test for external video/audio drivers.

Scenarios:
  * QEMU std VGA + AC'97: qemu-vga enables 1024x768x32 Bochs VBE mode,
    maps the framebuffer and verifies a read/write; qemu-ac97 plays a
    440 Hz stereo square wave through DMA. The test checks the serial
    markers, `drivers`, a 1024x768 screenshot and the captured WAV PCM
    data (must contain non-zero samples);
  * no AC'97 device: qemu-ac97 reports "device not present" without
    failing boot, while qemu-vga still brings up the framebuffer.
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

VGA_MARKER = (rb"QEMU-VGA ready[^\r\n]*active=0[^\r\n]*set=ok[^\r\n]*"
              rb"mode=1024x768 bpp=32[^\r\n]*map=ok write=ok")
AC97_MARKER = rb"QEMU-AC97 ready[^\r\n]*play=ok"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def start_vm(directory, disk, tag, extra_args=()):
    serial = directory / f"serial-{tag}.log"
    qmp_path = directory / f"qmp-{tag}.sock"
    qemu_log = directory / f"qemu-{tag}.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={disk},format=raw,if=ide,index=0",
               "-boot", "order=c",
               "-rtc", "base=2026-12-15T10:00:00,clock=vm",
               "-serial", f"file:{serial}",
               "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    command.extend(extra_args)
    log = qemu_log.open("wb")
    process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT)
    qmp = T.QMP(qmp_path, process)
    guest = T.Guest(qmp, serial, process, directory)
    return process, qmp, guest, log, serial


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


def quit_vm(process, qmp, log):
    try:
        qmp.command("quit")
    except Exception:
        pass
    try:
        qmp.close()
    except Exception:
        pass
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)
    log.close()


def parse_wav(path):
    data = path.read_bytes()
    check(len(data) >= 12 and data[:4] == b"RIFF" and data[8:12] == b"WAVE",
          f"{path.name}: not a RIFF/WAVE file ({data[:16]!r})")
    offset = 12
    payload = b""
    while offset + 8 <= len(data):
        chunk_id = data[offset:offset + 4]
        size = int.from_bytes(data[offset + 4:offset + 8], "little")
        body = data[offset + 8:]
        if chunk_id == b"data":
            payload = body[:size] if 0 < size <= len(body) else body
            break
        if size == 0:
            break
        offset += 8 + size + (size & 1)
    check(len(payload) > 0, "WAV data chunk is empty")
    return payload


def scenario_audio_video(directory, base):
    disk = directory / "disk-av.img"
    shutil.copyfile(base, disk)
    wav = directory / "ac97.wav"
    extra = ["-audiodev", f"wav,id=aud0,path={wav}",
             "-device", "AC97,audiodev=aud0"]
    process, qmp, guest, log, serial = start_vm(directory, disk, "av", extra)
    success = False
    try:
        guest.wait_for(PROMPT, seconds=90)
        data = serial.read_bytes()
        check(re.search(VGA_MARKER, data) is not None,
              f"qemu-vga marker missing: {data[-1500:]!r}")
        check(re.search(AC97_MARKER, data) is not None,
              f"qemu-ac97 marker missing: {data[-1500:]!r}")
        check(b"VBOXGUEST: device not present" in data,
              f"vboxguest absence not reported: {data[-1500:]!r}")
        check(b"VBOXVIDEO: device not present" in data,
              f"vboxvideo absence not reported: {data[-1500:]!r}")
        check(b"INTEL-HDA: device not present" in data,
              f"intel-hda absence not reported: {data[-1500:]!r}")
        check(b"ES1371: device not present" in data,
              f"es1371 absence not reported: {data[-1500:]!r}")
        check(b"SB16: device not present" in data,
              f"sb16 absence not reported: {data[-1500:]!r}")

        out = guest.type_command("drivers")
        check(b"DRIVERS: count=7" in out,
              f"expected seven system drivers: {out!r}")
        check(b"qemu-vga 1.0.0 type=2 state=RUNNING" in out,
              f"qemu-vga not running: {out!r}")
        check(b"qemu-ac97 1.0.0 type=3 state=RUNNING" in out,
              f"qemu-ac97 not running: {out!r}")
        check(b"vboxguest 1.0.0 type=0 state=RUNNING" in out,
              f"vboxguest not running: {out!r}")
        check(b"vboxvideo 1.0.0 type=2 state=RUNNING" in out,
              f"vboxvideo not running: {out!r}")
        check(b"intel-hda 1.0.0 type=3 state=RUNNING" in out,
              f"intel-hda not running: {out!r}")
        check(b"es1371 1.0.0 type=3 state=RUNNING" in out,
              f"es1371 not running: {out!r}")
        check(b"sb16 1.0.0 type=3 state=RUNNING" in out,
              f"sb16 not running: {out!r}")

        out = guest.type_command("ls /system/drivers/qemu-vga")
        for name in (b"qemu-vga.drv", b"driver_manifest.json"):
            check(name in out.lower(),
                  f"{name!r} missing from qemu-vga package: {out!r}")
        out = guest.type_command("ls /system/drivers/qemu-ac97")
        for name in (b"qemu-ac97.drv", b"driver_manifest.json"):
            check(name in out.lower(),
                  f"{name!r} missing from qemu-ac97 package: {out!r}")
        out = guest.type_command("ls /system/drivers/vboxguest")
        for name in (b"vboxguest.drv", b"driver_manifest.json"):
            check(name in out.lower(),
                  f"{name!r} missing from vboxguest package: {out!r}")
        out = guest.type_command("ls /system/drivers/vboxvideo")
        for name in (b"vboxvideo.drv", b"driver_manifest.json"):
            check(name in out.lower(),
                  f"{name!r} missing from vboxvideo package: {out!r}")

        pixels = guest.screenshot()
        check(min(pixels) != max(pixels),
              "video framebuffer screenshot is uniform (qemu-vga did not render)")

        quit_vm(process, qmp, log)
        qmp = None
        success = True
        payload = parse_wav(wav)
        check(len(payload) >= 1000,
              f"WAV payload too short: {len(payload)} bytes")
        nonzero = sum(1 for byte in payload[:20000] if byte != 0)
        check(nonzero >= 500,
              f"WAV contains only silence ({nonzero} non-zero bytes)")
        check(len(set(payload[:20000])) >= 2,
              "WAV payload has no varying sample values")
        print(
            f"PASS: qemu-vga 1024x768x32 + qemu-ac97 WAV "
            f"({len(payload)} bytes, {nonzero} non-zero)",
            flush=True,
        )
    finally:
        if qmp is not None:
            stop_vm(process, qmp, log)
        elif success:
            pass


def scenario_no_audio(directory, base):
    disk = directory / "disk-noaudio.img"
    shutil.copyfile(base, disk)
    process, qmp, guest, log, serial = start_vm(directory, disk, "noaudio")
    try:
        guest.wait_for(PROMPT, seconds=90)
        data = serial.read_bytes()
        check(re.search(VGA_MARKER, data) is not None,
              f"qemu-vga marker missing without AC97: {data[-1500:]!r}")
        check(b"QEMU-AC97: device not present" in data,
              f"qemu-ac97 absence not reported: {data[-1500:]!r}")
        check(b"VBOXGUEST: device not present" in data,
              f"vboxguest absence not reported: {data[-1500:]!r}")
        check(b"VBOXVIDEO: device not present" in data,
              f"vboxvideo absence not reported: {data[-1500:]!r}")
        check(b"INTEL-HDA: device not present" in data,
              f"intel-hda absence not reported: {data[-1500:]!r}")
        check(b"ES1371: device not present" in data,
              f"es1371 absence not reported: {data[-1500:]!r}")
        check(b"SB16: device not present" in data,
              f"sb16 absence not reported: {data[-1500:]!r}")
        out = guest.type_command("drivers")
        check(b"DRIVERS: count=7" in out,
              f"expected seven system drivers without AC97: {out!r}")
        print("PASS: qemu-ac97 absent -> boot continues; qemu-vga active",
              flush=True)
    finally:
        stop_vm(process, qmp, log)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    scenario_audio_video(directory, base)
    scenario_no_audio(directory, base)


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-video-audio-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
