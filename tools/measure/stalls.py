#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Where the pictures that stay too long on the headset screen come from (the rhythm), from its log:

    adb shell setprop debug.othervisor.trace 1
    adb logcat -s Othervisor > logcat.txt
    uv run --no-project --with numpy python tools/measure/stalls.py logcat.txt
"""

import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path, help="logcat saved from the headset")
    parser.add_argument("--held", type=float, default=25, help="a picture held longer than this is a stall, in ms")
    parser.add_argument("--show", type=int, default=60, help="how many stalls to list")
    args = parser.parse_args()
    import numpy as np

    with args.log.open(errors="replace") as file:
        rows = [line.split("trace ")[1].split() for line in file if " trace " in line]
    if len(rows) < 2:
        raise SystemExit("no 'trace' lines in the log")
    at = np.array([int(r[0]) for r in rows]) / 1000
    frame = np.array([int(r[1]) for r in rows])
    drawn = np.array([int(r[3]) for r in rows]) / 1000
    start = last = at[0]
    stalls = []
    for i in np.flatnonzero(np.diff(frame)) + 1:
        hold = at[i] - last
        if hold > args.held:
            stalls.append((last - start, hold, frame[i] - frame[i - 1], drawn[i] - drawn[i - 1],
                           at[i] - drawn[i]))
        last = at[i]
    print(f"{len(stalls)} stalls in {(at[-1] - start) / 1000:.0f} s; refresh gaps above 12 ms: "
          f"{(np.diff(at) > 12).sum()}")
    for stall in stalls[:args.show]:
        print("  at %8.0f ms: held %4.0f ms, frames %+d, drawn %4.0f ms apart, next one shown %3.0f ms after drawn"
              % stall)


if __name__ == "__main__":
    main()
