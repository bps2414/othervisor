# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds, keeps the versions that were tried, and sends only what is different from what the devices have."""
import contextlib
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from .base import ROOT, Problem, othervisor, say

DIST, VERSIONS = ROOT / "dist", ROOT / "build/versions"
PARTS = {"libraries": othervisor.LIBS, "service": ("othervisor.elf",), "quest": ("Othervisor.apk",)}
FILES = tuple(name for names in PARTS.values() for name in names)
COMMANDS = {"libraries": ["ps5/libraries/build.py"], "service": ["ps5/service/build.py"], "quest": ["quest/build.py"]}
KEPT = 12


def linux(script):
    """Python of Linux: this one, or the one in WSL."""
    return [sys.executable, *script] if os.name != "nt" else ["wsl", "python3", *script]


def build(parts=tuple(PARTS)):
    """Builds these parts side by side. The names of the files that came out different."""
    before = {name: digest(DIST / name) for name in FILES}

    def one(part):
        command = [sys.executable, *COMMANDS[part]] if part == "quest" else linux(COMMANDS[part])
        started = time.monotonic()
        done = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace")
        text = (done.stdout + done.stderr).strip()
        if done.returncode:
            raise Problem(f"{part} did not build\n{text[-6000:]}")
        for line in text.splitlines():
            if "warning:" in line or "error:" in line:
                say(line)
        say(f"{part}: built in {time.monotonic() - started:.1f} s")

    with ThreadPoolExecutor() as pool:
        list(pool.map(one, parts))
    return [name for part in parts for name in PARTS[part] if digest(DIST / name) != before[name]]


def digest(path):
    try:
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()
    except OSError:
        return None


# ---- versions ----


def git(*args):
    done = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return done.stdout.strip() if not done.returncode else ""


def current(folder=DIST):
    """The name of what is in dist/: a hash of its files."""
    sums = [digest(folder / name) for name in FILES]
    if None in sums:
        raise Problem("not everything is built: othervisor.py build")
    return hashlib.sha256("".join(sums).encode()).hexdigest()[:12]


def keep():
    """Keeps what is in dist/ to go back to. Its name."""
    name = current()
    folder = VERSIONS / name
    if not (folder / "version.json").exists():
        folder.mkdir(parents=True, exist_ok=True)
        for file in FILES:
            shutil.copy2(DIST / file, folder / file)
        changed = git("status", "--porcelain", "--untracked-files=no")
        write(folder, {"name": name, "time": int(time.time()), "commit": git("rev-parse", "--short", "HEAD"),
                       "subject": git("log", "-1", "--format=%s"), "changed": bool(changed), "good": None})
        old = sorted(versions(), key=lambda one: (one["good"] is True, one["time"]))
        for one in old[:max(0, len(old) - KEPT)]:
            if one["name"] != name:
                shutil.rmtree(VERSIONS / one["name"], ignore_errors=True)
    return name


def write(folder, facts):
    (folder / "version.json").write_text(json.dumps(facts, indent=1) + "\n", encoding="utf-8")


def versions():
    """What was kept, the newest first."""
    found = []
    for path in VERSIONS.glob("*/version.json"):
        with contextlib.suppress(OSError, ValueError):
            found.append(json.loads(path.read_text(encoding="utf-8")))
    return sorted(found, key=lambda one: -one["time"])


def judge(name, good):
    """A round with this version went well, or did not."""
    path = VERSIONS / name / "version.json"
    if path.exists():
        write(path.parent, json.loads(path.read_text(encoding="utf-8")) | {"good": good})


def restore(name=None):
    """Puts a kept version back in dist/: that one, or the last good one that is not the one there."""
    now = current() if all((DIST / file).exists() for file in FILES) else None
    known = versions()
    if name:
        chosen = [one for one in known if one["name"].startswith(name)]
    else:
        chosen = [one for one in known if one["good"] and one["name"] != now]
    if not chosen:
        raise Problem(f"no version {name} was kept" if name else "no other version is known to work: a round marks them")
    for file in FILES:
        shutil.copy2(VERSIONS / chosen[0]["name"] / file, DIST / file)
    return chosen[0]


# ---- on the devices ----


def quietly(function, *args):
    """What the installer prints goes to the same place as everything here."""
    told = io.StringIO()
    try:
        with contextlib.redirect_stdout(told):
            return function(*args)
    finally:
        for line in told.getvalue().splitlines():
            say("  " + line)


def different(ps5=None, quest=None):
    """The files that the devices do not have as they are in dist/. None for what could not be told."""
    out = {}
    if ps5:
        with ps5.ftp() as ftp:
            for name in othervisor.LIBS:
                out[name] = othervisor.fetch_exact(ftp, f"{othervisor.FAKELIB}/{name}") != (DIST / name).read_bytes()
            out["othervisor.elf"] = othervisor.fetch(ftp, f"{othervisor.SERVICE}/othervisor.elf") != \
                (DIST / "othervisor.elf").read_bytes()
    if quest:
        path = quest.shell(f"pm path {othervisor.PACKAGE}").removeprefix("package:").strip()
        there = quest.shell(f"sha256sum {path}").split(" ")[0] if path else None
        out["Othervisor.apk"] = there != digest(DIST / "Othervisor.apk")
    return out


def install(ps5=None, quest=None):
    """Sends what is different, checked, and starts it. The names of what went."""
    othervisor.require(FILES if ps5 and quest else (*othervisor.LIBS, "othervisor.elf") if ps5 else ("Othervisor.apk",))
    sent = [name for name, differs in different(ps5, quest).items() if differs]
    libraries = [name for name in sent if name in othervisor.LIBS]
    if ps5 and (libraries or "othervisor.elf" in sent):
        with ps5.ftp() as ftp:
            if othervisor.listing(ftp, othervisor.SERVICE) is None:  # the first time: everything around it too
                quietly(othervisor.install, ftp, ps5.host, None)
                libraries = []
            else:
                othervisor.check_libraries(ftp)
                for name in libraries:
                    othervisor.send(ftp, f"{othervisor.FAKELIB}/{name}", (DIST / name).read_bytes(), direct=False)
                if "othervisor.elf" in sent:
                    quietly(othervisor.install_service, ftp, ps5.host)
    if quest and "Othervisor.apk" in sent:
        code, text = quest.adb("install", "-r", DIST / "Othervisor.apk", seconds=180)
        if "UPDATE_INCOMPATIBLE" in text:  # a released one: another key, and Android only changes it by erasing its settings
            there, here = quest.facts()["app"], (ROOT / "quest/VERSION").read_text().strip()
            if there != here:
                raise Problem(f"the app on the headset is the released {there}, signed with another key: install the released {here} "
                              "over it, or uninstall it first, which erases its settings")
            say(f"the headset stays with the released {there}, signed with another key: what changed here in the app is not in it")
            sent.remove("Othervisor.apk")
        elif code or "Success" not in text:
            raise Problem(f"the headset refused the app: {text}")
    say("sent: " + ", ".join(sent) if sent else "the devices already have this version")
    return sent
