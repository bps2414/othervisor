#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Turns a photo of the VR picture (photo1.bin, taken by the PS5 libraries) into a PNG of half the size.

    python tools/console/photo.py photo1.bin photo1.png [--size 4000 2040] [--slices 2]

--slices 2 (Unity): one eye per slice, 8 bits per colour; width and height are of one eye.
"""
import argparse
import struct
import zlib
from array import array


def column(x):
    return (x << 2 & 0x0C) ^ (x << 5 & 0x380) ^ (x << 4 & 0x400) ^ (x << 6 & 0x800) ^ (x << 9 & 0xA000)


def line(y):
    return (y << 4 & 0x70) ^ (y << 5 & 0xF00) ^ (y << 9 & 0x1000) ^ (y << 8 & 0x4000)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", help="the .bin photo")
    parser.add_argument("target", help="the PNG to write")
    parser.add_argument("--size", type=int, nargs=2, default=(4000, 2040), metavar=("WIDTH", "HEIGHT"),
                        help="size of the picture in pixels")
    parser.add_argument("--slices", type=int, choices=(1, 2), default=1, help="1 = one surface, 2 = one per eye")
    args = parser.parse_args()
    (width, height), slices = args.size, args.slices
    shifts = (0, 8, 16) if slices == 2 else (22, 12, 2)
    with open(args.source, "rb") as file:
        words = array("I", file.read())
    columns = (width + 127) // 128
    xs = [((x >> 7) << 14, column(x & 127) >> 2) for x in range(0, width, 2)]
    slice_words = columns * ((height + 127) // 128) << 14
    # In the second slice the address inside the block flips bit 0x800.
    xs = [(block + eye * slice_words, offset ^ eye * 0x800 >> 2)
          for eye in range(slices) for block, offset in xs]
    rows, brightest = [], 0
    for y in range(0, height, 2):
        base, inside = (y >> 7) * columns << 14, line(y & 127) >> 2
        out = bytearray(b"\0")
        for block, offset in xs:
            value = words[base + block + (offset ^ inside)]
            out += bytes(value >> shift & 255 for shift in shifts)
        brightest = max(brightest, max(out))
        rows.append(bytes(out))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", len(xs), len(rows), 8, 2, 0, 0, 0)
    with open(args.target, "wb") as png:
        png.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                  + chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b""))
    print(f"{args.target}: {len(xs)}x{len(rows)}, brightest value {brightest}/255")


if __name__ == "__main__":
    main()
