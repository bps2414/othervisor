#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measures whether the image bends when the head moves, with nobody wearing the headset.

    uv run --no-project --with numpy --with opencv-python-headless python tools/measure/measure_lines.py record FOLDER --host PS5
    uv run ... python tools/measure/measure_lines.py analyze FOLDER

"record" plays the headset while the game is already in VR: the head turns around the left eye, first in
stops and then without stopping; with --stereo it shifts sideways by one eye distance instead. "analyze"
takes every frame back to the direction it was seen from and compares it with the others. In a still
world with correct geometry the difference is zero everywhere: whatever is left is distortion, and the
map shows where. With --stereo, the left eye moved to where the right eye was must see the same image:
if it does not, the game is using another eye distance than the one we gave it.
"""
import argparse
import csv
import math
import subprocess
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "simulators"))
import fake_headset  # noqa: E402
import fake_ps5 as proto  # noqa: E402

HALF_EYES = 0.032
STOPS = [0, -16, -8, 8, 16, 0]  # degrees sideways; then the same up and down
STOP_S = 1.2
STEREO = [(0.064, 0), (0.064, 0.064), (0.064, 0), (0.05, 0), (0.05, 0.05), (0.08, 0), (0.08, 0.08)]  # m


def turn_at(t, speed):
    """(yaw, pitch) in degrees, their speeds, and the name of the stage."""
    for axis in (0, 1):
        if t < len(STOPS) * STOP_S:
            angle = STOPS[int(t / STOP_S)] * (1 if axis == 0 else 0.7)
            return ((angle, 0) if axis == 0 else (0, angle)), (0, 0), f"still{axis}"
        t -= len(STOPS) * STOP_S
    for axis in (0, 1):
        if t < 8:
            wide = 16 if axis == 0 else 11
            w = speed / wide
            angle, rate = wide * math.sin(w * t), wide * w * math.cos(w * t)
            return ((angle, 0) if axis == 0 else (0, angle)), \
                   ((rate, 0) if axis == 0 else (0, rate)), f"turning{axis}"
        t -= 8
    return (0, 0), (0, 0), "end"


class Recorder(fake_headset.Headset):
    def __init__(self, options):
        super().__init__(options)
        self.folder, self.rows, self.began, self.stage = Path(options.folder), [], None, "wait"
        self.folder.mkdir(parents=True, exist_ok=True)

    def deliver(self, data):
        info = proto.FRAME.unpack_from(data)
        if info[2] != 0:  # flat screen: the game is not in VR yet
            return super().deliver(data)
        if self.began is None:
            self.began = time.perf_counter() + self.options.wait
        if not self.rows:
            self.video = open(self.folder / "video.h264", "wb")
        self.video.write(data[proto.FRAME.size:])
        late = local = 0
        if self.offset is not None:
            local = fake_headset.local_us() + self.offset
            late = local - info[8]
        self.rows.append([self.stage, late, *info])
        self.count["pictures"] += 1
        self.count["whole"] += info[1]
        self.count["bytes"] += len(data)
        self.latencies.append(late)
        self.total += 1

    def send_state(self):
        if not self.session or self.offset is None:
            return
        now = fake_headset.local_us() + self.offset + 20_000
        angle = rate = (0, 0)
        eyes, side = HALF_EYES * 2, 0
        if self.began is not None:
            t = time.perf_counter() - self.began
            if t >= 0 and self.options.stereo:
                if t >= len(STEREO) * STOP_S:
                    raise KeyboardInterrupt
                eyes, side = STEREO[int(t / STOP_S)]
                self.stage = f"stereo {eyes} {side}"
            elif t >= 0:
                angle, rate, self.stage = turn_at(t, self.options.speed)
                if self.stage == "end":
                    raise KeyboardInterrupt  # run() treats it as a normal end
        yaw, pitch = (math.radians(a) for a in angle)
        q = (math.sin(pitch / 2) * math.cos(yaw / 2), math.cos(pitch / 2) * math.sin(yaw / 2),
             -math.sin(pitch / 2) * math.sin(yaw / 2), math.cos(pitch / 2) * math.cos(yaw / 2))
        # The left eye stays in place, so it sees no parallax.
        x = HALF_EYES * math.cos(yaw) - HALF_EYES + side
        z = -HALF_EYES * math.sin(yaw)
        wy, wx = math.radians(rate[0]), math.radians(rate[1])
        head = (x, 1.6, z, *q, -HALF_EYES * math.sin(yaw) * wy, 0, -HALF_EYES * math.cos(yaw) * wy,
                wx, wy, 0, 3)
        hidden = (0, 0.3, 1.0, 0, 0, 0, 1, *([0] * 6), 3)
        self.sequence += 1
        press = 1 if self.options.press_a and not self.rows and time.time() % 3 < 0.2 else 0
        self.send(proto.STATE, self.sequence, now, 0, eyes, *head, *hidden, *hidden, press, 0,
                  *([0.0] * 8))

    def finish(self):
        if not self.rows:
            return
        self.video.close()
        with open(self.folder / "frames.csv", "w", newline="") as out:
            csv.writer(out).writerows(self.rows)


# ---- analysis ----

def stereo(options, rows, still, images, rectify):
    """Horizontal shift between eyes against the shift caused by moving the head by the same distance."""
    import cv2
    import numpy as np

    def flow(a, b, mask):
        points = cv2.goodFeaturesToTrack(a, 3000, 0.01, 8, mask=mask)
        to, ok, _ = cv2.calcOpticalFlowPyrLK(a, b, points, None, winSize=(21, 21), maxLevel=4)
        back, ok2, _ = cv2.calcOpticalFlowPyrLK(b, a, to, None, winSize=(21, 21), maxLevel=4)
        good = (ok & ok2)[:, 0].astype(bool) & (np.abs(back - points)[:, 0].max(1) < 0.5)
        return points[good, 0], (to - points)[good, 0]

    by = {rows[i][0]: i for i in still}
    for name, i in by.items():
        _, eyes, side = name.split()
        moved = by.get(f"stereo {eyes} {eyes}")
        if side != "0" or moved is None:
            continue
        left, inside = rectify(images[i], rows[i])
        right, inside_r = rectify(images[i], rows[i], 1)
        shifted, _ = rectify(images[moved], rows[moved])
        mask = (inside & inside_r).astype(np.uint8) * 255
        cv2.imwrite(str(Path(options.folder) / f"left{eyes}.png"), left)
        cv2.imwrite(str(Path(options.folder) / f"right{eyes}.png"), right)
        p, between = flow(left, right, mask)
        low = p[:, 1] > left.shape[0] * 0.7  # the near ground: the distance hardly moves
        q, rest = flow(right, shifted, mask)
        near = q[:, 1] > left.shape[0] * 0.7
        print(f"eyes {float(eyes) * 1000:.0f} mm: near ground shifts {np.median(between[low], 0)} between eyes; "
              f"right eye against left eye moved there: near {np.median(rest[near], 0)}, all {np.median(rest, 0)}, "
              f"p90 {np.percentile(np.hypot(*(rest - np.median(rest, 0)).T), 90):.2f} ({len(q)} points)")


def analyze(options):
    import cv2
    import numpy as np
    folder = Path(options.folder)
    rows = [[r[0], *map(float, r[1:])] for r in csv.reader(open(folder / "frames.csv"))]
    width, height = int(rows[0][7]), int(rows[0][8])
    raw = subprocess.Popen(["ffmpeg", "-v", "error", "-i", str(folder / "video.h264"), "-fps_mode",
                            "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-"], stdout=subprocess.PIPE)
    wanted = {}
    by_stage = {}
    for i, row in enumerate(rows):
        by_stage.setdefault(row[0], []).append(i)
    eye_w = width // 2
    out_w, out_h = 1200, 1200

    def tangents(row):
        return row[19:23]

    def spin(row):
        x, y, z, w = row[15:19]
        return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])

    def unwarp(at, middle, center):  # image -> frame: the inverse of avr_warp, by table
        t = np.linspace(-0.2, 1.2, 6000)
        side = np.where(t < middle, middle, 1 - middle)
        s = (t - middle) / side
        return np.interp(at, middle + side * s * (1 - center + center * s * s), t)

    # Everything is taken to the still front view, as wide as the eye sees.
    l, r, u, d = tangents(rows[0])
    gx, gy = np.meshgrid(-l + (np.arange(out_w) + .5) / out_w * (l + r),
                         u - (np.arange(out_h) + .5) / out_h * (u + d))
    rays = np.stack([gx, gy, -np.ones_like(gx)], -1)
    contrast = cv2.createCLAHE(4, (12, 12))
    base = spin(rows[next(iter(by_stage.values()))[-1] if options.stereo else by_stage["still0"][30]])

    def rectify(image, row, eye=0):
        turn = spin(row).T @ base
        v = rays @ turn.T
        tx, ty = v[..., 0] / -v[..., 2], v[..., 1] / -v[..., 2]
        a, b, c, e = row[19 + eye * 4:23 + eye * 4]
        x, y, center = (tx + a) / (a + b), (c - ty) / (c + e), row[6] / 100
        inside = (x > 0.02) & (x < 0.98) & (y > 0.02) & (y < 0.98) & (v[..., 2] < 0)
        x = unwarp(np.clip(x, 0, 1), a / (a + b), center) * eye_w - .5
        y = unwarp(np.clip(y, 0, 1), c / (c + e), center) * height - .5
        flat = cv2.remap(image[:, eye * eye_w:(eye + 1) * eye_w], x.astype(np.float32), y.astype(np.float32), cv2.INTER_LINEAR)
        return contrast.apply(cv2.GaussianBlur(flat, (0, 0), 1)), inside

    stops = [] if options.stereo else by_stage["still0"] + by_stage.get("still1", [])
    groups, last = [], None
    for i in stops:  # a late frame of each stop, with the head at rest
        key = tuple(round(v, 4) for v in rows[i][15:19])
        if key != last:
            groups.append([])
        groups[-1].append(i)
        last = key
    still = [g[-3] for g in groups if len(g) > 12]
    moving = [i for s in ("turning0", "turning1") for i in by_stage.get(s, [])[20::options.step]]
    if options.stereo:
        still = [v[-4] for k, v in by_stage.items() if k.startswith("stereo")]
    wanted = set(still) | set(moving)
    images = {}
    size = width * height
    for i in range(len(rows)):
        data = raw.stdout.read(size)
        if len(data) < size:
            print(f"the decoder stopped at {i} of {len(rows)}")
            break
        if i in wanted:
            images[i] = np.frombuffer(data, np.uint8).reshape(height, width)
    if options.stereo:
        return stereo(options, rows, still, images, rectify)
    ref, ref_inside = rectify(images[still[0]], rows[still[0]])
    found = []  # a share per region: one bright corner must not take them all
    for y in range(0, out_h, 100):
        for x in range(0, out_w, 100):
            mask = np.zeros_like(ref)
            mask[y:y + 100, x:x + 100] = ref_inside[y:y + 100, x:x + 100] * 255
            corners = cv2.goodFeaturesToTrack(ref, 12, 0.02, 8, mask=mask)
            found += [] if corners is None else [corners]
    points = np.concatenate(found)
    print(f"{len(points)} reference points; scale: 1 pixel = {math.degrees((l + r) / out_w):.3f} degree in the middle")
    cv2.imwrite(str(folder / "reference.png"), ref)

    def shift(i):
        image, inside = rectify(images[i], rows[i])
        to, ok, _ = cv2.calcOpticalFlowPyrLK(ref, image, points, None, winSize=(25, 25), maxLevel=3)
        back, ok2, _ = cv2.calcOpticalFlowPyrLK(image, ref, to, None, winSize=(25, 25), maxLevel=3)
        p, q = points[:, 0], to[:, 0]
        good = (ok[:, 0] & ok2[:, 0]).astype(bool) & (np.abs(back[:, 0] - p).max(1) < 0.5)
        ix, iy = p[:, 0].astype(int), p[:, 1].astype(int)
        good &= inside[iy, ix] & (np.abs(q - p).max(1) < 60)
        return p[good], (q - p)[good], image

    def show(title, chosen):
        print(f"\n{title}\n  stage       yaw   pitch | points | median shift x,y | bend left after removing it (median, p90)")
        total, torn = [], []
        for i in chosen:
            if i not in images:
                continue
            p, dv, image = shift(i)
            if len(p) < 30:
                print(f"  frame {i}: only {len(p)} points")
                continue
            m = np.median(dv, 0)
            rest = np.hypot(*(dv - m).T)
            v = spin(rows[i]) @ [0, 0, -1]
            yaw, pitch = math.degrees(math.atan2(-v[0], -v[2])), math.degrees(math.asin(v[1]))
            total.append((abs(m).max(), np.median(rest), np.percentile(rest, 90)))
            # A torn frame has a band of lines from another moment: many bad points at the same height.
            for y in range(0, out_h, 100):
                band = (p[:, 1] >= y) & (p[:, 1] < y + 100)
                off = np.abs(np.median(dv[band], 0) - m).max() if band.sum() >= 20 else 0
                if off > 3:
                    torn.append((i, y, round(float(off), 1)))
            if options.detail or len(chosen) < 20:
                print(f"  {rows[i][0]:9} {yaw:6.1f} {pitch:6.1f} | {len(p):5} | {m[0]:6.2f} {m[1]:6.2f} | "
                      f"{total[-1][1]:5.2f} {total[-1][2]:5.2f}")
            if options.map:
                for y in range(4):
                    line = []
                    for x in range(6):
                        cell = (p[:, 0] // (out_w / 6) == x) & (p[:, 1] // (out_h / 4) == y)
                        line.append("     .     " if cell.sum() < 4 else
                                    "{:5.1f},{:5.1f}".format(*np.median(dv[cell], 0)))
                    print("       ", "  ".join(line))
            cv2.imwrite(str(folder / f"frame{i}.png"), image)
        if len(chosen) >= 20:
            print(f"  torn bands (frame, height, pixels): {len({t[0] for t in torn})} of {len(total)} frames {torn[:12]}")
        if total:
            print("  summary: shift {:.2f}, bend {:.2f}, p90 {:.2f}".format(*np.median(total, 0)))

    show("STILL (pure geometry)", still)
    for s in ("turning0", "turning1"):
        show(f"{s.upper()} (pose, timing and torn frames)", [i for i in moving if rows[i][0] == s])


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("action", choices=("record", "analyze"))
    p.add_argument("folder", help="where the recording goes, or is read from")
    p.add_argument("--host", help="address of the PS5 (record)")
    p.add_argument("--stereo", action="store_true", help="check the eye distance instead of the turns")
    p.add_argument("--wait", type=float, default=3, help="seconds at rest after the first VR frame")
    p.add_argument("--speed", type=float, default=60, help="degrees per second in the middle of a turn")
    p.add_argument("--press-a", action="store_true", help="press A until the VR video arrives")
    p.add_argument("--seconds", type=float, default=120, help="stops the recording after this many seconds")
    p.add_argument("--step", type=int, default=6, help="use one in this many frames of the turns")
    p.add_argument("--map", action="store_true", help="shift per region of the image")
    p.add_argument("--detail", action="store_true", help="one line per frame")
    options = p.parse_args()
    if options.action == "analyze":
        return analyze(options)
    options.name, options.device, options.loss = "Meter", 0xFA150, 0
    options.still, options.output = True, str(Path(options.folder) / "screen")
    options.screen, options.press, options.aim = False, [], []
    options.head_turns, options.tv, options.battery = 0, 0, 78
    recorder = Recorder(options)
    result = recorder.run()
    recorder.finish()
    return result


if __name__ == "__main__":
    sys.exit(main())
