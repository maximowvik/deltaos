#!/usr/bin/env python3
"""Host test for TODO 2.3.1: canonical /drivers/ directory structure."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

CANONICAL_DIRS = ("input", "block", "net", "gpu", "audio", "usb", "virt", "chipset")

LEGACY_FILES = (
    "drivers/input/keyboard/ps2.c",
    "drivers/input/keyboard/keyboard.c",
    "drivers/input/mouse/ps2_mouse.c",
    "drivers/usb/uhci.c",
    "drivers/usb/usb_keyboard.c",
    "drivers/storage/ata.c",
    "drivers/storage/ahci.c",
    "drivers/storage/floppy.c",
    "drivers/video/vga.c",
    "drivers/video/vga.h",
)

LEGACY_MAPPING = {
    "block": "drivers/storage/",
    "gpu": "drivers/video/",
}

checks = 0
failures = []


def check(condition, message):
    global checks
    checks += 1
    if not condition:
        failures.append(message)


def read_text(path):
    return path.read_text(encoding="utf-8")


def main():
    drivers = ROOT / "drivers"
    root_readme = drivers / "README.md"
    check(root_readme.is_file(), "drivers/README.md отсутствует")
    root_text = read_text(root_readme) if root_readme.is_file() else ""

    for name in CANONICAL_DIRS:
        directory = drivers / name
        readme = directory / "README.md"
        check(directory.is_dir(), f"drivers/{name}/ отсутствует")
        check(readme.is_file(), f"drivers/{name}/README.md отсутствует")
        readme_text = read_text(readme) if readme.is_file() else ""
        check(bool(readme_text.strip()), f"drivers/{name}/README.md пуст")
        check(
            f"drivers/{name}/" in readme_text,
            f"drivers/{name}/README.md не указывает путь drivers/{name}/",
        )
        check(
            f"drivers/{name}/" in root_text,
            f"drivers/README.md не описывает каталог drivers/{name}/",
        )

    for rel in LEGACY_FILES:
        path = ROOT / rel
        check(path.is_file(), f"существующий файл драйвера отсутствует: {rel}")
        check(
            path.is_file() and path.stat().st_size > 0,
            f"существующий файл драйвера пуст: {rel}",
        )

    for name, legacy in LEGACY_MAPPING.items():
        legacy_dir = ROOT / legacy.rstrip("/")
        check(legacy_dir.is_dir(), f"legacy-каталог отсутствует: {legacy}")
        readme = drivers / name / "README.md"
        readme_text = read_text(readme) if readme.is_file() else ""
        check(
            legacy in readme_text,
            f"drivers/{name}/README.md не фиксирует legacy-путь {legacy}",
        )

    if failures:
        print("FAIL: структура drivers/ не соответствует пункту 2.3.1:")
        for failure in failures:
            print(f"  - {failure}")
        return 1

    print(
        f"PASS: {checks} checks (канонические каталоги drivers, README и "
        "существующие драйверы)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
