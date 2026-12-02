#!/usr/bin/env python3
"""Embed the presenter's bitmap glyphs as a C++ source array.

Run from anywhere:

    python src/presenter/fonts/embed_glyphs.py [--preview out.ppm]

The source face is ``JetBrainsMono-Regular-Subset.ttf`` in this directory: the
Latin-1 subset of JetBrains Mono Regular copied unchanged from the krdbg tree,
which records its own origin (JetBrains Mono 2.304, SIL Open Font License 1.1,
``OFL-JetBrainsMono.txt``).  This script rasterises printable ASCII (U+0020 to
U+007E) into an 8x16 cell and writes ``src/presenter/glyphs.cpp``.  The output
is committed, so a normal CMake build needs neither Python nor fontTools.

The rasteriser is deliberately self-contained: a TrueType outline reader (cmap
format 4 and 12, loca, glyf, simple and compound glyphs, hmtx) plus a
supersampled non-zero-winding scan converter.  Nothing outside the Python 3
standard library is used.

The cell geometry is fixed by the package: an 8x16 cell, the 640x480 frame of
the shared display's default 80x30 grid.  Horizontal scale maps the monospaced
advance width onto the full 8-pixel cell; the vertical placement is centred on
the set's own bounding box, so the bitmap is independent of the face's
hinting or line metrics.

Regenerating is a review event: the committed bitmap is the package's font and
the golden screenshot covers it.  Re-run with ``--preview`` to inspect the
result before replacing it.
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
PACKAGE = HERE.parent
OUT_CPP = PACKAGE / "glyphs.cpp"

CELL_WIDTH = 8
CELL_HEIGHT = 16
FIRST_CODE = 32
LAST_CODE = 126
SUPERSAMPLE = 4


def u16(data: bytes, offset: int) -> int:
    return struct.unpack_from(">H", data, offset)[0]


def s16(data: bytes, offset: int) -> int:
    return struct.unpack_from(">h", data, offset)[0]


def u32(data: bytes, offset: int) -> int:
    return struct.unpack_from(">I", data, offset)[0]


class Font:
    def __init__(self, data: bytes) -> None:
        self.data = data
        num_tables = u16(data, 4)
        self.tables: dict[str, tuple[int, int]] = {}
        for index in range(num_tables):
            record = 12 + 16 * index
            tag = data[record : record + 4].decode("latin-1")
            self.tables[tag] = (u32(data, record + 8), u32(data, record + 12))
        self.upem = u16(self.table("head"), 18)
        self.loc_format = s16(self.table("head"), 50)
        self.num_glyphs = u16(self.table("maxp"), 4)
        self.num_hmetrics = u16(self.table("hhea"), 34)
        self.ascent = s16(self.table("hhea"), 4)
        self.descent = s16(self.table("hhea"), 6)
        self.loca = self._read_loca()
        self.cmap = self._read_cmap()
        self.advances = self._read_hmtx()

    def table(self, tag: str) -> bytes:
        offset, length = self.tables[tag]
        return self.data[offset : offset + length]

    def _read_loca(self) -> list[int]:
        loca = self.table("loca")
        if self.loc_format == 0:
            return [u16(loca, 2 * index) * 2 for index in range(self.num_glyphs + 1)]
        return [u32(loca, 4 * index) for index in range(self.num_glyphs + 1)]

    def _read_cmap(self) -> dict[int, int]:
        cmap = self.table("cmap")
        count = u16(cmap, 2)
        chosen: tuple[int, int] | None = None
        for index in range(count):
            platform = u16(cmap, 4 + 8 * index)
            encoding = u16(cmap, 6 + 8 * index)
            offset = u32(cmap, 8 + 8 * index)
            format_number = u16(cmap, offset)
            if format_number == 12:
                chosen = (offset, 12)
                break
            if format_number == 4 and chosen is None:
                chosen = (offset, 4)
            if format_number == 0 and chosen is None:
                chosen = (offset, 0)
            _ = platform, encoding
        if chosen is None:
            raise SystemExit("the font has no usable cmap subtable")
        offset, format_number = chosen
        mapping: dict[int, int] = {}
        if format_number == 0:
            for code in range(256):
                mapping[code] = cmap[offset + 6 + code]
        elif format_number == 4:
            segments = u16(cmap, offset + 6) // 2
            ends = [u16(cmap, offset + 14 + 2 * index) for index in range(segments)]
            starts = [
                u16(cmap, offset + 16 + 2 * segments + 2 * index)
                for index in range(segments)
            ]
            deltas = [
                s16(cmap, offset + 16 + 4 * segments + 2 * index)
                for index in range(segments)
            ]
            range_offsets_address = offset + 16 + 6 * segments
            range_offsets = [
                u16(cmap, range_offsets_address + 2 * index)
                for index in range(segments)
            ]
            for index in range(segments):
                start = starts[index]
                end = ends[index]
                if start == 0xFFFF:
                    continue
                for code in range(start, min(end, 0xFFFF) + 1):
                    if range_offsets[index] == 0:
                        glyph = (code + deltas[index]) & 0xFFFF
                    else:
                        address = (
                            range_offsets_address
                            + 2 * index
                            + range_offsets[index]
                            + 2 * (code - start)
                        )
                        glyph = u16(cmap, address)
                        if glyph != 0:
                            glyph = (glyph + deltas[index]) & 0xFFFF
                    if glyph != 0:
                        mapping[code] = glyph
        else:
            groups = u32(cmap, offset + 12)
            for index in range(groups):
                group = offset + 16 + 12 * index
                start = u32(cmap, group)
                end = u32(cmap, group + 4)
                glyph_start = u32(cmap, group + 8)
                for code in range(start, min(end, 0x10FFFF) + 1):
                    mapping[code] = glyph_start + (code - start)
        return mapping

    def _read_hmtx(self) -> list[int]:
        hmtx = self.table("hmtx")
        advances = []
        for index in range(self.num_glyphs):
            if index < self.num_hmetrics:
                advances.append(u16(hmtx, 4 * index))
            else:
                advances.append(advances[-1])
        return advances

    def advance(self, glyph: int) -> int:
        return self.advances[glyph]

    def outline(self, glyph: int) -> list[list[tuple[float, float]]]:
        """Returns the glyph's contours as closed lists of (x, y) points."""
        if glyph < 0 or glyph >= self.num_glyphs:
            return []
        start = self.loca[glyph]
        end = self.loca[glyph + 1]
        if start == end:
            return []
        return self._parse_glyph(start, 0)

    def _parse_glyph(self, offset: int, depth: int) -> list[list[tuple[float, float]]]:
        data = self.data
        glyf = self.tables["glyf"][0]
        base = glyf + offset
        contours = s16(data, base)
        if contours >= 0:
            return self._parse_simple(base, contours)
        if depth > 4:
            raise SystemExit("compound glyph nesting is too deep")
        return self._parse_compound(base, depth)

    def _parse_simple(self, base: int, contours: int) -> list[list[tuple[float, float]]]:
        data = self.data
        contours = max(0, contours)
        end_points = [u16(data, base + 10 + 2 * index) for index in range(contours)]
        if contours == 0:
            return []
        position = base + 10 + 2 * contours
        instruction_length = u16(data, position)
        position += 2 + instruction_length
        point_count = end_points[-1] + 1
        flags: list[int] = []
        while len(flags) < point_count:
            flag = data[position]
            position += 1
            flags.append(flag)
            if flag & 0x08:
                repeat = data[position]
                position += 1
                flags.extend([flag] * repeat)
        flags = flags[:point_count]
        coordinates: list[tuple[int, int]] = []
        x = 0
        for flag in flags:
            if flag & 0x02:
                delta = data[position]
                position += 1
                if not flag & 0x10:
                    delta = -delta
            elif flag & 0x10:
                delta = 0
            else:
                delta = s16(data, position)
                position += 2
            x += delta
            coordinates.append((x, 0))
        y = 0
        adjusted: list[tuple[int, int]] = []
        for index, flag in enumerate(flags):
            if flag & 0x04:
                delta = data[position]
                position += 1
                if not flag & 0x20:
                    delta = -delta
            elif flag & 0x20:
                delta = 0
            else:
                delta = s16(data, position)
                position += 2
            y += delta
            adjusted.append((coordinates[index][0], y))
        points = [
            (float(px), float(py), bool(flag & 0x01))
            for (px, py), flag in zip(adjusted, flags)
        ]
        result = []
        first = 0
        for end in end_points:
            result.append(_flatten_contour(points[first : end + 1]))
            first = end + 1
        return result

    def _parse_compound(self, base: int, depth: int) -> list[list[tuple[float, float]]]:
        data = self.data
        position = base + 10
        contours: list[list[tuple[float, float]]] = []
        while True:
            flags = u16(data, position)
            position += 2
            glyph = u16(data, position)
            position += 2
            if flags & 0x0001:
                argument1 = s16(data, position)
                argument2 = s16(data, position + 2)
                position += 4
            else:
                argument1 = struct.unpack_from(">b", data, position)[0]
                argument2 = struct.unpack_from(">b", data, position + 1)[0]
                position += 2
            dx = 0.0
            dy = 0.0
            if flags & 0x0002:
                dx = float(argument1)
                dy = float(argument2)
            # A point-matching compound placement is rare in Latin subsets; treat
            # the arguments as offsets rather than failing the whole set.
            xx = yy = 1.0
            xy = yx = 0.0
            if flags & 0x0008:
                xx = yy = s16(data, position) / 16384.0
                position += 2
            elif flags & 0x0040:
                xx = s16(data, position) / 16384.0
                yy = s16(data, position + 2) / 16384.0
                position += 4
            elif flags & 0x0080:
                xx = s16(data, position) / 16384.0
                xy = s16(data, position + 2) / 16384.0
                yx = s16(data, position + 4) / 16384.0
                yy = s16(data, position + 6) / 16384.0
                position += 8
            for contour in self._parse_glyph(self.loca[glyph], depth + 1):
                contours.append(
                    [
                        (xx * x + xy * y + dx, yx * x + yy * y + dy)
                        for x, y in contour
                    ]
                )
            if not flags & 0x0020:
                break
        return contours


