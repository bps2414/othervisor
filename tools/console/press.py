#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Presses buttons on the PS5 through the virtual controller of the service, for tests.

    python tools/console/press.py --host PS5 up cross wait:2 right right cross ps:1.2

Each word is a tap of 0.12 s; name:seconds holds it longer. Speaks for the first headset on the list of
allowed ones.
"""

import argparse
import json
import socket
import sys
import time
import urllib.request
from pathlib import Path

sys.dont_write_bytecode = True
sys.path[:0] = [str(Path(__file__).resolve().parents[1] / "simulators"), str(Path(__file__).resolve().parents[2] / "installer")]
import devices  # noqa: E402
import fake_ps5 as proto  # noqa: E402

BUTTONS = {"create": 0, "l3": 1, "r3": 2, "options": 3, "up": 4, "right": 5, "down": 6, "left": 7,
           "l2": 8, "r2": 9, "l1": 10, "r1": 11, "triangle": 12, "circle": 13, "cross": 14, "square": 15,
           "ps": 16, "touchpad": 20}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="address of the PS5 (default: the one remembered)")
    parser.add_argument("--screen", action="store_true", help="asks for the PS5 screen even with a game in VR")
    parser.add_argument("buttons", nargs="+", help=f"wait, {', '.join(BUTTONS)}")
    args = parser.parse_args()
    args.host = devices.console(host=args.host)
    for word in args.buttons:
        if word.partition(":")[0] not in ("wait", *BUTTONS):
            parser.error(f"unknown button: {word}")
    with urllib.request.urlopen(f"http://{args.host}:9780/api/state", timeout=5) as answer:
        paired = json.load(answer)["paired"]
    if not paired:
        raise SystemExit("no headset is allowed yet")
    device, sequence = int(paired[0]["id"], 16), int(time.time() * 100) & 0x7FFFFFFF
    out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def hold(buttons, seconds):
        nonlocal sequence
        end = time.perf_counter() + seconds
        while time.perf_counter() < end:
            sequence += 1
            out.sendto(proto.pack(proto.HUB, 0, device, sequence, buttons, args.screen),
                       (args.host, proto.PORT_SERVICE))
            time.sleep(0.02)

    hold(0, 0.2)
    for word in args.buttons:
        name, _, seconds = word.partition(":")
        hold(0 if name == "wait" else 1 << BUTTONS[name], float(seconds or (1 if name == "wait" else 0.12)))
        hold(0, 0.25)


if __name__ == "__main__":
    main()
