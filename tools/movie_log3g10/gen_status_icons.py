#!/usr/bin/env python3
"""Generate status_icons.h with 36x36 LCD badges (HLG/NLG/3G0/SLG/FLG) and 72x36 menu value masks."""
from __future__ import annotations

import io
from pathlib import Path
import re
from PIL import Image, ImageDraw, ImageFont

# 6-row logical glyphs (scaled 2x vertically to 12px, 2px strokes horizontally)
# Widths: 7..8px per glyph so 3 glyphs + 2x1px gaps fit inside x=4..30 (27px)
GLYPHS: dict[str, list[str]] = {
    "H": [
        "##   ##",
        "##   ##",
        "#######",
        "##   ##",
        "##   ##",
        "##   ##",
    ],
    "L": [
        "##     ",
        "##     ",
        "##     ",
        "##     ",
        "##     ",
        "#######",
    ],
    "G": [
        " ##### ",
        "##   ##",
        "##     ",
        "##  ###",
        "##   ##",
        " ##### ",
    ],
    "N": [
        "##   ##",
        "###  ##",
        "#### ##",
        "## ####",
        "##  ###",
        "##   ##",
    ],
    "S": [
        " ##### ",
        "##     ",
        " ##### ",
        "     ##",
        "##   ##",
        " ##### ",
    ],
    "F": [
        "#######",
        "##     ",
        "###### ",
        "##     ",
        "##     ",
        "##     ",
    ],
    "3": [
        "###### ",
        "     ##",
        " ##### ",
        "     ##",
        "     ##",
        "###### ",
    ],
    "0": [
        " ##### ",
        "##   ##",
        "##   ##",
        "##   ##",
        "##   ##",
        " ##### ",
    ],
}

STYLES = {
    "white": ((24, 24, 24, 220), (255, 255, 255, 255)),
    "red": ((195, 21, 41, 255), (255, 255, 255, 255)),
    "amber": ((30, 22, 14, 235), (255, 190, 50, 255)),
}
OUTLINE = (14, 14, 14, 230)


def render_badge(text: str, style: str) -> bytes:
    fill, fg = STYLES[style]
    im = Image.new("RGBA", (36, 36), (0, 0, 0, 0))
    px = im.load()

    # Outer dark rounded outline (rows 7..28)
    for y in range(7, 29):
        x0 = 2 if y in (7, 28) else (1 if y in (8, 27) else 0)
        x1 = 36 - x0
        for x in range(x0, x1):
            px[x, y] = OUTLINE

    # Inner background (x=3..32, y=10..25)
    for y in range(10, 26):
        for x in range(3, 33):
            px[x, y] = fill

    # Inner 1px border (x=2..33, y=9..26)
    for x in range(2, 34):
        px[x, 9] = fg
        px[x, 26] = fg
    for y in range(9, 27):
        px[2, y] = fg
        px[33, y] = fg

    # Draw 3-char text centered horizontally inside x=3..32 (width 30px), y=12..23
    glyphs = [GLYPHS[ch] for ch in text]
    total_w = sum(len(g[0]) for g in glyphs) + 2 * (len(glyphs) - 1)
    cur_x = 3 + (30 - total_w) // 2
    for g in glyphs:
        gw = len(g[0])
        for row_idx, row in enumerate(g):
            for col_idx, ch in enumerate(row):
                if ch != "#":
                    continue
                px[cur_x + col_idx, 12 + row_idx * 2] = fg
                px[cur_x + col_idx, 12 + row_idx * 2 + 1] = fg
        cur_x += gw + 2

    buf = io.BytesIO()
    im.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def render_value_mask(text: str) -> bytes:
    font_path = Path(r"C:\Windows\Fonts\segoeuib.ttf")
    if not font_path.is_file():
        font_path = Path(r"C:\Windows\Fonts\arialbd.ttf")
    im = Image.new("L", (72, 36), 0)
    draw = ImageDraw.Draw(im)

    # Fit inside (3, 4, 70, 32) matching existing tone_val_nlog / tone_val_3g10
    size = 30
    while size >= 14:
        font = ImageFont.truetype(str(font_path), size=size)
        l, t, r, b = draw.textbbox((0, 0), text, font=font)
        if (r - l) <= 66 and (b - t) <= 26:
            break
        size -= 1
    l, t, r, b = draw.textbbox((0, 0), text, font=font)
    x = (72 - (r - l)) // 2 - l
    y = (36 - (b - t)) // 2 - t
    draw.text((x, y), text, fill=255, font=font)

    buf = io.BytesIO()
    im.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def render_guide_pill(width: int, height: int, kind: str) -> bytes:
    """Render a Nikon ZR-style dark rounded guide pill with crisp white border + left icon."""
    im = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(im)
    draw.rounded_rectangle(
        (0, 0, width - 1, height - 1),
        radius=5,
        fill=(22, 22, 22, 235),
        outline=(245, 245, 245, 255),
        width=2,
    )
    cx, cy, r = 23, height // 2, 14
    if kind == "dpad_right":
        draw.ellipse((cx - r, cy - r, cx + r, cy + r), outline=(255, 255, 255, 255), width=2)
        draw.polygon([(cx, cy - r + 3), (cx - 3, cy - r + 7), (cx + 3, cy - r + 7)], fill=(255, 255, 255, 255))
        draw.polygon([(cx, cy + r - 3), (cx - 3, cy + r - 7), (cx + 3, cy + r - 7)], fill=(255, 255, 255, 255))
        draw.polygon([(cx - r + 3, cy), (cx - r + 7, cy - 3), (cx - r + 7, cy + 3)], fill=(255, 255, 255, 255))
        draw.polygon([(cx + r - 2, cy), (cx + 1, cy - 7), (cx + 1, cy + 7)], fill=(255, 255, 255, 255))
    elif kind == "ok":
        draw.ellipse((cx - r, cy - r, cx + r, cy + r), outline=(255, 255, 255, 255), width=3)
        ir = 8
        draw.ellipse((cx - ir, cy - ir, cx + ir, cy + ir), fill=(235, 235, 235, 255))
        px = im.load()
        for y in range(cy - ir, cy + ir + 1):
            for x in range(cx - ir, cx + ir + 1):
                if (x - cx) ** 2 + (y - cy) ** 2 <= ir * ir:
                    if (x + y) % 4 == 0 or (x - y) % 4 == 0:
                        px[x, y] = (150, 150, 150, 255)
    buf = io.BytesIO()
    im.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


