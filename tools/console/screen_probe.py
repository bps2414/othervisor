#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs tools/console/screen_probe.c on the console and brings back the recorded video.

    python tools/console/screen_probe.py --host PS5 [--seconds 12] [--size 4] [--output logs/screen.h264]
"""

import argparse
import ftplib
from pathlib import Path

import open_game

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="address of the PS5 (default: the one remembered)")
    parser.add_argument("--seconds", type=int, default=12, help="how long to record")
    parser.add_argument("--size", type=int, default=4, help="3 = 720p, 4 = 1080p, 5 = 1440p, 6 = 4K")
    parser.add_argument("--output", type=Path, default=ROOT / "logs/screen.h264", help="file for the video")
    args = parser.parse_args()
    args.host = open_game.devices.console(host=args.host)
    open_game.compile_payload(
        f"-O1 -Wall -Wno-unused-function -DGV_AVCAP_KERNEL_FW -DSECONDS={args.seconds} -DSIZE={args.size} "
        "tools/console/screen_probe.c ps5/service/controller.c ps5/service/capture/gv_avcap.c "
        "-Wl,--no-as-needed -lSceIpmi -lSceUserService -lkernel_sys -lpthread -o build/screen_probe.elf")
    open_game.send(args.host, (ROOT / "build/screen_probe.elf").read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with ftplib.FTP() as ftp, open(args.output, "wb") as out:
        ftp.connect(args.host, 2121, timeout=15)
        ftp.login()
        ftp.retrbinary("RETR /data/othervisor/screen.h264", out.write)
    print(f"{args.output}: {args.output.stat().st_size >> 10} KiB")


if __name__ == "__main__":
    main()
