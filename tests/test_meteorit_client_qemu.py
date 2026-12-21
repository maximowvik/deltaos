#!/usr/bin/env python3
"""QEMU-тест этапа 5: IPC-окно Meteorit, INPUT_EVENT и рестарт meteoritd."""
import os, re, shutil, subprocess, sys, tempfile, time
from pathlib import Path
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_status_qemu as T
ROOT = Path(__file__).resolve().parent.parent
SCALE = float(os.environ.get("TIMEOUT_SCALE", "1"))
QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
PROMPT = rb"deltaos> "

def check(c, m):
    if not c:
        raise AssertionError(m)

def send_async(guest, text):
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
            raise ValueError(ch)
        guest.key(name, shifted)
        guest.wait_for(re.escape(ch.encode()))
        time.sleep(0.05 * SCALE)
    guest.key("ret")
    guest.wait_for(b"\n")

def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT, check=True, timeout=300 * SCALE)
    base = build / "simple_disk.img"
    check(base.is_file(), "simple_disk.img missing")
    disk = directory / "client.img"
    shutil.copyfile(base, disk)
    serial = directory / "serial-client.log"
    qmp_path = directory / "qmp-client.sock"
    qemu_log = directory / "qemu-client.log"
    cmd = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
           "-display", "none", "-monitor", "none", "-no-reboot",
           "-drive", f"file={disk},format=raw,if=ide,index=0",
           "-boot", "order=c", "-rtc", "base=2026-12-19T10:00:00,clock=vm",
           "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    log = qemu_log.open("wb")
    process = subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    qmp = None
    try:
        qmp = T.QMP(qmp_path, process)
        guest = T.Guest(qmp, serial, process, directory)
        guest.wait_for(PROMPT, seconds=90)
        send_async(guest, "/programs/meteorit-client-test.elf")
        guest.wait_for(rb"METEORIT CLIENT READY", seconds=30)
        check(b"METEORIT CLIENT DRIVER: meteoritd" in serial.read_bytes(),
              f"client not using meteoritd IPC: {serial.read_bytes()[-1500:]!r}")
        guest.key("a")
        guest.wait_for(rb"METEORIT CLIENT INPUT: PASS", seconds=10)
        guest.wait_for(rb"METEORIT CLIENT RESTART: PASS", seconds=15)
        guest.wait_for(rb"METEORIT CLIENT: PASS", seconds=10)
        guest.wait_for(PROMPT, seconds=15)
        data = serial.read_bytes()
        check(b"PANIC" not in data and b"BSOD" not in data and b"DELTAOS_BSOD" not in data,
              "kernel failure marker in client test")
        print("PASS: Meteorit IPC window, input event and meteoritd restart", flush=True)
    finally:
        if qmp is not None:
            try: qmp.close()
            except Exception: pass
        if process.poll() is None:
            process.terminate()
            try: process.wait(timeout=5)
            except subprocess.TimeoutExpired: process.kill()
        log.close()

def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/gigatool").is_dir():
        temp_base = "/tmp/gigatool"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-mclient-", dir=temp_base) as tmp:
            run(Path(tmp))
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    sys.exit(main())
