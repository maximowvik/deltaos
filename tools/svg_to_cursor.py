#!/usr/bin/env python3
"""Rasterize the DeltaOS SVG mouse pointer into a C header.

The kernel has no SVG decoder, so the vector source in assets/cursors/*.svg is
converted at development/build time.  The converter deliberately supports the
small subset used by the cursor artwork: <svg> dimensions/hotspot attributes and
filled <polygon> elements in document (painter's) order.  Rendering uses 4x4
supersampling, then maps the resulting straight-alpha pixels onto the standard
VGA palette indices used by the framebuffer console.

Usage:
    python3 tools/svg_to_cursor.py assets/cursors/default.svg \
        drivers/video/mouse_cursor.h
"""

import argparse
import math
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


SUPERSAMPLE = 4
MAX_CURSOR_SIZE = 64

# Standard VGA/xterm-256 grayscale entries used by the framebuffer palette in
# drivers/video/vga.c.  The cursor artwork itself is black/white, so grayscale
# is the only color range that needs exact palette mapping.
GRAYS = [(0, 0x00), (8, 0x55), (7, 0xAA)] + [
    (232 + i, 0x08 + 0x0A * i) for i in range(24)
] + [(15, 0xFF)]


def parse_color(value):
    if not value:
        return None
    value = value.strip().lower()
    names = {
        "black": (0, 0, 0),
        "white": (255, 255, 255),
        "transparent": None,
        "none": None,
    }
    if value in names:
        return names[value]
    if not value.startswith("#"):
        raise ValueError(f"unsupported color {value!r}")
    digits = value[1:]
    if len(digits) == 3:
        digits = "".join(ch * 2 for ch in digits)
    if len(digits) != 6:
        raise ValueError(f"unsupported color {value!r}")
    return tuple(int(digits[i:i + 2], 16) for i in (0, 2, 4))


def parse_points(value):
    nums = []
    for chunk in value.replace(",", " ").split():
        try:
            nums.append(float(chunk))
        except ValueError as exc:
            raise ValueError(f"bad polygon point {chunk!r}") from exc
    if len(nums) < 6 or len(nums) % 2:
        raise ValueError(f"polygon needs at least 3 points: {value!r}")
    return [(nums[i], nums[i + 1]) for i in range(0, len(nums), 2)]


def point_in_polygon(px, py, points):
    inside = False
    j = len(points) - 1
    for i, (xi, yi) in enumerate(points):
        xj, yj = points[j]
        if ((yi > py) != (yj > py)) and (
            px < (xj - xi) * (py - yi) / ((yj - yi) or 1e-30) + xi
        ):
            inside = not inside
        j = i
    return inside


def parse_hex_number(text, default=0):
    if text is None:
        return default
    text = text.strip()
    if text.endswith("px"):
        text = text[:-2]
    return int(float(text))


def load_svg(path):
    root = ET.parse(path).getroot()
    if root.tag.rsplit("}", 1)[-1] != "svg":
        raise ValueError("root element is not <svg>")
    view_box = root.attrib.get("viewBox")
    if view_box:
        parts = [float(p) for p in view_box.replace(",", " ").split()]
        if len(parts) != 4:
            raise ValueError(f"bad viewBox {view_box!r}")
        width = max(1, int(round(parts[2])))
        height = max(1, int(round(parts[3])))
    else:
        width = parse_hex_number(root.attrib.get("width"), 0)
        height = parse_hex_number(root.attrib.get("height"), 0)
    if not (1 <= width <= MAX_CURSOR_SIZE and 1 <= height <= MAX_CURSOR_SIZE):
        raise ValueError(f"cursor size {width}x{height} is unsupported")
    hotspot_x = int(root.attrib.get("data-hotspot-x", "0"))
    hotspot_y = int(root.attrib.get("data-hotspot-y", "0"))
    if not (0 <= hotspot_x < width and 0 <= hotspot_y < height):
        raise ValueError("hotspot lies outside the cursor bitmap")

    polygons = []
    for elem in root.iter():
        tag = elem.tag.rsplit("}", 1)[-1]
        if tag in ("svg", "title", "desc", "defs", "metadata"):
            continue
        if tag != "polygon":
            raise ValueError(f"unsupported SVG element <{tag}>")
        fill = parse_color(elem.attrib.get("fill", "#000000"))
        if fill is None:
            continue
        points = parse_points(elem.attrib.get("points", ""))
        polygons.append((points, fill))
    if not polygons:
        raise ValueError("SVG contains no filled polygons")
    return width, height, hotspot_x, hotspot_y, polygons