def _flatten_contour(points: list[tuple[float, float, bool]]) -> list[tuple[float, float]]:
    """Turns one TrueType contour into a closed polyline."""
    if not points:
        return []
    count = len(points)
    first_on = next((index for index in range(count) if points[index][2]), None)
    if first_on is None:
        # All points off-curve: start at the implied on-curve midpoint.
        x0 = (points[-1][0] + points[0][0]) / 2.0
        y0 = (points[-1][1] + points[0][1]) / 2.0
        start = (x0, y0)
        first_on = 0
    else:
        start = (points[first_on][0], points[first_on][1])
    polyline = [start]
    current = start
    index = first_on
    consumed = 0
    while consumed < count:
        i = (index + 1) % count
        point = points[i]
        if point[2]:
            polyline.append((point[0], point[1]))
            current = (point[0], point[1])
            index = i
            consumed += 1
            continue
        i2 = (i + 1) % count
        following = points[i2]
        if following[2]:
            polyline.extend(_quadratic(current, point, following))
            current = (following[0], following[1])
            index = i2
            consumed += 2
        else:
            midpoint = ((point[0] + following[0]) / 2.0, (point[1] + following[1]) / 2.0)
            polyline.extend(_quadratic(current, point, midpoint))
            current = midpoint
            index = i
            consumed += 1
    return polyline


