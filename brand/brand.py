# SPDX-License-Identifier: GPL-3.0-or-later
"""The identity of Othervisor in one place: colors, logo, icon and languages.

The PS5 page, the headset app and the TV overlay are all built from here.

    uv run --no-project python brand/brand.py     writes brand/logo.svg again
"""

import json
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

COLORS = {
    "night": 0x0B1A20, "area": 0x11252D, "field": 0x0E2028, "line": 0x25404A, "strong": 0x46656F,
    "text": 0xEAF3F4, "soft": 0xA3BCC2, "faint": 0x7F9AA1,
    "accent": 0xFF8F5E, "accent-light": 0xFFAB84, "on-accent": 0x2B1005,
    "good": 0x6FDCB0, "warn": 0xFFCF7A, "bad": 0xFF9A92,
}
SUN = (0xFFB07F, 0xF1784A)  # top and bottom of the sun in the logo

# The sea of the waiting room (quest/src/lobby.cpp), from the top of the sky to the horizon.
DUSK = ((0, "#0b1a24"), (0.3, "#1b3342"), (0.55, "#4d4a5a"), (0.78, "#a5665e"), (0.93, "#df8560"), (1, "#f2a06c"))
DAY = ((0, "#2f5a6b"), (0.35, "#6f7f86"), (0.65, "#d79a78"), (0.88, "#ffb983"), (1, "#ffd3a0"))
WATER = ((0, "#a8644f"), (0.07, "#6b4c4c"), (0.3, "#2a3a44"), (1, "#0a1a21"))

# The logo, on a 64 x 64 square: a visor with the sun in the gap for the nose.
VISOR = ("M18 19h28a9 9 0 0 1 9 9v8a9 9 0 0 1-9 9h-2.200A12.500 12.500 0 0 0 20.200 45H18"
         "a9 9 0 0 1-9-9v-8a9 9 0 0 1 9-9z")


def css():
    return "".join(f"--{name}: #{value:06x}; " for name, value in COLORS.items())


def cpp():
    """The same colors for the headset app."""
    return "#pragma once\n" + "".join(
        f"#define COLOR_{name.upper().replace('-', '_')} 0x{value:06x}\n"
        for name, value in (*COLORS.items(), ("sun-top", SUN[0]), ("sun-bottom", SUN[1])))


def logo(attributes=""):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64"{attributes}>'
            '<defs><linearGradient id="sun" x1="0" y1="0" x2="0" y2="1">'
            f'<stop stop-color="#{SUN[0]:06x}"/><stop offset="1" stop-color="#{SUN[1]:06x}"/></linearGradient></defs>'
            f'<rect width="64" height="64" rx="15" fill="#{COLORS["night"]:06x}"/>'
            f'<path d="{VISOR}" fill="#{COLORS["text"]:06x}"/>'
            '<circle cx="32" cy="48.500" r="7.500" fill="url(#sun)"/></svg>')


def languages():
    """{code: texts}. A new language is just a new file in locales/."""
    found = {path.stem: json.loads(path.read_text(encoding="utf-8"))
             for path in sorted((ROOT / "locales").glob("*.json"))}
    base = set(found["en"])
    for code, texts in found.items():
        if set(texts) != base:
            raise SystemExit(f"locales/{code}.json: extra or missing texts: {sorted(set(texts) ^ base)}")
    return found


def coverage(size, x, y):
    """How much of the pixel at (x, y) the square, the visor and the sun cover, from 0 to 1."""
    x, y = (x + 0.5) * 64 / size, (y + 0.5) * 64 / size

    def box(left, top, right, bottom, radius):  # distance to the edge; negative = inside
        dx = abs(x - (left + right) / 2) - (right - left) / 2 + radius
        dy = abs(y - (top + bottom) / 2) - (bottom - top) / 2 + radius
        return (max(dx, 0) ** 2 + max(dy, 0) ** 2) ** 0.5 + min(max(dx, dy), 0) - radius

    def circle(cx, cy, radius):
        return ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5 - radius

    shapes = (box(0, 0, 64, 64, 15), max(box(9, 19, 55, 45, 9), -circle(32, 49.124, 12.5)), circle(32, 48.5, 7.5))
    return [min(max(0.5 - shape * size / 64, 0), 1) for shape in shapes]


def icon(path, size=512):
    """The logo as a PNG. The square goes to the edges: the systems round the corners by themselves."""
    def channels(color):
        return color >> 16, color >> 8 & 255, color & 255

    night, visor_color = channels(COLORS["night"]), channels(COLORS["text"])
    top, bottom = map(channels, SUN)
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        down = min(max(((y + 0.5) * 64 / size - 41) / 15, 0), 1)
        glow = [a + (b - a) * down for a, b in zip(top, bottom)]
        for x in range(size):
            _, visor, sun = coverage(size, x, y)
            rows += bytes(round((n + (v - n) * visor) * (1 - sun) + g * sun)
                          for n, v, g in zip(night, visor_color, glow))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    (ROOT / "brand/logo.svg").write_text(logo() + "\n", encoding="utf-8", newline="\n")
