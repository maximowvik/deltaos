#!/usr/bin/env python3
"""Exercise FAT32 boot with fragmented files and an extended root in QEMU."""

import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_status_qemu import ROOT, QEMU, SCALE, Guest, check

SECTOR = 512
EOC = 0x0FFFFFFF


class Fat32Fixture:
    def __init__(self, image):
        self.image = image
        self.part = struct.unpack("<I", self.read(446 + 8, 4))[0] * SECTOR
        bpb = self.read(self.part, SECTOR)
        sector_size, cluster_size, reserved, self.fats = struct.unpack_from("<HBHB", bpb, 11)
        check((sector_size, cluster_size) == (SECTOR, 1), "fixture expects 512-byte clusters")
        self.fat_size = struct.unpack_from("<I", bpb, 36)[0] * SECTOR
        self.fat_start = self.part + reserved * SECTOR
        self.data_start = self.fat_start + self.fats * self.fat_size
        self.root = struct.unpack_from("<I", bpb, 44)[0]

    def read(self, offset, size):
        self.image.seek(offset)
        return self.image.read(size)

    def write(self, offset, data):
        self.image.seek(offset)
        self.image.write(data)

    def cluster(self, number):
        return self.data_start + (number - 2) * SECTOR

    def fat(self, number):
        return struct.unpack("<I", self.read(self.fat_start + number * 4, 4))[0] & EOC

    def set_fat(self, number, value):
        for copy in range(self.fats):
            self.write(self.fat_start + copy * self.fat_size + number * 4,
                       struct.pack("<I", value))

    def move_head(self, entry, target):
        high = struct.unpack_from("<H", entry, 20)[0]
        low = struct.unpack_from("<H", entry, 26)[0]
        first = (high << 16) | low
        following = self.fat(first)
        check(2 <= following < 0x0FFFFFF0 and self.fat(target) == 0,
              "fixture needs a multi-cluster file and a free target cluster")
        self.write(self.cluster(target), self.read(self.cluster(first), SECTOR))
        self.write(self.cluster(first), b"\0" * SECTOR)
        self.set_fat(target, following)
        self.set_fat(first, 0)
        entry = bytearray(entry)
        struct.pack_into("<H", entry, 20, target >> 16)
        struct.pack_into("<H", entry, 26, target & 0xFFFF)
        return entry

    def fragment(self, root_tail, boot_head, kernel_head):
        root_data = bytearray(self.read(self.cluster(self.root), SECTOR))
        system_off = None
        for off in range(0, SECTOR, 32):
            if root_data[off:off + 11] == b"SYSTEM     ":
                system_off = off
                break
        check(system_off is not None, "SYSTEM directory entry is missing in root")
        system_entry = bytes(root_data[system_off:system_off + 32])
        sys_cluster = ((struct.unpack_from("<H", system_entry, 20)[0] << 16) |
                       struct.unpack_from("<H", system_entry, 26)[0])
        sys_data = bytearray(self.read(self.cluster(sys_cluster), SECTOR))
        boot_dir_entry = None
        kernel_off = None
        for off in range(0, SECTOR, 32):
            name = sys_data[off:off + 11]
            if name == b"BOOT       ":
                boot_dir_entry = bytes(sys_data[off:off + 32])
            elif name == b"KERNEL  BIN":
                kernel_off = off
        check(boot_dir_entry is not None, "SYSTEM/BOOT directory entry is missing")
        check(kernel_off is not None, "KERNEL.BIN entry is missing in SYSTEM")
        boot_dir_cluster = ((struct.unpack_from("<H", boot_dir_entry, 20)[0] << 16) |
                            struct.unpack_from("<H", boot_dir_entry, 26)[0])
        boot_dir_data = bytearray(self.read(self.cluster(boot_dir_cluster), SECTOR))
        boot_off = None
        for off in range(0, SECTOR, 32):
            if boot_dir_data[off:off + 11] == b"BOOT    BIN":
                boot_off = off
                break
        check(boot_off is not None, "BOOT.BIN entry is missing in SYSTEM/BOOT")
        boot = self.move_head(bytes(boot_dir_data[boot_off:boot_off + 32]), boot_head)
        boot_dir_data[boot_off:boot_off + 32] = boot
        self.write(self.cluster(boot_dir_cluster), bytes(boot_dir_data))
        kernel = self.move_head(bytes(sys_data[kernel_off:kernel_off + 32]), kernel_head)
        check(self.fat(root_tail) == 0, "root tail cluster is not free")
        # У SYSTEM один кластер: переносим каталог в удалённый кластер,
        # чтобы загрузчик прошёл цепочку каталогов и затем цепочки файлов.
        self.set_fat(root_tail, EOC)
        self.set_fat(sys_cluster, 0)
        self.write(self.cluster(root_tail), (boot_dir_entry + kernel).ljust(SECTOR, b"\0"))
        system_entry = bytearray(system_entry)
        struct.pack_into("<H", system_entry, 20, root_tail >> 16)
        struct.pack_into("<H", system_entry, 26, root_tail & 0xFFFF)
        root_data[system_off:system_off + 32] = system_entry
        self.write(self.cluster(self.root), bytes(root_data))

