#!/usr/bin/env python3
"""QEMU integration test for the new audio drivers.

Scenarios:
  * intel-hda with hda-output: CORB/RIRB codec init, 48 kHz stereo S16
    stream, and non-zero WAV capture;
  * ES1370 (Ensoniq branch used by QEMU; the same driver supports
    ES1371/ES1373 for VMware): 44.1 kHz stereo S16 DAC1 playback and WAV;
  * SB16: ISA DSP detection, 8-bit DMA auto-init playback and WAV.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_status_qemu as T
import test_video_audio_qemu as V

ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
if SCALE <= 0:
    raise SystemExit("TIMEOUT_SCALE must be positive")
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "

HDA_MARKER = (rb"INTEL-HDA ready codec=\d+ vendor=0x[0-9A-F]+ "
              rb"dac=\d+ pin=\d+ path=\d+ fmt=0x00000911 pos=\d+")
ES_MARKER = (rb"ES1371 ready chip=es1370 io=0x[0-9A-F]+ rate=44100 "
             rb"ctl=0x[0-9A-F]+ pos=0x[0-9A-F]+")
SB_MARKER = (rb"SB16 ready io=0x00000220 ver=0x[0-9A-F]+ rate=22050 "
             rb"dma=0x[0-9A-F]+")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def start_vm(directory, disk, tag, extra_args=()):
    return V.start_vm(directory, disk, tag, extra_args)


def run_scenario(directory, base, tag, extra_args, marker, label, wav_name):
    disk = directory / f"disk-{tag}.img"
    shutil.copyfile(base, disk)
    wav = directory / wav_name
    extra = ["-audiodev", f"wav,id=aud0,path={wav}"] + list(extra_args)
    process, qmp, guest, log, serial = start_vm(directory, disk, tag, extra)
    success = False
    try:
        guest.wait_for(PROMPT, seconds=90)
        data = serial.read_bytes()
        match = re.search(marker, data)
        check(match is not None,
              f"{label} marker missing: {data[-2000:]!r}")
        if label == "intel-hda":
            pos = re.search(rb"pos=(\d+)", match.group(0))
            check(pos is not None and int(pos.group(1)) > 0,
                  f"intel-hda stream did not advance: {match.group(0)!r}")
        out = guest.type_command("/programs/debug/testmenu.elf drivers")
        check(b"DRIVERS: count=21" in out,
              f"expected 20 system driver packages: {out!r}")
        check(f"{label} 1.0.0 type=3 state=RUNNING".encode() in out,
              f"{label} not running: {out!r}")
        V.quit_vm(process, qmp, log)
        qmp = None
        success = True
        payload = V.parse_wav(wav)
        check(len(payload) >= 1000,
              f"{label} WAV payload too short: {len(payload)} bytes")
        nonzero = sum(1 for byte in payload[:50000] if byte != 0)
        check(nonzero >= 500,
              f"{label} WAV contains only silence ({nonzero} non-zero bytes)")
        check(len(set(payload[:50000])) >= 2,
              f"{label} WAV payload has no varying sample values")
        print(f"PASS: {label} marker + WAV ({len(payload)} bytes, "
              f"{nonzero} non-zero)", flush=True)
    finally:
        if qmp is not None:
            V.stop_vm(process, qmp, log)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT,
                   check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img was not created")
    run_scenario(directory, base, "hda",
                 ["-device", "intel-hda", "-device", "hda-output,audiodev=aud0"],
                 HDA_MARKER, "intel-hda", "hda.wav")
    run_scenario(directory, base, "es1370",
                 ["-device", "ES1370,audiodev=aud0"],
                 ES_MARKER, "es1371", "es1370.wav")
    run_scenario(directory, base, "sb16",
                 ["-device", "sb16,audiodev=aud0"],
                 SB_MARKER, "sb16", "sb16.wav")


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-audio-",
                                         dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
