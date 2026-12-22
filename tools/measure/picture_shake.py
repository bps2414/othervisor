#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measures how much the picture shakes with the headset at rest, from the video the headset saved:

    adb shell setprop debug.othervisor.dump '"1 300"'     # any new id, how many frames
    adb pull /sdcard/Android/data/dev.othervisor.quest/files/video.dump
    uv run --no-project --with numpy --with opencv-python-headless python tools/measure/picture_shake.py video.dump

Each region is followed from one frame to the next, after taking away the turn of the head the frame was
drawn for. What is left should be zero in a still scene; the map tells a shake of the whole picture from
one that bends it, and the cycle tells the sub-pixel jitter of a game's antialiasing from noise.
"""

import argparse
import math
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "simulators"))
import fake_ps5 as proto  # noqa: E402


def load(path):
    data, at, rows, video = Path(path).read_bytes(), 0, [], bytearray()
    while at + 4 + proto.FRAME.size <= len(data):
        size = int.from_bytes(data[at:at + 4], "little")
        rows.append(proto.FRAME.unpack_from(data, at + 4))
        at += 4 + proto.FRAME.size
        video += data[at:at + size]
        at += size
    return rows, bytes(video)


def spin(row):
    x, y, z, w = row[13:17]
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def warp(at, middle, center):  # avr_warp: frame -> image
    side = np.where(at < middle, middle, 1 - middle)
    t = (at - middle) / side
    return middle + side * t * (1 - center + center * t * t)


def cycle(moves):
    """How much each move looks like the one some frames later: a peak is the length of the cycle."""
    centered = moves - moves.mean(0)
    power = (centered ** 2).sum()
    scores = [(centered[:-lag] * centered[lag:]).sum() / power for lag in range(1, 41)]
    best = int(np.argmax(scores))
    return best + 1, scores[best], scores


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("dump", help="video.dump from the headset")
    p.add_argument("--frames", type=int, default=300, help="frames to use")
    p.add_argument("--picture", help="saves the first frame here")
    options = p.parse_args()
    rows, video = load(options.dump)
    rows = rows[:options.frames]
    stream = Path(str(options.dump) + ".h26x")
    stream.write_bytes(video)
    if options.picture:
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(stream), "-frames:v", "1", options.picture], check=True)
    width, height = rows[0][5], rows[0][6]
    print(f"{len(rows)} frames {width}x{height}, center {rows[0][4]}, {len(video) * 8 * 60 / len(rows) / 1e6:.0f} Mbit/s at 60 fps")
    pictures = subprocess.Popen(["ffmpeg", "-v", "error", "-i", str(stream), "-fps_mode", "passthrough", "-f",
                                 "rawvideo", "-pix_fmt", "gray", "-"], stdout=subprocess.PIPE)
    half, center = width // 2, rows[0][4] / 100
    left, right, up, down = rows[0][17:21]
    middle = (left / (left + right), up / (up + down))

    def to_ray(points):  # pixel of the left eye -> tangents
        x = warp((points[:, 0] + .5) / half, middle[0], center) * (left + right) - left
        y = up - warp((points[:, 1] + .5) / height, middle[1], center) * (up + down)
        return np.stack([x, y, -np.ones_like(x)], 1)

    before, moves, heads, tracks = None, [], [], []
    for row in rows:
        data = pictures.stdout.read(width * height)
        if len(data) < width * height:
            break
        eye = np.frombuffer(data, np.uint8).reshape(height, width)[:, :half]
        if before is not None:
            old, old_row = before
            start = cv2.goodFeaturesToTrack(old, 1500, 0.01, 10)
            to, ok, _ = cv2.calcOpticalFlowPyrLK(old, eye, start, None, winSize=(21, 21), maxLevel=3)
            back, ok2, _ = cv2.calcOpticalFlowPyrLK(eye, old, to, None, winSize=(21, 21), maxLevel=3)
            good = (ok & ok2)[:, 0].astype(bool) & (np.abs(back - start)[:, 0].max(1) < 0.3)
            a, b = start[good, 0], to[good, 0]
            seen = to_ray(b) @ spin(row).T @ spin(old_row)  # this frame's ray, turned back to the last head
            drift = np.degrees(seen[:, :2] / -seen[:, 2:] - to_ray(a)[:, :2])
            moves.append(np.median(drift, 0))
            forward = (spin(old_row).T @ spin(row)) @ [0, 0, -1]
            heads.append(np.degrees(forward[:2]))
            cells = np.full((4, 4, 2), np.nan)
            for y in range(4):
                for x in range(4):
                    inside = (a[:, 0] * 4 // half == x) & (a[:, 1] * 4 // height == y)
                    if inside.sum() >= 8:
                        cells[y, x] = np.median(drift[inside], 0)
            tracks.append(cells)
        before = eye, row
    moves, heads, tracks = np.array(moves), np.array(heads), np.array(tracks)
    pixel = math.degrees((left + right) * (1 - center) / half)
    print(f"1 pixel in the middle = {pixel:.3f} degree; below: frame to frame, in degrees")
    size = np.hypot(*moves.T)
    print(f"  whole picture: median {np.median(size):.4f}, p95 {np.percentile(size, 95):.4f}, worst {size.max():.4f}")
    length, score, scores = cycle(moves)
    print(f"  cycle: repeats every {length} frames (likeness {score:.2f}; 1 = identical, 0 = noise)")
    if length and score > 0.3:
        shape = np.array([moves[i::length].mean(0) for i in range(length)])
        rest = moves - shape[np.arange(len(moves)) % length]
        print(f"  without the cycle: median {np.median(np.hypot(*rest.T)):.4f}")
        offsets = np.cumsum(shape - shape.mean(0), 0)
        offsets -= offsets.mean(0)
        print("  offset of each frame of the cycle:", " ".join(f"{x:+.3f},{y:+.3f}" for x, y in offsets))
    for axis, name in enumerate("xy"):
        slope = np.polyfit(heads[:, axis], moves[:, axis], 1)[0]
        print(f"  {name}: {slope:+.2f} of the head's turn is left in the picture (0 = right), "
              f"head turns {heads[:, axis].std():.4f}")
    print("  regions of the left eye, standard deviation x,y:")
    for line in np.nanstd(tracks, 0):
        print("   ", "  ".join(f"{x:.3f},{y:.3f}" for x, y in line))


if __name__ == "__main__":
    main()
