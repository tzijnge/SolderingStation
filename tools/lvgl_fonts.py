#!/usr/bin/env python3
"""Generates the LVGL bitmap fonts of the display from LovyanGFX's own font data.

The screens used LovyanGFX's built-in fonts (Font7 digits, DejaVu72 'C',
Font4, Font2). To keep the look identical under LVGL, their glyph bitmaps are
converted 1:1 into LVGL fonts (1 bit per pixel, no compression, no
anti-aliasing): src/fonts/*.c. Run it again only when a font changes:

    py tools/lvgl_fonts.py

Needs the PlatformIO library folder of LovyanGFX (.pio/libdeps/..., exists
after a build) as source. The generated files are committed.

Layout of every glyph: the full LovyanGFX character cell (width x font height,
top-aligned), so text placed at a label's top-left lands exactly where
LovyanGFX's TL_DATUM put it. Exception: 'C' of the temperature font is the
DejaVu72 glyph, bottom-aligned with the digits (it sticks up 6 px above them).
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "src" / "fonts"


def find_lgfx() -> Path:
    for candidate in sorted((ROOT / ".pio" / "libdeps").glob("*/LovyanGFX/src/lgfx")):
        return candidate
    sys.exit("LovyanGFX not found in .pio/libdeps - build the project once first")


def preprocess(text: str) -> str:
    """Minimal #ifdef/#ifndef/#else/#endif handling, with the macros of the file itself defined."""
    defined = {name for name in re.findall(r"^\s*#define\s+(\w+)", text, re.M) if not name.endswith("_H_")}
    out, stack = [], []
    for line in text.splitlines():
        directive = re.match(r"\s*#\s*(ifdef|ifndef|else|endif)\b\s*(\w*)", line)
        if directive:
            kind, name = directive.groups()
            if kind in ("ifdef", "ifndef"):
                stack.append((name in defined) == (kind == "ifdef"))
            elif kind == "else":
                stack[-1] = not stack[-1]
            else:
                stack.pop()
        elif re.match(r"\s*#", line):
            continue
        elif all(stack):
            out.append(line)
    return "\n".join(out)


def parse_tables(text: str, prefix: str):
    """Returns ({char code: [bytes]}, [width table]) of a Font*.h file."""
    text = re.sub(r"//.*", "", preprocess(text))
    glyphs = {}
    for match in re.finditer(r"chr_%s_([0-9A-F]{2})\s*(?:\[\d*\])?\s*=\s*\{(.*?)\};" % prefix, text, re.S):
        glyphs[int(match.group(1), 16)] = [int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", match.group(2))]
    table = re.search(r"widtbl_%s\[\d+\]\s*=\s*\{(.*?)\};" % prefix, text, re.S).group(1)
    return glyphs, [int(v) for v in re.findall(r"\d+", table)]


def rle_to_rows(data, width, height):
    """8-bit RLE (bit 7 = foreground, low 7 bits = run length - 1), row-major."""
    pixels = []
    for run in data:
        pixels += [run >> 7] * ((run & 0x7F) + 1)
    pixels = pixels[: width * height]
    assert len(pixels) == width * height, (len(pixels), width, height)
    return [pixels[y * width : (y + 1) * width] for y in range(height)]


def bmp_to_rows(data, width, height):
    """Font16.h: one row = (width + 6) // 8 bytes, MSB left, the last column of the cell is blank."""
    stride = (width + 6) >> 3
    return [[(data[y * stride + (x >> 3)] >> (7 - (x & 7))) & 1 if x < width - 1 else 0 for x in range(width)]
            for y in range(height)]


def pack(rows):
    """Rows of 0/1 -> continuous bit stream, MSB first, no padding between rows."""
    bits = [b for row in rows for b in row]
    bits += [0] * (-len(bits) % 8)
    return [int("".join(map(str, bits[i : i + 8])), 2) for i in range(0, len(bits), 8)]


class Glyph:
    def __init__(self, code, rows, advance, ofs_x=0, ofs_y=0):
        self.code, self.rows, self.advance, self.ofs_x, self.ofs_y = code, rows, advance, ofs_x, ofs_y


def emit(name, glyphs, line_height, source):
    glyphs = sorted(glyphs, key=lambda g: g.code)
    bitmap, dscs, index = [], ['    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */'], 0
    for g in glyphs:
        box_h = len(g.rows)
        box_w = len(g.rows[0]) if box_h else 0
        data = pack(g.rows)
        dscs.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d} /* '%s' */"
                    % (index, g.advance * 16, box_w, box_h, g.ofs_x, g.ofs_y, chr(g.code).replace("\\", "\\\\")))
        bitmap += data
        index += len(data)

    # One cmap per run of consecutive character codes.
    cmaps, gid, i = [], 1, 0
    while i < len(glyphs):
        j = i
        while j + 1 < len(glyphs) and glyphs[j + 1].code == glyphs[j].code + 1:
            j += 1
        cmaps.append("    {\n        .range_start = %d, .range_length = %d, .glyph_id_start = %d,\n"
                     "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,"
                     " .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n    }" % (glyphs[i].code, j - i + 1, gid))
        gid += j - i + 1
        i = j + 1

    lines = []
    for k in range(0, len(bitmap), 16):
        lines.append("    " + ", ".join("0x%02x" % b for b in bitmap[k : k + 16]))
    text = f"""/* GENERATED by tools/lvgl_fonts.py from {source} - do not edit. */

#include "lvgl.h"

static const uint8_t glyph_bitmap[] = {{
{(","+chr(10)).join(lines)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{(","+chr(10)).join(dscs)}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
{(","+chr(10)).join(cmaps)}
}};

static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = {len(cmaps)},
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
}};

const lv_font_t {name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line_height},
    .base_line = 0,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -1,
    .underline_thickness = 1,
    .static_bitmap = 1,
    .dsc = &font_dsc,
    .fallback = NULL,
    .user_data = NULL,
}};
"""
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / (name + ".c")).write_text(text, newline="\n")
    print(f"{name}: {len(glyphs)} glyphs, {len(bitmap)} bytes of bitmap")