def _quadratic(start, control, end) -> list[tuple[float, float]]:
    length = _distance(start, control) + _distance(control, end)
    steps = max(1, min(64, int(length / 12.0) + 1))
    points = []
    for step in range(1, steps + 1):
        t = step / steps
        u = 1.0 - t
        points.append(
            (
                u * u * start[0] + 2.0 * u * t * control[0] + t * t * end[0],
                u * u * start[1] + 2.0 * u * t * control[1] + t * t * end[1],
            )
        )
    return points


def _distance(a, b) -> float:
    return ((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5


def _inside(contours, x: float, y: float) -> bool:
    """Non-zero winding test in font units."""
    winding = 0
    for contour in contours:
        count = len(contour)
        for index in range(count):
            x0, y0 = contour[index]
            x1, y1 = contour[(index + 1) % count]
            if y0 <= y:
                if y1 > y and (x1 - x0) * (y - y0) - (x - x0) * (y1 - y0) > 0:
                    winding += 1
            elif y1 <= y and (x1 - x0) * (y - y0) - (x - x0) * (y1 - y0) < 0:
                winding -= 1
    return winding != 0


def rasterise(font: Font, code: int, scale: float, baseline: int) -> list[int]:
    glyph = font.cmap.get(code, 0)
    contours = font.outline(glyph)
    coverage = [0] * (CELL_WIDTH * CELL_HEIGHT)
    if not contours:
        return coverage
    step = 1.0 / SUPERSAMPLE
    for py in range(CELL_HEIGHT):
        for px in range(CELL_WIDTH):
            hits = 0
            for sy in range(SUPERSAMPLE):
                y = (baseline - (py + (sy + 0.5) * step)) / scale
                for sx in range(SUPERSAMPLE):
                    x = (px + (sx + 0.5) * step) / scale
                    if _inside(contours, x, y):
                        hits += 1
            coverage[py * CELL_WIDTH + px] = round(255 * hits / (SUPERSAMPLE**2))
    return coverage


def set_extent(font: Font, scale: float) -> tuple[float, float]:
    low = None
    high = None
    for code in range(FIRST_CODE, LAST_CODE + 1):
        glyph = font.cmap.get(code, 0)
        contours = font.outline(glyph)
        for contour in contours:
            for _, y in contour:
                low = y if low is None else min(low, y)
                high = y if high is None else max(high, y)
    if low is None or high is None:
        return (-font.descent, font.ascent)
    return (low, high)


def baseline_row(font: Font, scale: float) -> int:
    low, high = set_extent(font, scale)
    # Cell rows run downward; font y runs upward. Centre the set's ink.
    top = high * scale
    bottom = -low * scale
    available = CELL_HEIGHT - (top + bottom)
    return int(round(top + available / 2.0))


def build_bitmap(font: Font) -> tuple[list[list[int]], int, float]:
    reference = font.cmap.get(ord("M"), 0)
    advance = font.advance(reference)
    scale = CELL_WIDTH / advance
    baseline = baseline_row(font, scale)
    glyphs = [rasterise(font, code, scale, baseline) for code in range(FIRST_CODE, LAST_CODE + 1)]
    return glyphs, baseline, scale


def write_preview(glyphs: list[list[int]], path: Path, scale: int = 4) -> None:
    columns = 16
    rows = (len(glyphs) + columns - 1) // columns
    width = CELL_WIDTH * columns * scale
    height = CELL_HEIGHT * rows * scale
    pixels = bytearray([0x20] * (width * height * 3))
    for index, coverage in enumerate(glyphs):
        cell_x = (index % columns) * CELL_WIDTH * scale
        cell_y = (index // columns) * CELL_HEIGHT * scale
        for py in range(CELL_HEIGHT):
            for px in range(CELL_WIDTH):
                value = coverage[py * CELL_WIDTH + px]
                for dy in range(scale):
                    for dx in range(scale):
                        offset = ((cell_y + py * scale + dy) * width + cell_x + px * scale + dx) * 3
                        pixels[offset] = pixels[offset + 1] = pixels[offset + 2] = value
    path.write_bytes(f"P6\n{width} {height}\n255\n".encode() + bytes(pixels))


def write_cpp(glyphs: list[list[int]], path: Path, baseline: int, scale: float) -> None:
    lines = [
        "// Generated by src/presenter/fonts/embed_glyphs.py; do not edit by hand.",
        "//",
        "// 8x16 grayscale coverage for printable ASCII, rasterised from",
        "// fonts/JetBrainsMono-Regular-Subset.ttf (JetBrains Mono Regular,",
        "// SIL Open Font License 1.1; see fonts/README.md).  One byte per pixel,",
        "// row-major, 0 = background and 255 = full ink; the cell width is the face's",
        f"// monospaced advance at scale {scale:.6f} px per font unit, baseline row {baseline}.",
        '#include "glyphs.h"',
        "",
        "namespace krcm::presenter::detail {",
        "",
        f"const std::uint8_t kGlyphBitmaps[kGlyphBitmapBytes] = {{",
    ]
    for index, coverage in enumerate(glyphs):
        code = FIRST_CODE + index
        lines.append(f"    // U+{code:04X} {chr(code)!r}")
        for row in range(CELL_HEIGHT):
            chunk = coverage[row * CELL_WIDTH : (row + 1) * CELL_WIDTH]
            lines.append("    " + ", ".join(f"0x{byte:02X}" for byte in chunk) + ",")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace krcm::presenter::detail")
    lines.append("")
    path.write_text("\n".join(lines), encoding="utf-8", newline="\n")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preview", type=Path, default=None,
                        help="write a scaled PGM preview of the bitmap")
    parser.add_argument("--font", type=Path, default=HERE / "JetBrainsMono-Regular-Subset.ttf")
    args = parser.parse_args(argv)
    font = Font(args.font.read_bytes())
    glyphs, baseline, scale = build_bitmap(font)
    if args.preview is not None:
        write_preview(glyphs, args.preview)
    write_cpp(glyphs, OUT_CPP, baseline, scale)
    print(f"wrote {OUT_CPP} ({len(glyphs)} glyphs, baseline row {baseline})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
