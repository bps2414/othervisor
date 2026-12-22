#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Where the delay of each picture goes, from the headset log:

    adb shell setprop debug.othervisor.trace 1
    adb logcat -s Othervisor > logcat.txt
    uv run --no-project --with numpy python tools/measure/stages.py logcat.txt
"""

import argparse
import re
from pathlib import Path

NAMES = ("drawn to arrived", "decoding", "waiting its turn", "headset until shown")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path, help="logcat saved from the headset")
    args = parser.parse_args()
    import numpy as np

    rows = np.array([[float(v) for v in m.group(1).split()] for m in
                     re.finditer(r"stages ((?:-?[\d.]+ ?){4})", args.log.read_text("utf-8", "replace"))])
    if not len(rows):
        raise SystemExit("no 'stages' line in the log")
    for name, column in zip(NAMES, rows.T):
        print(f"  {name:20} median {np.median(column):5.1f}, 5-95% {np.percentile(column, 5):5.1f} to "
              f"{np.percentile(column, 95):5.1f}, p99 {np.percentile(column, 99):5.1f} ms")
    print(f"  {'all':20} median {np.median(rows.sum(1)):5.1f} ms, {len(rows)} pictures")


if __name__ == "__main__":
    main()
