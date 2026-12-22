#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measures on the real headset, lying still, whether the app bends straight lines when the image comes
from a moving head.

    uv run --no-project --with numpy --with opencv-python-headless python tools/quest/lines.py FOLDER --host HEADSET_IP

Plays the PS5 and sends a grid fixed in the world, drawn from another direction in every frame, with that
direction written in it. The app and the headset have to undo it all: in photos the grid must always be
in the same place. Compares photos of the grid at rest and in motion. Needs the app open, adb, and a PS5
that is not talking to the headset (screen=0 in config.ini, game closed).
"""
import argparse
import math
import subprocess
import sys
import threading
import time
from pathlib import Path

import cv2
import numpy as np

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "simulators"))
import fake_ps5 as proto  # noqa: E402
from hands import find_adb  # noqa: E402  (same folder)

TANGENTS = ((1.842, 0.947, 1.329, 1.329), (0.947, 1.842, 1.329, 1.329))  # as in Village
FPS = 60


def warp(at, middle, center):  # avr_warp
    side = np.where(at < middle, middle, 1 - middle)
    t = (at - middle) / side
    return middle + side * t * (1 - center + center * t * t)


def turn(yaw, pitch):
    y, p = math.radians(yaw) / 2, math.radians(pitch) / 2
    return np.array([math.sin(p) * math.cos(y), math.cos(p) * math.sin(y),
                     -math.sin(p) * math.sin(y), math.cos(p) * math.cos(y)])


def multiply(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz])


def matrix(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def grid(width, height, center, q):
    """Both eyes looking at straight lines on a plane very far away."""
    eyes = []
    for l, r, u, d in TANGENTS:
        x = warp((np.arange(width // 2) + .5) / (width // 2), l / (l + r), center) * (l + r) - l
        y = u - warp((np.arange(height) + .5) / height, u / (u + d), center) * (u + d)
        x, y = np.meshgrid(x, y)
        v = np.stack([x, y, -np.ones_like(x)], -1) @ matrix(q).T
        front = -v[..., 2]
        shade = np.full(x.shape, 24.0)
        for axis in (0, 1):
            at = v[..., axis] / np.maximum(front, 1e-3)
            away = np.abs((at / 0.2 + 0.5) % 1 - 0.5) * 0.2
            shade = np.maximum(shade, 24 + 206 * np.clip(1.5 - away / 0.006, 0, 1))
        shade[front < 0.05] = 24
        eyes.append(shade)
    return np.concatenate(eyes, 1).astype(np.uint8)


class Frame(bytes):
    turn = None


def make(folder, name, width, height, center, turns):
    path = folder / f"{name}.h264"
    encoder = subprocess.Popen(
        ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "gray", "-s", f"{width}x{height}",
         "-r", str(FPS), "-i", "-", "-pix_fmt", "yuv420p", "-c:v", "libx264", "-preset", "veryfast",
         "-bf", "0", "-g", "30", "-crf", "16", "-color_range", "tv", "-colorspace", "bt709", str(path)],
        stdin=subprocess.PIPE)
    for q in turns:
        encoder.stdin.write(grid(width, height, center, q).tobytes())
    encoder.stdin.close()
    encoder.wait()
    out = []
    for (key, data), q in zip(proto.split_frames(path.read_bytes(), False), turns):
        frame = Frame(data)
        frame.turn = q
        out.append((key, frame))
    return out


class Console(proto.Console):
    center, base = 0, None

    def report(self):
        s = self.stats
        if s:
            print(f"   headset: {s[0] * 2} frames/s, {s[1]} lost, latency {s[4] / 1000:.0f} ms", flush=True)

    def send_frame(self, number, key, data):
        if self.base is None:
            if not self.state:
                return
            self.base = self.state[4:11]
        real = proto.FRAME

        class Swap:  # swaps only the pose, the tangents and the centre
            size = real.size

            @staticmethod
            def pack(*v):
                v = list(v)
                v[4] = self.center
                v[10:13], v[13:17] = self.base[:3], multiply(self.base[3:], data.turn)
                v[17:25] = [*TANGENTS[0], *TANGENTS[1]]
                return real.pack(*v)
        proto.FRAME = Swap
        try:
            super().send_frame(number, key, data)
        finally:
            proto.FRAME = real


def photo(adb):
    data = subprocess.run([*adb, "exec-out", "screencap", "-p"], capture_output=True).stdout
    return cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_GRAYSCALE)


def compare(still, moving):
    points = cv2.goodFeaturesToTrack(still, 600, 0.05, 25)
    size = dict(winSize=(41, 41), maxLevel=3)
    to, ok, _ = cv2.calcOpticalFlowPyrLK(still, moving, points, None, **size)
    back, ok2, _ = cv2.calcOpticalFlowPyrLK(moving, still, to, None, **size)
    good = (ok & ok2)[:, 0].astype(bool) & (np.abs(back - points)[:, 0].max(1) < 0.5)
    moved = (to - points)[good, 0]
    if len(moved) < 20:
        return f"only {len(moved)} comparable points"
    middle = np.median(moved, 0)
    rest = np.hypot(*(moved - middle).T)
    return (f"{len(moved)} of {len(points)} crossings; shift {middle[0]:+.2f} {middle[1]:+.2f}; "
            f"bend {np.median(rest):.2f}, p90 {np.percentile(rest, 90):.2f}, p98 {np.percentile(rest, 98):.2f} pixels")


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("folder", help="where the videos and photos go")
    p.add_argument("--host", required=True, help="address of the headset")
    p.add_argument("--serial", help="adb serial of the headset, if more than one device is connected")
    p.add_argument("--adb", default=find_adb(), help="adb program (default: ANDROID_HOME or PATH)")
    p.add_argument("--center", type=int, default=40, help="foveation centre, in percent")
    p.add_argument("--size", default="2560x1440", help="size of the video sent")
    p.add_argument("--photos", type=int, default=6, help="photos taken while turning")
    o = p.parse_args()
    folder = Path(o.folder)
    folder.mkdir(parents=True, exist_ok=True)
    width, height = map(int, o.size.split("x"))
    n = 90
    cases = {"still": [turn(0, 0)] * 30, "sideways": [turn(14, 0)] * 30, "up": [turn(0, 10)] * 30,
             "turning": [turn(12 * math.sin(math.tau * i / n), 7 * math.sin(2 * math.tau * i / n)) for i in range(n)]}
    videos = {k: make(folder, f"grid_{k}", width, height, o.center / 100, v) for k, v in cases.items()}
    options = argparse.Namespace(host=o.host, fps=FPS, hz=0, picture="eyes", title="GRID", loss=0, seconds=0, codec=1)
    console = Console(options, videos["still"], width, height)
    console.center = o.center
    thread = threading.Thread(target=console.run, daemon=True)
    thread.start()
    for _ in range(100):
        if console.count["pictures"] and console.stats and console.stats[0] > 10:
            break
        time.sleep(0.2)
    else:
        sys.exit("the headset did not join")
    time.sleep(2)
    reference = None
    for name, frames in videos.items():
        console.frames[:] = frames if len(frames) >= len(console.frames) else frames * 3
        console.want_key = True
        time.sleep(1.5)
        for i in range(1 if reference is None else 2 if name != "turning" else o.photos):
            image = photo([o.adb, *(["-s", o.serial] if o.serial else [])])
            cv2.imwrite(str(folder / f"{name}{i}.png"), image)
            if reference is None:
                reference = image
            print(f"{name:10} {compare(reference, image)}", flush=True)
            time.sleep(0.13)
    console.options.seconds = 0.001
    thread.join(3)


if __name__ == "__main__":
    main()