def nearest_gray_index(r, g, b):
    gray = int(round((r + g + b) / 3.0))
    best_index = 15
    best_distance = 1 << 30
    for index, value in GRAYS:
        distance = abs(gray - value)
        if distance < best_distance:
            best_distance = distance
            best_index = index
    return best_index


def render(width, height, polygons):
    alpha_rows = []
    color_rows = []
    inv = 1.0 / SUPERSAMPLE
    samples = SUPERSAMPLE * SUPERSAMPLE
    for y in range(height):
        alpha_row = []
        color_row = []
        for x in range(width):
            sum_r = sum_g = sum_b = 0
            covered = 0
            for sy in range(SUPERSAMPLE):
                py = y + (sy + 0.5) * inv
                for sx in range(SUPERSAMPLE):
                    px = x + (sx + 0.5) * inv
                    chosen = None
                    for points, fill in polygons:
                        if point_in_polygon(px, py, points):
                            chosen = fill
                    if chosen is not None:
                        covered += 1
                        sum_r += chosen[0]
                        sum_g += chosen[1]
                        sum_b += chosen[2]
            if covered == 0:
                alpha_row.append(0)
                color_row.append(0)
            else:
                r = sum_r / covered
                g = sum_g / covered
                b = sum_b / covered
                alpha_row.append(int(round(255.0 * covered / samples)))
                color_row.append(nearest_gray_index(r, g, b))
        alpha_rows.append(alpha_row)
        color_rows.append(color_row)
    return alpha_rows, color_rows


def format_array(name, rows):
    lines = [f"static const unsigned char {name}[MOUSE_CURSOR_HEIGHT][MOUSE_CURSOR_WIDTH] = {{"]
    for row in rows:
        values = ", ".join(f"{v:3d}" for v in row)
        lines.append(f"    {{{values}}},")
    lines.append("};")
    return "\n".join(lines)


def emit_header(source_name, width, height, hotspot_x, hotspot_y, alpha, color):
    return (
        f"/* Generated by tools/svg_to_cursor.py from {source_name}. Do not edit. */\n"
        "#ifndef DELTA_MOUSE_CURSOR_H\n"
        "#define DELTA_MOUSE_CURSOR_H\n\n"
        f"#define MOUSE_CURSOR_WIDTH {width}\n"
        f"#define MOUSE_CURSOR_HEIGHT {height}\n"
        f"#define MOUSE_CURSOR_HOTSPOT_X {hotspot_x}\n"
        f"#define MOUSE_CURSOR_HOTSPOT_Y {hotspot_y}\n\n"
        "/* Straight alpha mask and VGA-palette color index per pixel. */\n"
        + format_array("mouse_cursor_alpha", alpha)
        + "\n\n"
        + format_array("mouse_cursor_color", color)
        + "\n\n#endif /* DELTA_MOUSE_CURSOR_H */\n"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("svg", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        width, height, hx, hy, polygons = load_svg(args.svg)
        alpha, color = render(width, height, polygons)
        source_name = args.svg.as_posix()
        output = emit_header(source_name, width, height, hx, hy, alpha, color)
    except (OSError, ValueError, ET.ParseError) as exc:
        print(f"svg_to_cursor: {exc}", file=sys.stderr)
        return 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(output, encoding="utf-8")
    opaque = sum(1 for row in alpha for v in row if v == 255)
    visible = sum(1 for row in alpha for v in row if v > 0)
    print(f"generated {args.output}: {width}x{height}, hotspot={hx},{hy}, "
          f"{visible} visible pixels ({opaque} opaque)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
