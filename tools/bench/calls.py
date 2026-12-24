#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a game asks of the libraries, recorded on the PS5 (calls=SECONDS in config.ini, ps5/libraries/stream_record.c)
and played back here with the same code (player.c). othervisor.py calls GAME records, othervisor.py pc --calls plays.

    calls.py --build PROGRAM              for Linux
    calls.py --play CALLS --program PROGRAM [--once]
    calls.py --sample SECONDS --program PROGRAM --play OUTPUT     as a simple game would, to try it without a PS5
"""
import argparse
import contextlib
import ftplib
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/simulators")]

HOST = ["-Dvenc_size=host_venc_size", "-Dstream_status=host_status", "-Dstream_fps=host_fps", "-Dnet_may_call=host_may_call",
        "-Dstream_mark=host_mark", "-Wno-incompatible-library-redeclaration"]


def build(target):
    from objects import Objects, work_folder
    out, objects = work_folder("calls"), Objects()
    flags = ["-g", "-O1", "-mavx2", "-Wall", "-Wextra", "-Ips5/libraries", "-Iprotocol", "-DOTHERVISOR_HOST", '-DSTREAM_FOLDER="data"']
    sources = [("tools/bench/player.c", []), ("tests/host.c", HOST)] + \
        [(f"ps5/libraries/{name}.c", []) for name in ("stream_net", "stream_pose", "stream_pad", "stream_sound", "stream_config",
                                                      "stream_image", "stream_record", "common")]
    made = objects.compile_all([("clang-18", [*flags, *options], source, out / f"{Path(source).stem}.o") for source, options in sources])
    done = subprocess.run(["clang-18", *map(str, made), "-lpthread", "-lm", "-o", str(target)], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(done.stderr[-4000:])


def play(args):
    """In a folder of its own, with the pictures of the test video."""
    import fake_ps5
    from bench.pc import test_video
    from objects import work_folder
    video = test_video(work_folder("pc"))
    pictures = video.with_suffix(".pictures")
    if not pictures.exists():
        partial = pictures.with_suffix(f".{os.getpid()}")
        partial.write_bytes(b"".join(struct.pack("<3I", i, key, len(body)) + body for i, (key, body) in
                                     enumerate(fake_ps5.split_frames(video.read_bytes(), False))))
        partial.replace(pictures)
    folder = Path(tempfile.mkdtemp(prefix="othervisor-calls-"))
    (folder / "data").mkdir()
    program, calls = Path(args.program).resolve(), Path(args.play).resolve()
    command = [str(program), "sample", str(args.sample), str(pictures)] if args.sample else \
        [str(program), "play", str(calls), str(pictures), *(["once"] if args.once else [])]
    running = subprocess.Popen(command, cwd=folder, env=os.environ | {"OTHERVISOR_LOG": "1"})
    for name in (signal.SIGINT, signal.SIGTERM):
        signal.signal(name, lambda *_: running.send_signal(signal.SIGINT))
    code = running.wait()
    if args.sample and not code:
        shutil.copy2(folder / "data/calls.bin", calls)
    shutil.rmtree(folder, ignore_errors=True)
    return code


def record(ps5, title, seconds, output):
    """Plays the game with a fake headset while the PS5 writes, and brings the file."""
    from . import rounds
    from .base import LOGS, Problem, othervisor
    seconds = min(600, seconds)
    output = output or LOGS / f"{time.strftime('%Y%m%d-%H%M%S')}-{title}.calls"
    output.parent.mkdir(parents=True, exist_ok=True)
    path = f"{othervisor.LOGS}/calls.bin"
    with rounds.Station(ps5):
        with ps5.ftp() as ftp:
            if "calls.bin" in (othervisor.listing(ftp, othervisor.LOGS) or {}):
                ftp.delete(path)  # one of before must not pass for this one
        folder = rounds.new_folder(title)
        result = rounds.play(ps5, rounds.Fake(ps5, folder), title, seconds, folder, settings=[f"calls={seconds + 150}"])
        data = ps5.fetch(path)
        if not data:
            raise Problem("the PS5 wrote no calls: " + ("; ".join(one["text"] for one in result["problems"]) or
                                                        "are the libraries there the ones built here?"))
        output.write_bytes(data)
        with contextlib.suppress(ftplib.all_errors), ps5.ftp() as ftp:  # it is here already
            ftp.delete(path)
    return {"file": str(output), "bytes": len(data), "problems": result["problems"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", metavar="PROGRAM")
    parser.add_argument("--play", metavar="CALLS")
    parser.add_argument("--program")
    parser.add_argument("--once", action="store_true", help="ends when the calls end; without it, they start again")
    parser.add_argument("--sample", type=float, metavar="SECONDS", help="records a simple game instead, to the file of --play")
    args = parser.parse_args()
    if args.build:
        return build(args.build)
    if not args.play or not args.program:
        parser.error("--play and --program go together")
    return play(args)


if __name__ == "__main__":
    sys.exit(main())
