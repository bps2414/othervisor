#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measures judder from the traces of the PS5 (trace=1, /data/othervisor/pose.bin) and of the headset
(setprop debug.othervisor.trace 1, adb logcat -s Othervisor).

    uv run --no-project --with numpy python tools/measure/pose_trace.py --ps5 pose.bin --headset logcat.txt
"""

import argparse
import re
from pathlib import Path

import numpy as np

ENTRY = np.dtype([("kind", "<u4"), ("extra", "<i4"), ("now", "<u8"), ("time", "<u8"), ("sample_time", "<u8"),
                  ("sample", "<f4", 13), ("room", "<f4", 7), ("game", "<f4", 7), ("pad", "<u4")])


def spread(name, values, unit):
    values = np.asarray(values, dtype=float)
    if not len(values):
        return print(f"  {name}: nothing")
    p = np.percentile(values, [5, 50, 95])
    print(f"  {name}: median {p[1]:.3f}, 5-95% {p[0]:.3f} to {p[2]:.3f}, worst {np.abs(values).max():.3f} {unit}")


def angle(a, b):  # degrees between quaternions, exact for tiny angles
    a, b = np.asarray(a, dtype=float), np.asarray(b, dtype=float)
    w = a[:, 3] * b[:, 3] + (a[:, :3] * b[:, :3]).sum(1)
    v = a[:, 3:] * b[:, :3] - b[:, 3:] * a[:, :3] - np.cross(a[:, :3], b[:, :3])
    return np.degrees(2 * np.arctan2(np.linalg.norm(v, axis=1), np.abs(w)))


def shake(name, position, turn):
    """How much each pose jumps away from the line between its neighbours: motion a head cannot do."""
    middle = position[1:-1] - (position[:-2] + position[2:]) / 2
    spread(f"{name}, position jump", np.linalg.norm(middle, axis=1) * 1000, "mm")
    half = turn[:-2] + turn[2:] * np.sign((turn[:-2] * turn[2:]).sum(1))[:, None]
    spread(f"{name}, rotation jump", angle(turn[1:-1], half / np.linalg.norm(half, axis=1)[:, None]), "deg")


def ps5(path):
    data = np.frombuffer(Path(path).read_bytes()[: Path(path).stat().st_size // ENTRY.itemsize * ENTRY.itemsize], ENTRY)
    asks, frames = data[data["kind"] == 1], data[data["kind"] == 2]
    seconds = (data["now"].max() - data["now"].min()) / 1e6
    print(f"PS5: {seconds:.0f} s, {len(asks) / seconds:.0f} head requests/s, {len(frames) / seconds:.0f} pictures/s")
    spread("time asked minus now", (asks["time"].astype("i8") - asks["now"].astype("i8")) / 1000, "ms")
    ahead = (asks["time"].astype("i8") + asks["extra"] - asks["sample_time"].astype("i8")) / 1000
    spread("prediction beyond the sample", ahead, "ms")
    spread("speed of the sample", np.linalg.norm(asks["sample"][:, 7:10], axis=1) * 1000, "mm/s")
    spread("turn of the sample", np.degrees(np.linalg.norm(asks["sample"][:, 10:13], axis=1)), "deg/s")
    raw = asks["sample"][np.r_[True, np.diff(asks["sample_time"].astype("i8")) != 0]]
    shake("sample", raw[:, :3], raw[:, 3:7])
    first = asks[np.r_[True, np.diff(asks["time"].astype("i8")) != 0]]
    shake("predicted", first["room"][:, :3], first["room"][:, 3:7])

    spread("time between pictures (pose)", np.diff(frames["time"].astype("i8")) / 1000, "ms")
    found = frames[frames["sample_time"] > 0]
    print(f"  matched: {len(found)} of {len(frames)}")
    spread("matched request minus time of the picture",
           (found["sample_time"].astype("i8") - found["time"].astype("i8")) / 1000, "ms")
    # The request whose answer is closest to what the game drew with, against the one that was matched.
    turn, place, exact = [], [], []
    for frame in found:
        near = asks[np.abs(asks["now"].astype("i8") - int(frame["now"])) < 200000]
        if not len(near):
            continue
        game = np.repeat(frame["game"][None], len(near), 0)
        error = angle(near["game"][:, 3:7], game[:, 3:7]) + np.linalg.norm(near["game"][:, :3] - game[:, :3], axis=1) * 100
        best = near[error.argmin()]
        exact.append(error.min())
        turn.append(angle(best["room"][None, 3:7], frame["room"][None, 3:7])[0])
        place.append(np.linalg.norm(best["room"][:3] - frame["room"][:3]) * 1000)
    spread("picture against the closest answer (deg + cm)", exact, "")
    spread("wrong match, rotation", turn, "deg")
    spread("wrong match, position", place, "mm")


def headset(path):
    rows = [[float(v) for v in m.group(1).split()]
            for m in re.finditer(r"trace ((?:-?[\d.]+ ?){19})", Path(path).read_text("utf-8", "replace"))]
    if not rows:
        return print("headset: no trace")
    d = np.array(rows)
    seconds = (d[-1, 0] - d[0, 0]) / 1e6
    fresh = np.r_[True, np.diff(d[:, 1]) != 0]
    print(f"headset: {seconds:.0f} s, {len(d) / seconds:.0f} refreshes/s, {fresh.sum() / seconds:.0f} pictures/s")
    runs = np.diff(np.flatnonzero(fresh))
    print("  refreshes per picture:", {int(k): int((runs == k).sum()) for k in np.unique(runs)})
    skipped = np.diff(d[fresh, 1]) - 1
    print(f"  pictures never shown: {int(skipped[skipped > 0].sum())}")
    new = d[fresh]
    spread("shown minus pose time", (new[:, 0] - new[:, 2]) / 1000, "ms")
    spread("shown minus drawn", (new[:, 0] - new[:, 3]) / 1000, "ms")
    spread("residual", new[:, 4] / 1000, "ms")
    spread("picture against the head, rotation", angle(d[:, 8:12], d[:, 15:19]), "deg")
    spread("picture against the head, position", np.linalg.norm(d[:, 5:8] - d[:, 12:15], axis=1) * 1000, "mm")
    shake("head", d[:, 12:15], d[:, 15:19])
    shake("picture", new[:, 5:8], new[:, 8:12])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ps5", help="pose.bin from the console")
    parser.add_argument("--headset", help="logcat saved from the headset")
    args = parser.parse_args()
    if args.ps5:
        ps5(args.ps5)
    if args.headset:
        headset(args.headset)


if __name__ == "__main__":
    main()
