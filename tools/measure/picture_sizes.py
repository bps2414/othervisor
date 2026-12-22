#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Size of each compressed picture and which ones are whole, from a video.dump of the headset (how to
get one: tools/measure/picture_shake.py --help).

    uv run --no-project --with numpy python tools/measure/picture_sizes.py video.dump
"""

import argparse
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "simulators"))
import fake_ps5 as proto  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dump", type=Path, help="video.dump from the headset")
    args = parser.parse_args()
    import numpy as np

    data, at, sizes, whole = args.dump.read_bytes(), 0, [], []
    while at + 4 + proto.FRAME.size <= len(data):
        length = int.from_bytes(data[at:at + 4], "little")
        whole.append(proto.FRAME.unpack_from(data, at + 4)[1])
        sizes.append(length)
        at += 4 + proto.FRAME.size + length
    if len(sizes) < 2:
        raise SystemExit("fewer than two pictures in the dump")
    sizes = np.array(sizes) / 1000
    print(f"{len(sizes)} pictures: median {np.median(sizes):.0f} KB, p99 {np.percentile(sizes[1:], 99):.0f}, "
          f"worst {sizes[1:].max():.0f}; whole ones: {np.flatnonzero(whole)}")


if __name__ == "__main__":
    main()
