#!/usr/bin/env python3
"""Force the kernel's VGA-text fallback in a temporary build and test it.

Run: python3 tests/test_status_text_qemu.py
Requires Python 3, make, nasm, x86_64 GCC/binutils and qemu-system-x86_64.
QEMU and TIMEOUT_SCALE have the same meanings as in test_status_qemu.py.
Only temporary copies of the shared VBE include and the bootloader are
patched; no project disk is attached.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_status_qemu import ROOT, SCALE, QEMU, PROMPT, QMP, Guest, check, deadline


def physical_vga(qmp, directory):
    path = directory / "vga-memory.bin"
    path.unlink(missing_ok=True)
    # HMP pmemsave reads guest *physical* memory, not virtual memory or a
    # screendump. QMP transports the monitor request and its response.
    result = qmp.command("human-monitor-command", {
        "command-line": f'pmemsave 0xb8000 4000 "{path}"',
    })
    check(path.exists(), f"pmemsave failed: {result!r}")
    data = path.read_bytes()
    check(len(data) == 4000, f"wrong VGA memory size: {len(data)}")
    rows = [data[y * 160:(y + 1) * 160] for y in range(25)]
    return rows


def text(row):
    return row[::2].decode("ascii", errors="replace")


def assert_status(row, label):
    content = text(row)
    check("DeltaOS" in content[:35] and "Kernel" in content[:35],
          f"{label}: bad left status: {content!r}")
    check(re.search(r"29 February 2024 12:\d\d:\d\d", content[35:]),
          f"{label}: bad RTC status: {content!r}")
    # VGA blue background (1) and bright white foreground (15).
    check(all(attr == 0x1f for attr in row[1::2]),
          f"{label}: row 0 not uniformly rendered with status attributes")
    return row[:70], content[35:]


def run(directory):
    # Force the kernel's VBE switch to fail cleanly by building with a tiny
    # stub implementation of vbe_enter_graphics() (same interface as
    # kernel/vbe.c). The bootloader already starts in VGA text mode 80x25.
    stub = directory / "vbe-text.c"
    stub.write_text(
        '#include "kernel/vbe.h"\n'
        'int vbe_enter_graphics(boot_info_t *info, unsigned width, unsigned height) {\n'
        '    (void)info; (void)width; (void)height;\n'
        '    return 0;\n'
        '}\n',
        encoding="utf-8")
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", f"VBE_C={stub}", "all"],
                   cwd=ROOT, check=True, timeout=180 * SCALE)
    # For a pure VGA text-mode boot, do not autoload external video drivers
    # (qemu-vga would switch the framebuffer before vbe_enter_graphics()).
    disk = build / "simple_disk.img"
    subprocess.run([str(build / "exfatfs"), "rmrf", str(disk),
                    str(1048576), "/system/drivers"], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    serial = directory / "serial.log"
    qmp_path = directory / "qmp.sock"
    qemu_log = directory / "qemu.log"
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-vga", "std",
               "-display", "none", "-monitor", "none", "-no-reboot",
               "-drive", f"file={build / 'simple_disk.img'},format=raw,if=ide,index=0",
               "-boot", "order=c", "-rtc", "base=2024-02-29T12:00:00,clock=vm",
               "-serial", f"file:{serial}", "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    with qemu_log.open("wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL,
                                   stdout=log, stderr=subprocess.STDOUT)
        qmp = None
        try:
            qmp = QMP(qmp_path, process)
            guest = Guest(qmp, serial, process, directory)
            guest.wait_for(re.escape(PROMPT), seconds=90)
            check(qmp.command("query-status")["status"] == "running", "QEMU is not running")
            serial_text = serial.read_bytes().decode("utf-8", "replace")
            check("VGA text mode 80x25" in serial_text,
                  f"kernel did not report VGA text fallback in serial: {serial_text[-2000:]!r}")
            for expected in (
                    "[done] load memory", "[done] load interrupts",
                    "[done] load rtc", "[done] load fonts", "[done] load drivers",
                    "[done] load usb", "[done] load acpi",
                    "BOOT SELF-TEST: PASS (done=22 failed=0 skipped=0)"):
                check(expected in serial_text,
                      f"boot self-test line missing from serial: {expected!r}")
            rows = physical_vga(qmp, directory)
            console = "\n".join(text(r) for r in rows[1:])
            check("[done] load" not in console and "Boot Self-Test" not in console,
                  f"shell did not clear the boot self-test screen: {console!r}")
            check("DeltaOS Shell" in console,
                  f"shell banner missing after boot screen clear: {console!r}")
            left, clock = assert_status(rows[0], "boot")
            print("Booted VGA text fallback; row 0 and attributes verified", flush=True)

            until = deadline(15)
            while True:
                rows = physical_vga(qmp, directory)
                current_left, current_clock = assert_status(rows[0], "idle")
                check(current_left == left, "left status changed while idle")
                if current_clock != clock:
                    break
                if time.monotonic() >= until:
                    raise AssertionError("text-mode status clock did not tick")
                time.sleep(0.2 * SCALE)
            print("Text-mode clock ticks; left status is stable", flush=True)

            check(guest.type_command("clear") == b"", "clear emitted unexpected output")
            rows = physical_vga(qmp, directory)
            check(assert_status(rows[0], "clear")[0] == left, "clear damaged status row")
            check(re.match(r"^\[sda:/\] deltaos>$", text(rows[1]).rstrip()) is not None,
                  f"prompt with cwd not on first console row after clear: {text(rows[1])!r}")
            check(all(text(row).strip() == "" for row in rows[2:]),
                  "clear left stale text in console rows")

            # Echoing a key after clear demonstrates the console cursor follows
            # the prompt and does not point into the protected first row.
            guest.key("h")
            guest.wait_for(b"h")
            time.sleep(0.09 * SCALE)
            rows = physical_vga(qmp, directory)
            check(re.match(r"^\[sda:/\] deltaos> h$", text(rows[1]).rstrip()) is not None,
                  f"keyboard echo not at cursor after prompt: {text(rows[1])!r}")
            check(assert_status(rows[0], "key echo")[0] == left, "key echo damaged status row")
            # Complete the first help manually, then run three more. Together
            # they output well over 24 rows and must scroll the console.
            for ch in "elp":
                guest.key(ch)
                guest.wait_for(ch.encode())
                time.sleep(0.09 * SCALE)
            guest.key("ret")
            guest.wait_for(b"\n")
            first = guest.wait_for(re.escape(PROMPT), seconds=35)
            check(b"Available commands:\n" in first, f"help failed: {first!r}")
            time.sleep(0.09 * SCALE)
            for _ in range(3):
                output = guest.type_command("help")
                check(b"Available commands:\n" in output, f"help failed: {output!r}")
            # Identical help blocks are periodic modulo the console height;
            # run a short different command so the final screen must differ.
            output = guest.type_command("pwd")
            check(output.endswith(b"/\n"), f"pwd failed: {output!r}")
            time.sleep(0.09 * SCALE)
            rows = physical_vga(qmp, directory)
            check(assert_status(rows[0], "scroll")[0] == left, "scroll damaged status row")
            check(not re.match(r"^\[sda:/\] deltaos> h", text(rows[1])),
                  f"console did not scroll: row1={text(rows[1])!r}")
            check(any("deltaos>" in text(row) for row in rows[1:]), "prompt missing after scroll")
            check(qmp.command("query-status")["status"] == "running", "QEMU died after scroll")
            print("Clear, prompt/keyboard cursor position and scrolling preserve row 0", flush=True)

            output = guest.type_command("date '+%d %B %Y'")
            check(output == b"29 February 2024\n", f"quoted date: unexpected output {output!r}")
            check(assert_status(physical_vga(qmp, directory)[0], "quoted date")[0] == left,
                  "quoted date damaged status row")
            print("Quoted date format: 29 February 2024", flush=True)
        except Exception:
            if serial.exists():
                print(f"Serial tail: {serial.read_bytes()[-1500:]!r}", file=sys.stderr)
            log.flush()
            print(f"QEMU log: {qemu_log.read_text(errors='replace')[-2000:]}", file=sys.stderr)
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
        with tempfile.TemporaryDirectory(prefix="deltaos-text-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError,
            subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print("PASS: headless QEMU VGA text fallback")
    return 0


if __name__ == "__main__":
    sys.exit(main())
