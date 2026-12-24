#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One game from start to end with the fake headset only, nobody touching anything: starts it, answers
its first question, records the VR picture and the PS5 screen, keeps the logs and closes the game.

    python tools/console/validate.py --host PS5 --title TITLE_ID [--seconds 60] [--press up cross] video=1

The PS5 needs the Othervisor service running and this computer on the list of allowed headsets (the fake
one asks on the first run). Needs what tools/console/open_game.py needs. Fails if no picture arrived.
"""

import argparse
import subprocess
import sys
import time
from pathlib import Path

import open_game

ROOT = Path(__file__).resolve().parents[2]
FAKE_HEADSET = ROOT / "tools/simulators/fake_headset.py"
PRESS = ROOT / "tools/console/press.py"
LOGS = ("libOthervisorStream", "libSceHmd2", "othervisor")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="address of the PS5 (default: the one remembered)")
    parser.add_argument("--title", required=True, type=open_game.title_id, help="title id of the game")
    parser.add_argument("--seconds", type=int, default=60, help="how long the fake headset watches (min. 30)")
    parser.add_argument("--press", nargs="+", default=[], metavar="BUTTON",
                        help="words for tools/console/press.py, to answer what the game asks")
    parser.add_argument("--headset", nargs="+", default=[], metavar="OPTION", help="options of fake_headset.py, without the --, as view=1.1,0.9,1.2,1.3 depth=10 hz=120")
    parser.add_argument("--output", type=Path, help="folder for the results (default: logs/validate/TITLE)")
    parser.add_argument("settings", nargs="*", help="key=value lines for config.ini")
    args = parser.parse_args()
    args.host = open_game.devices.console(host=args.host)
    if args.seconds < 30:
        parser.error("--seconds needs at least 30")
    out = args.output or ROOT / "logs/validate" / args.title
    out.mkdir(parents=True, exist_ok=True)
    if args.settings:
        open_game.service(args.host, "/api/config", ("\n".join(args.settings) + "\n").encode())
    open_game.send(args.host, open_game.build(args.title, True))
    time.sleep(10)

    fake = [sys.executable, str(FAKE_HEADSET), "--host", args.host, "--still"]
    for option in args.headset:
        name, _, value = option.partition("=")
        fake += [f"--{name}", *value.split(",")]
    with open(out / "vr.txt", "w", encoding="utf-8") as report:
        headset = subprocess.Popen([*fake, "--head-turns", str(args.seconds // 2), "--press",
                                    f"{args.seconds - 25}:options:1.5", "--seconds", str(args.seconds),
                                    "--output", str(out / "vr")], stdout=report, stderr=subprocess.STDOUT)
        time.sleep(5)
        if args.press:
            subprocess.run([sys.executable, str(PRESS), "--host", args.host, *args.press])
        failed = headset.wait(args.seconds + 20)
    with open(out / "screen.txt", "w", encoding="utf-8") as report:
        subprocess.run([*fake, "--screen", "--seconds", "14", "--output", str(out / "screen")],
                       stdout=report, stderr=subprocess.STDOUT, timeout=60)

    for name in LOGS:
        (out / f"{name}.log").write_text(open_game.service(args.host, f"/api/log?name={name}"), "utf-8")
    (out / "state.json").write_text(open_game.service(args.host, "/api/state"), "utf-8")
    open_game.send(args.host, open_game.build(args.title, False))
    print((out / "vr.txt").read_text("utf-8", "replace")[-2000:])
    print(f"results in {out}")
    if failed:
        raise SystemExit("no VR picture arrived")


if __name__ == "__main__":
    main()
