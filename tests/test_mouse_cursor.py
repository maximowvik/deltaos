#!/usr/bin/env python3
"""Host test for the SVG -> C cursor generator.

Checks that assets/cursors/default.svg regenerates the checked-in
drivers/video/mouse_cursor.h byte-for-byte and produces a usable bitmap
(24x24, visible outline and white fill, hotspot inside the icon).
Only Python's standard library is used.
"""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SVG = "assets/cursors/default.svg"
HEADER = ROOT / "drivers/video/mouse_cursor.h"
GENERATOR = ROOT / "tools/svg_to_cursor.py"


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def parse_matrix(text, name):
    match = re.search(
        rf"static const unsigned char {name}\[[^\]]+\]\[[^\]]+\] = \{{(.*?)\}};",
        text,
        re.S,
    )
    check(match is not None, f"missing {name} array")
    rows = []
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        rows.append([int(v) for v in re.findall(r"\d+", line)])
    return rows


def run():
    with tempfile.TemporaryDirectory(prefix="deltaos-cursor-") as tmp:
        out = Path(tmp) / "mouse_cursor.h"
        result = subprocess.run(
            [sys.executable, str(GENERATOR), SVG, str(out)],
            cwd=ROOT,
            check=True,
            capture_output=True,
            text=True,
        )
        check("generated" in result.stdout, f"generator output: {result.stdout!r}")
        generated = out.read_text(encoding="utf-8")
        checked_in = HEADER.read_text(encoding="utf-8")
        check(generated == checked_in,
              "drivers/video/mouse_cursor.h is stale; rerun tools/svg_to_cursor.py")

        header = checked_in
        width = int(re.search(r"#define MOUSE_CURSOR_WIDTH (\d+)", header).group(1))
        height = int(re.search(r"#define MOUSE_CURSOR_HEIGHT (\d+)", header).group(1))
        hx = int(re.search(r"#define MOUSE_CURSOR_HOTSPOT_X (\d+)", header).group(1))
        hy = int(re.search(r"#define MOUSE_CURSOR_HOTSPOT_Y (\d+)", header).group(1))
        check((width, height) == (24, 24), f"unexpected cursor size {width}x{height}")
        check(0 <= hx < width and 0 <= hy < height, "hotspot is outside the cursor")

        alpha = parse_matrix(header, "mouse_cursor_alpha")
        color = parse_matrix(header, "mouse_cursor_color")
        check(len(alpha) == height and all(len(r) == width for r in alpha),
              "alpha matrix has wrong shape")
        check(len(color) == height and all(len(r) == width for r in color),
              "color matrix has wrong shape")

        visible = sum(1 for row in alpha for v in row if v > 0)
        opaque = sum(1 for row in alpha for v in row if v == 255)
        check(visible >= 150 and opaque >= 100,
              f"cursor bitmap is too sparse: visible={visible}, opaque={opaque}")
        check(alpha[hy][hx] > 0, "hotspot pixel is transparent")
        check(any(c == 15 for row in color for c in row),
              "cursor has no white fill (palette index 15)")
        check(any(c == 0 for row in color for c in row),
              "cursor has no black outline (palette index 0)")
        svg = (ROOT / SVG).read_text(encoding="utf-8")
        check("#000000" in svg and "#ffffff" in svg,
              "source SVG must define black outline and white fill")
    print("PASS: SVG cursor generator and checked-in header", flush=True)


def main():
    try:
        run()
    except (AssertionError, OSError, subprocess.SubprocessError, ValueError,
            AttributeError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