def boot_expect(disk, directory, marker):
    debug = directory / "debug.log"
    debug.unlink(missing_ok=True)
    command = [QEMU, "-machine", "pc,accel=tcg", "-m", "256", "-display", "none",
               "-monitor", "none", "-serial", "none", "-no-reboot", "-snapshot",
               "-drive", f"file={disk},format=raw,if=ide,index=0", "-boot", "order=c",
               "-debugcon", f"file:{debug}"]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL) as process:
        try:
            Guest(None, debug, process, directory).wait_for(re.escape(marker), seconds=20)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
    print(f"PASS: {marker.decode()}", flush=True)


def run(directory):
    build = directory / "build"
    subprocess.run(["make", f"BUILD_DIR={build}", "all"], cwd=ROOT, check=True,
                   timeout=180 * SCALE)
    disk = build / "simple_disk.img"
    # The marker code, not just padding, is beyond the first 64 KiB of the
    # kernel load buffer. It is only reachable if the loader advances segments.
    probe = directory / "probe.asm"
    probe.write_text("""BITS 32
    jmp tail
    times 0x10000 - ($ - $$) db 0
    tail:
    cld
    mov ax, 0x10
    mov ds, ax
    mov esi, 0x10000 + message - $$
    mov ecx, end - message
    mov dx, 0xE9
    rep outsb
    cli
    hlt
    message db 'Fragmented FAT32 kernel loaded past 64 KiB'
    end:
""", encoding="ascii")
    binary = directory / "probe.bin"
    subprocess.run(["nasm", "-f", "bin", str(probe), "-o", str(binary)], check=True)
    with disk.open("rb") as image:
        volume = f"{disk}@@{Fat32Fixture(image).part}"
    subprocess.run(["mattrib", "-r", "-i", volume, "::system/KERNEL.BIN"], check=True)
    subprocess.run(["mcopy", "-o", "-i", volume, str(binary), "::system/KERNEL.BIN"], check=True)

    # Clusters and their absolute sector numbers are above 16-bit range.
    root_tail, boot_head, kernel_head = 65536, 65538, 65540
    with disk.open("r+b") as image:
        Fat32Fixture(image).fragment(root_tail, boot_head, kernel_head)
    boot_expect(disk, directory, b"Fragmented FAT32 kernel loaded past 64 KiB")

    with disk.open("r+b") as image:
        fixture = Fat32Fixture(image)
        fixture.write(fixture.cluster(root_tail), b"\xe5")  # hide BOOT.BIN
    boot_expect(disk, directory, b"FAT32: cannot load BOOT.BIN")

    with disk.open("r+b") as image:
        fixture = Fat32Fixture(image)
        fixture.write(fixture.cluster(root_tail), b"B")
        fixture.set_fat(kernel_head, EOC)  # kernel chain ends before its recorded size
    boot_expect(disk, directory, b"FAT32: cannot load KERNEL.BIN")


def main():
    temp_base = os.environ.get("TMPDIR")
    if temp_base is None and Path("/tmp/opencode").is_dir():
        temp_base = "/tmp/opencode"
    try:
        with tempfile.TemporaryDirectory(prefix="deltaos-fat32-", dir=temp_base) as tmp:
            run(Path(tmp))
    except (AssertionError, OSError, RuntimeError, TimeoutError, subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
