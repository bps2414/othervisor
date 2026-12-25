# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the letters and the logo that go over the TV picture into ps5/libraries/stream_font.h.

    uv run --no-project --with pillow python brand/tv_font.py

Only needed when the font, the logo, the size or the texts of stream_tv.c change: the result is in git."""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from brand import coverage

ROOT = Path(__file__).resolve().parent.parent
LETTERS = " %,-./0123456789ABHMOQRVXbefhimnopqrstuvyz"
SIZE, MARK = 40, 56
NAME, NAME_SIZE, GREETING_MARK = "Othervisor", 76, 104  # of the greeting


def packed(values):
    """Two pixels per byte, the first in the low half."""
    values = [round(v / 17) for v in values]
    values += [0] * (len(values) % 2)
    return [a | b << 4 for a, b in zip(values[::2], values[1::2])]


def rows(data):
    return ",\n    ".join(", ".join(map(str, data[i:i + 24])) for i in range(0, len(data), 24))


def mark(side, name, parts):
    pixels = [coverage(side, x, y) for y in range(side) for x in range(side)]
    return "\n".join(f"static const uint8_t {name}_{part}[] = {{\n    {rows(packed([255 * p[i] for p in pixels]))}\n}};"
                     for i, part in parts.items())


def main():
    font = ImageFont.truetype(str(ROOT / "brand/Onest.ttf"), SIZE)
    font.set_variation_by_axes([600])
    ascent, _ = font.getmetrics()
    letters, data = [], []
    for letter in LETTERS:
        left, top, right, bottom = font.getbbox(letter)
        width, height = max(right - left, 0), max(bottom - top, 0)
        letters.append(f"{{'{letter}', {width}, {height}, {left}, {top - ascent}, "
                       f"{round(font.getlength(letter))}, {len(data)}}}")
        if width and height:
            image = Image.new("L", (width, height))
            ImageDraw.Draw(image).text((-left, -top), letter, 255, font)
            data += packed(image.tobytes())

    big = ImageFont.truetype(str(ROOT / "brand/Onest.ttf"), NAME_SIZE)
    big.set_variation_by_axes([600])
    left, top, right, bottom = big.getbbox(NAME)
    name = Image.new("L", (right - left, bottom - top))
    ImageDraw.Draw(name).text((-left, -top), NAME, 255, big)

    text = f"""/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made by brand/tv_font.py from brand/Onest.ttf (SIL Open Font License, brand/Onest-OFL.txt).
 * Coverage of each pixel in 4 bits, the first pixel in the low half of the byte. */
#pragma once

#include <stdint.h>

typedef struct {{
    char letter;
    uint8_t width, height;
    int8_t left, top; /* from the pen on the base line */
    uint8_t advance;
    uint16_t at;
}} font_letter;

static const font_letter font_letters[] = {{
    {(","+chr(10)+"    ").join(letters)},
}};
static const uint8_t font_data[] = {{
    {rows(data)}
}};

#define FONT_MARK {MARK} /* side, in pixels */
{mark(MARK, "font_mark", {0: "square", 1: "visor", 2: "sun"})}

/* The greeting: the name in one piece and the parts of the logo that show in it. */
#define FONT_NAME_WIDTH {name.width}
#define FONT_NAME_HEIGHT {name.height}
#define FONT_GREETING_MARK {GREETING_MARK}
static const uint8_t font_name[] = {{
    {rows(packed(name.tobytes()))}
}};
{mark(GREETING_MARK, "font_greeting", {1: "visor", 2: "sun"})}
"""
    (ROOT / "ps5/libraries/stream_font.h").write_text(text, encoding="utf-8", newline="\n")
    print(f"{len(letters)} letters")


if __name__ == "__main__":
    main()