def main():
    lgfx = find_lgfx() / "Fonts"
    ascii_codes = range(0x20, 0x7F)

    # Temperature numbers: Font7 (7-segment digits and '-') plus the 'C' of DejaVu72, bottom-aligned.
    f7, w7 = parse_tables((lgfx / "Font7srle.h").read_text(), "f7s")
    glyphs = [Glyph(c, rle_to_rows(f7[c], w7[c - 0x20], 48), w7[c - 0x20]) for c in [0x2D] + list(range(0x30, 0x3A))]
    dejavu = (lgfx / "Custom" / "DejaVu72.h").read_text()
    table = re.search(r"DejaVu72Bitmaps\[\]\s*(?:PROGMEM)?\s*=\s*\{(.*?)\};", dejavu, re.S)
    bitmaps = [int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", re.sub(r"//.*|/\*.*?\*/", "", table.group(1), flags=re.S))]
    glyph = re.search(r"\{\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(-?\d+)\s*\},\s*//\s*0x43 'C'", dejavu)
    offset, width, height, advance, x_off, _ = map(int, glyph.groups())
    rows = []
    bits = offset * 8
    for _y in range(height):
        row = []
        for _x in range(width):
            row.append((bitmaps[bits >> 3] >> (7 - (bits & 7))) & 1)
            bits += 1
        rows.append(row)
    # The digit cell is 48 px tall, the 'C' 54: bottom-aligned, so the line is 54 px and the digits sit at its
    # bottom (the old code did the same: the 'C' sticks up 6 px above the digits).
    glyphs.append(Glyph(0x43, rows, advance, x_off, 0))
    emit("font_temperature", glyphs, 54, "LovyanGFX Font7 + DejaVu72")

    # The two text fonts: Font4 (26 px) and Font2 (16 px).
    f4, w4 = parse_tables((lgfx / "Font32rle.h").read_text(), "f32")
    emit("font_text_26", [Glyph(c, rle_to_rows(f4[c], w4[c - 0x20], 26), w4[c - 0x20]) for c in ascii_codes], 26,
         "LovyanGFX Font4")
    f2, w2 = parse_tables((lgfx / "Font16.h").read_text(), "f16")
    emit("font_text_16", [Glyph(c, bmp_to_rows(f2[c], w2[c - 0x20], 16), w2[c - 0x20]) for c in ascii_codes], 16,
         "LovyanGFX Font2")


if __name__ == "__main__":
    main()