def format_c_array(name: str, data: bytes) -> str:
    lines = [f"static const unsigned char {name}[]={{"]
    for i in range(0, len(data), 16):
        chunk = ",".join(f"0x{b:02x}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def extract_existing(txt: str, name: str) -> bytes:
    m = re.search(rf"{name}\[\]=\{{([^}}]+)\}}", txt)
    if not m:
        raise ValueError(f"Missing {name} in existing status_icons.h")
    return bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1)))


def main() -> None:
    root = Path(__file__).resolve().parents[2]
    out = root / "extensions/plugins/movie_log3g10/status_icons.h"
    old_txt = out.read_text(encoding="ascii")

    sections = [
        "/* SPDX-License-Identifier: MIT */",
        "/* Auto-generated by tools/movie_log3g10/gen_status_icons.py */",
        "/* 36 x 36 mode badges (NLG/3G0/SLG/FLG) for the SDK movie status row. */",
    ]
    for prefix, label in (
        ("nlg", "NLG"),
        ("b3g0", "3G0"),
        ("slg", "SLG"),
        ("flg", "FLG"),
    ):
        for style in ("white", "red", "amber"):
            sections.append(format_c_array(f"{prefix}_{style}", render_badge(label, style)))

    sections.append(
        "/* 72 x 36 grayscale value masks (MASK=0x100) for parent/sub menu display. */"
    )
    sections.append(format_c_array("tone_val_nlog", extract_existing(old_txt, "tone_val_nlog")))
    sections.append(format_c_array("tone_val_3g10", extract_existing(old_txt, "tone_val_3g10")))
    sections.append(format_c_array("tone_val_slog", render_value_mask("SLOG")))
    sections.append(format_c_array("tone_val_flog", render_value_mask("FLOG")))
    sections.append(
        "/* ZR-style bottom guide pills (RGBA) for Movie file type menu. */"
    )
    sections.append(format_c_array("guide_tone_pill", render_guide_pill(216, 42, "dpad_right")))
    sections.append(format_c_array("guide_ok_pill", render_guide_pill(124, 42, "ok")))
    sections.append("")

    out.write_text("\n".join(sections), encoding="ascii")
    print(f"Wrote {out} ({out.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
