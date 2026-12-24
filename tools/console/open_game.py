#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One test round on the console, with nobody on the controller: writes the settings, restarts the game,
waits and shows what the game wrote to the log and the state of the streaming.

    python tools/console/open_game.py --host PS5 --title TITLE_ID --seconds 60 video=1
    python tools/console/open_game.py --host PS5 --title TITLE_ID --close

The settings go into config.ini; with none it stays as it is. Needs WSL (or Linux) with the payload SDK
(OTHERVISOR_SDK, as for ps5/service/build.py) and the Othervisor service running.
"""

import argparse
import ftplib
import hashlib
import io
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "installer"))
import devices  # noqa: E402

LOG = "/data/othervisor/libOthervisorStream.log"


def compile_payload(arguments):
    """Runs prospero-clang with these arguments from the repository root, through WSL on Windows."""
    script = 'exec "${OTHERVISOR_SDK:-$HOME/ps5-payload-sdk-0.43}/bin/prospero-clang" ' + arguments + "\n"
    shell = ["wsl", "bash"] if shutil.which("wsl") else ["bash"]
    env = dict(os.environ)
    if os.environ.get("OTHERVISOR_SDK"):
        env["WSLENV"] = ":".join(filter(None, (env.get("WSLENV"), "OTHERVISOR_SDK")))
    (ROOT / "build").mkdir(exist_ok=True)
    subprocess.run(shell, input=script.encode(), cwd=ROOT, env=env, check=True)


def build(title, launch):
    source = (ROOT / "tools/console/launch.c").read_bytes()
    made = ROOT / f"build/launch-{title}-{'open' if launch else 'close'}-{hashlib.sha256(source).hexdigest()[:8]}.elf"
    if not made.exists():
        compile_payload(f"-O1 -Wall '-DTITLE=\"{title}\"' {'-DLAUNCH' if launch else ''} tools/console/launch.c "
                        f"-Wl,--no-as-needed -lSceIpmi -lSceUserService -lSceSystemService -o build/{made.name}.new")
        made.with_name(made.name + ".new").replace(made)
    return made.read_bytes()


def send(host, elf):
    with socket.create_connection((host, 9021), timeout=10) as loader:
        loader.sendall(elf)
        loader.shutdown(socket.SHUT_WR)
        loader.settimeout(45)
        while data := loader.recv(4096):
            for line in data.decode("utf-8", "replace").splitlines():
                if "SceLncUtil" not in line:
                    print("  ps5:", line)


def service(host, path, body=None):
    request = urllib.request.Request(f"http://{host}:9780{path}", data=body,
                                     headers={"X-Othervisor": "1"} if body is not None else {})
    with urllib.request.urlopen(request, timeout=10) as answer:
        return answer.read().decode("utf-8", "replace")


def title_id(text):
    if not re.fullmatch(r"[A-Z]{4}\d{5}", text):
        raise argparse.ArgumentTypeError("a title id is four capital letters and five digits")
    return text


def read_log(host):
    data = io.BytesIO()
    with ftplib.FTP() as ftp:
        ftp.connect(host, 2121, timeout=15)
        ftp.login()
        try:
            ftp.retrbinary(f"RETR {LOG}", data.write)
        except ftplib.error_perm:
            pass
    return data.getvalue().decode("utf-8", "replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", help="address of the PS5 (default: the one remembered)")
    parser.add_argument("--title", required=True, type=title_id, help="title id of the game")
    parser.add_argument("--seconds", type=int, default=60, help="how long to let the game run")
    parser.add_argument("--close", action="store_true", help="only closes the game")
    parser.add_argument("settings", nargs="*", help="key=value lines for config.ini")
    args = parser.parse_args()
    args.host = devices.console(host=args.host)
    if args.close:
        return send(args.host, build(args.title, False))
    if args.settings:
        print("settings:", service(args.host, "/api/config", ("\n".join(args.settings) + "\n").encode()))
    before = len(read_log(args.host))
    send(args.host, build(args.title, True))
    time.sleep(args.seconds)
    log = read_log(args.host)
    log = log[before:] if len(log) >= before else log
    print(re.sub(r"\[OTHERVISOR\] libOthervisorStream ", "", log)[-6000:])
    print("state:", json.loads(service(args.host, "/api/state"))["state"])


if __name__ == "__main__":
    main()
