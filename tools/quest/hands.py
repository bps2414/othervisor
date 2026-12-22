#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plays the hands of whoever wears the headset, over adb, to test the app without wearing it.

    python tools/quest/hands.py panel at:446,220 photo:panel.png b left:1 wait:2

Each word is one action, in order:
    panel                                both sticks clicked with both triggers: opens or closes the panel
    a b x y l3 r3 menu [:seconds]        press a button of the headset controllers
    up down left right [:seconds]        push the left stick
    dup ddown dleft dright               hold menu and push the right stick (D-pad)
    lt rt lg rg [:seconds]               triggers and grips
    at:X,Y[,seconds]                     point at the panel (1280x800) and pull the trigger
    over:X,Y                             only point, for 3 seconds or until the next action
    drag:X,Y,X2                          slide from one place to the other
    wait:seconds    photo:file.png       wait; save what the headset shows

The app reads the system property debug.othervisor.input (test_input in quest/src/main.cpp).
"""

import argparse
import os
import shutil
import subprocess
import time
from pathlib import Path

BUTTONS = {name: 1 << bit for bit, name in enumerate(("a", "b", "x", "y", "l3", "r3", "menu"))}
STICK = {"up": (0, 1), "down": (0, -1), "left": (-1, 0), "right": (1, 0)}
ANALOG = {"lt": 4, "rt": 5, "lg": 6, "rg": 7}
MENU = BUTTONS["menu"]


def find_adb():
    """adb from ANDROID_HOME, else from PATH."""
    home = os.environ.get("ANDROID_HOME")
    if home:
        return str(Path(home) / "platform-tools" / ("adb.exe" if os.name == "nt" else "adb"))
    return shutil.which("adb") or "adb"


class Hands:
    def __init__(self, adb, serial=None):
        self.command = [adb, *(["-s", serial] if serial else [])]
        self.count = int(time.time() * 10) % 10_000_000

    def adb(self, *args, **options):
        return subprocess.run([*self.command, *args], check=True, **options)

    def hold(self, seconds, buttons=0, axes=(0,) * 8, at=(-1, -1), then=0.35):
        """The app sees it for exactly this long, then everything lets go. then=None: does not wait
        for the end, so that the next one takes over."""
        self.count += 1
        value = " ".join(map(str, (self.count, int(seconds * 1000), f"{buttons:x}", *axes, *at)))
        started = time.time()
        self.adb("shell", f"setprop debug.othervisor.input '{value}'")
        if then is not None:
            time.sleep(max(0.0, seconds - (time.time() - started)) + then)

    def play(self, word):
        name, _, rest = word.partition(":")
        axes = [0] * 8
        if name == "panel":
            axes[4] = axes[5] = 1
            self.hold(0.2, BUTTONS["l3"] | BUTTONS["r3"], axes)
        elif name == "wait":
            time.sleep(float(rest or 1))
        elif name == "photo":
            with open(rest, "wb") as file:
                self.adb("exec-out", "screencap", "-p", stdout=file)
        elif name in ("at", "over"):
            x, y, *seconds = map(float, rest.split(","))
            self.hold(3, at=(x, y), then=None)
            time.sleep(0.3)
            if name == "at":
                axes[5] = 1
                self.hold(9, axes=axes, at=(x, y), then=None)
                time.sleep(*(seconds or [0.15]))
                self.hold(0.3, at=(x, y))  # the click counts when the trigger goes up on the button
        elif name == "drag":
            x, y, end = map(float, rest.split(","))
            axes[5] = 1
            self.hold(3, at=(x, y), then=None)
            for i in range(4):
                self.hold(3, axes=axes, at=(x + (end - x) * i / 3, y), then=None)
                time.sleep(0.2)
            self.hold(0.3, at=(end, y))
        elif name in BUTTONS:
            self.hold(float(rest or 0.15), BUTTONS[name])
        elif name in STICK:
            axes[0:2] = STICK[name]
            self.hold(float(rest or 0.15), axes=axes)
        elif name[:1] == "d" and name[1:] in STICK:
            axes[2:4] = STICK[name[1:]]
            self.hold(float(rest or 0.15), MENU, axes)
        elif name in ANALOG:
            axes[ANALOG[name]] = 1
            self.hold(float(rest or 0.15), axes=axes)
        else:
            raise SystemExit(f"unknown action: {word}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("actions", nargs="+", help="actions, in order (list above)")
    parser.add_argument("--serial", help="adb serial of the headset, if more than one device is connected")
    parser.add_argument("--adb", default=find_adb(), help="adb program (default: ANDROID_HOME or PATH)")
    args = parser.parse_args()
    hands = Hands(args.adb, args.serial)
    for action in args.actions:
        hands.play(action)


if __name__ == "__main__":
    main()
