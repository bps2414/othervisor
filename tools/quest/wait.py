#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Waits for the headset to answer over adb, wakes it and keeps it on while nobody wears it.

    python tools/quest/wait.py [--serial HEADSET_IP:5555]
    python tools/quest/wait.py --release        gives sleeping and the proximity sensor back

A serial with a port is an adb connection over the network, which is (re)opened while waiting.
"""

import argparse
import subprocess
import time

from hands import find_adb

PROXIMITY = "com.oculus.vrpowermanager."
WAKE = (f"input keyevent KEYCODE_WAKEUP; am broadcast -a {PROXIMITY}prox_close >/dev/null; "
        "svc power stayon true")
RELEASE = f"am broadcast -a {PROXIMITY}automation_disable >/dev/null; svc power stayon false"


def run(command, *args):
    """True if it worked."""
    try:
        return subprocess.run([*command, *args], capture_output=True, timeout=20).returncode == 0
    except subprocess.TimeoutExpired:
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serial", help="adb serial of the headset, or HOST:PORT over the network")
    parser.add_argument("--adb", default=find_adb(), help="adb program (default: ANDROID_HOME or PATH)")
    parser.add_argument("--timeout", type=float, default=600, help="seconds to wait")
    parser.add_argument("--release", action="store_true", help="lets the headset sleep again")
    args = parser.parse_args()
    command = [args.adb, *(["-s", args.serial] if args.serial else [])]
    deadline = time.monotonic() + args.timeout
    while True:
        if args.serial and ":" in args.serial:
            run([args.adb], "connect", args.serial)
        if run(command, "shell", "true"):
            break
        if time.monotonic() > deadline:
            raise SystemExit("the headset did not answer")
        time.sleep(3)
    if not run(command, "shell", RELEASE if args.release else WAKE):
        raise SystemExit("the headset answered but refused the command")
    print("released" if args.release else "awake")


if __name__ == "__main__":
    main()
