#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Installs, removes and checks Othervisor on the PS5 and on the Quest.

    uv run othervisor.py install     libraries, service and shortcut on the PS5; app on the headset over USB
    uv run othervisor.py uninstall   gives the PS5 back as it was; the settings in /data/othervisor stay
    uv run othervisor.py status      checks what is installed, the service, the game and the headsets
    uv run othervisor.py klog        shows the calls live (Ctrl+C to stop)
    uv run othervisor.py log         downloads the logs kept on the console
    uv run othervisor.py find        the PS5s and headsets around, and which ones are yours
    uv run othervisor.py remember    this PS5 and this headset are yours: from then on they are found by themselves
    uv run othervisor.py forget NAME

The address of the PS5 comes from --host, from the PS5_HOST variable or from what remember kept. Repeating install
or uninstall is always safe. In the source tree there are more commands, to build, test and measure: othervisor.py
help. A device that you did not give the address of, or remember, is never changed.
A console that still has the versions called AnyVR is brought to the new names by install.
"""

import argparse
import ftplib
import http.client
import io
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "installer"))
import devices  # noqa: E402

FAKELIB = "/data/shadowmount/fakelib"
CONFIG = "/data/shadowmount/config.ini"
LOGS = "/data/othervisor"
LIBS = ("libSceHmd2.sprx", "libSceVrTracker2.sprx", "libSceVrSetupDialog.sprx",
        "libOthervisorStream.sprx")
# Text of ours that is in the four libraries. The prefix of the log is not: the compiler takes it apart.
MARK = b"Othervisor: %s loaded in %s"

PLDMGR = "/data/pldmgr"
AUTOLOAD = f"{PLDMGR}/autoload.txt"
SERVICE = f"{PLDMGR}/payloads/local/othervisor"
WAIT_LINE, SERVICE_LINE = b"!3000", b"local/othervisor"
SHORTCUT = "/user/app/OTHV00001"
PACKAGE = "dev.othervisor.quest"
FTP_PORT, LOADER_PORT, WEB_PORT = 2121, 9021, 9780
START_TIMEOUT = 30
POLL = 0.5  # seconds between two questions while waiting

# What the versions called AnyVR left behind.
OLD_LOGS = "/data/anyvr"
OLD_LIB = "libAnyVrStream.sprx"
OLD_MARK = b"[ANYVR] "
OLD_SERVICE = f"{PLDMGR}/payloads/local/anyvrd"
OLD_LINE = b"local/anyvrd"
OLD_SHORTCUT = "/user/app/ANYV00001"
OLD_PACKAGE = "dev.anyvr.quest"
OLD_SETTINGS = {"config.ini": "config.ini", "pareados.txt": "paired.txt", "paired.txt": "paired.txt"}

BUILD = {name: "python3 ps5/libraries/build.py (in WSL)" for name in LIBS}
BUILD["othervisor.elf"] = "python3 ps5/service/build.py (in WSL)"
BUILD["Othervisor.apk"] = "uv run --no-project python quest/build.py"


OWN = ("install", "uninstall", "klog", "log", "find", "remember", "forget")  # what the installer does by itself

on_step = None  # the installer with a window follows the steps through this


@contextmanager
def step(name):
    """A failure in here says where it stopped."""
    if on_step:
        on_step(name)
    try:
        yield
    except (SystemExit, *ftplib.all_errors) as error:
        raise SystemExit(f"Stopped at: {name}. {error}\n"
                         "Fix it and repeat the same command: nothing already done is lost or doubled.")


def require(names):
    missing = [name for name in names if not (ROOT / "dist" / name).exists()]
    if missing:
        lines = "\n".join(f"  dist/{name}: {BUILD[name]}" for name in missing)
        raise SystemExit(f"Nothing was changed. These have to be built first:\n{lines}")


# ---- files of the PS5 ----


class Ftp(ftplib.FTP):
    def delete(self, filename):
        """ftpsrv answers 226 to DELE, which ftplib takes for a failure; any 2xx is a success."""
        return self.voidcmd("DELE " + filename)


def connect(host):
    ftp = Ftp()
    try:
        ftp.connect(host, FTP_PORT, timeout=10)
        ftp.login()
    except ftplib.all_errors as error:
        raise SystemExit(f"no FTP at {host}:{FTP_PORT} ({error}). Is the PS5 on, with homebrew running?")
    return ftp


def fetch(ftp, path):
    """The contents of the file, or None if it does not exist."""
    data = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {path}", data.write)
    except ftplib.error_perm:
        return None
    return data.getvalue()


def fetch_exact(ftp, path):
    """Like fetch, but without ftpsrv decrypting SELF files on the way (the SELF command toggles that)."""
    try:
        toggled = "disabled" in ftp.sendcmd("SELF").lower()
        if not toggled:
            ftp.sendcmd("SELF")  # it was off already: back to how it was
    except ftplib.Error:
        toggled = False  # another FTP server, which delivers the file as it is
    try:
        return fetch(ftp, path)
    finally:
        if toggled:
            ftp.sendcmd("SELF")


def make_folder(ftp, path):
    try:
        ftp.mkd(path)
    except ftplib.error_perm:
        pass  # already there; if not, the next upload fails with the reason


def listing(ftp, folder):
    """{name: (is a folder, size)}, or None if the folder does not exist. ftpsrv does not take NLST."""
    try:
        ftp.cwd(folder)
    except ftplib.error_perm:
        return None
    lines = []
    ftp.retrlines("LIST", lines.append)
    ftp.cwd("/")
    found = {}
    for fields in (line.split(None, 8) for line in lines):
        if len(fields) == 9 and fields[8] not in (".", ".."):
            found[fields[8]] = (fields[0].startswith("d"), int(fields[4]))
    return found


def send(ftp, path, data, direct=True):
    """Uploads on the side, checks and swaps at the end: writing over it would take an open game down, and a
    connection lost halfway would ruin the file. direct: if the server does not rename, write in place."""
    name = path.rsplit("/", 1)[1]
    upload = f"{LOGS}/{name}.new"
    ftp.storbinary(f"STOR {upload}", io.BytesIO(data))
    if fetch_exact(ftp, upload) != data:
        raise SystemExit(f"{name}: the copy on the PS5 came out different; the old file was not replaced.")
    try:
        ftp.rename(upload, path)
    except ftplib.Error:
        if not direct:
            raise
        ftp.storbinary(f"STOR {path}", io.BytesIO(data))
        ftp.delete(upload)
    if fetch_exact(ftp, path) != data:
        raise SystemExit(f"{path} is different from what was sent.")


def remove(ftp, folder, names):
    """Deletes only the files named, and the folder if it ends up empty."""
    found = listing(ftp, folder)
    if found is None:
        return False
    for name in names:
        if name in found:
            ftp.delete(f"{folder}/{name}")
    if set(found) - set(names):
        print(f"{folder}: has files that are not ours, the folder stays")
    else:
        ftp.rmd(folder)
    return True


def remove_tree(ftp, folder):
    for name, (is_folder, _) in (listing(ftp, folder) or {}).items():
        if is_folder:
            remove_tree(ftp, f"{folder}/{name}")
        else:
            ftp.delete(f"{folder}/{name}")
    ftp.rmd(folder)


# ---- autoload.txt ----

def autoload_add(data):
    if any(line.strip() == SERVICE_LINE for line in data.splitlines()):
        return data
    end = b"\r\n" if b"\r\n" in data else b"\n"
    lines = WAIT_LINE + end + SERVICE_LINE
    # With no line break at the end, it stays without: that way it can be undone byte by byte.
    return data + (lines + end if not data or data.endswith(b"\n") else end + lines)


def autoload_remove(data, ours=SERVICE_LINE):
    kept = []
    lines = data.splitlines(keepends=True)
    for line in lines:
        if line.strip() == ours:
            if kept and kept[-1].strip() == WAIT_LINE:
                kept.pop()
        else:
            kept.append(line)
    result = b"".join(kept)
    if len(kept) < len(lines) and not lines[-1].endswith(b"\n") and lines[-1].strip() == ours:
        result = result.removesuffix(b"\n").removesuffix(b"\r")
    return result


def autoload_read(ftp):
    """The contents, or None if the file does not exist. A failed read never passes for "does not exist"."""
    entry = (listing(ftp, PLDMGR) or {}).get("autoload.txt")
    if entry is None:
        return None
    data = fetch_exact(ftp, AUTOLOAD)
    if data is None or len(data) != entry[1]:
        raise SystemExit(f"{AUTOLOAD} was not read whole; it was not changed.")
    return data


# ---- service ----

def service(host, path, post=False):
    """(code, text), or None if nobody answers."""
    connection = http.client.HTTPConnection(host, WEB_PORT, timeout=30 if post else 5)
    headers = {"X-Othervisor": "1", "X-AnyVR": "1"} if post else {}
    try:
        connection.request("POST" if post else "GET", path, headers=headers)
        answer = connection.getresponse()
        return answer.status, answer.read().decode("utf-8", "replace")
    except (OSError, http.client.HTTPException):
        return None
    finally:
        connection.close()


def service_state(host, path="/api/state", mark="headsets"):
    answer = service(host, path)
    try:
        state = json.loads(answer[1]) if answer and answer[0] == 200 else None
    except ValueError:
        return None
    return state if isinstance(state, dict) and mark in state else None


def old_service_state(host):
    """The same for the service of the versions called AnyVR."""
    return service_state(host, "/api/estado", "oculos")


def wait_for(check):
    deadline = time.monotonic() + START_TIMEOUT
    while not (result := check()) and time.monotonic() < deadline:
        time.sleep(POLL)
    return result


def stop_service(host):
    """The one running leaves first, so that the next answer really is from the new one."""
    if service_state(host) is not None:
        service(host, "/api/quit", post=True)
    elif old_service_state(host) is not None:
        service(host, "/api/sair", post=True)
    else:
        return True
    return wait_for(lambda: service(host, "/api/state") is None)


def start_service(host, elf, state=service_state):
    try:
        loader = socket.create_connection((host, LOADER_PORT), timeout=10)
    except OSError as error:
        raise SystemExit(f"no payload loader at {host}:{LOADER_PORT} ({error}). "
                         "Is the ELF loader running?")
    with loader:
        if not stop_service(host):
            raise SystemExit("the old service did not want to leave.")
        loader.sendall(elf)
        loader.shutdown(socket.SHUT_WR)
        loader.settimeout(2)
        try:
            while loader.recv(4096):  # closing too early may cut the upload short
                pass
        except OSError:
            pass
    if not wait_for(lambda: state(host)):
        raise SystemExit(f"the ELF was sent, but http://{host}:{WEB_PORT} did not answer "
                         f"in {START_TIMEOUT} s.")


def install_service(ftp, host):
    elf = (ROOT / "dist/othervisor.elf").read_bytes()
    with step("copying the service"):
        for folder in (f"{PLDMGR}/payloads", f"{PLDMGR}/payloads/local", SERVICE):
            make_folder(ftp, folder)
        meta = {"schema": 2, "kind": "local", "filename": "othervisor.elf",
                "installed_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
                "origin": "web_upload", "origin_detail": ""}
        send(ftp, f"{SERVICE}/othervisor.elf", elf)
        send(ftp, f"{SERVICE}/meta.json", json.dumps(meta).encode())
        print("service: copied and checked")
    with step("turning the service on in autoload.txt"):
        old = autoload_read(ftp)
        new = autoload_add(autoload_remove(old or b"", OLD_LINE))
        if new == old:
            print("autoload.txt: already had the service")
        else:
            if old is not None:
                backup = f"{LOGS}/autoload-{time.strftime('%Y%m%d-%H%M%S')}.txt"
                send(ftp, backup, old)
                print(f"autoload.txt: original kept at {backup}")
            send(ftp, AUTOLOAD, new)
            print("autoload.txt: service added at the end")
    with step("starting the service"):
        start_service(host, elf)
        print(f"service: running at http://{host}:{WEB_PORT}")
    code, text = service(host, "/api/shortcut", post=True) or (0, "no answer")
    print("shortcut: created in the Media tab of the home screen" if code == 200 else
          f"warning: the shortcut was not created ({text}); the page opens at the address above")
    if "config.ini" in (listing(ftp, LOGS) or {}):
        print("config.ini: kept as it was")
    else:
        code, text = service(host, "/api/setup", post=True) or (0, "no answer")
        print("config.ini: created with the recommended quality" if code == 200 else
              f"warning: config.ini was not created ({text}); choose the quality on the page")


def remove_shortcut(ftp, host):
    state = service_state(host)
    shortcut = listing(ftp, SHORTCUT) is not None
    if state is None and shortcut:
        # Only the service knows how to take the shortcut out of the system: it runs for a moment.
        elf = ROOT / "dist/othervisor.elf"
        elf = elf.read_bytes() if elf.exists() else fetch_exact(ftp, f"{SERVICE}/othervisor.elf")
        if elf is None:
            raise SystemExit("the shortcut exists, but the service that removes it is missing: build "
                             f"dist/othervisor.elf with {BUILD['othervisor.elf']}.")
        start_service(host, elf)
        state = service_state(host)
    if state is None:
        print("shortcut: was not installed")
        return
    code, text = service(host, "/api/shortcut?remove=1", post=True) or (0, "no answer")
    if code == 200:
        print("shortcut: removed")
    else:
        print(f"warning: the shortcut was not removed ({text}); delete Othervisor in the Media tab of the home screen"
              if shortcut or state.get("shortcut") else "shortcut: was not installed")


def uninstall_service(ftp, host):
    with step("removing the shortcut"):
        remove_shortcut(ftp, host)
    with step("stopping the service"):
        if not stop_service(host):
            raise SystemExit("the service did not want to leave.")
        print("service: stopped")
    with step("taking the service out of autoload.txt"):
        old = autoload_read(ftp)
        new = autoload_remove(autoload_remove(old or b""), OLD_LINE)
        if old is None or new == old:
            print("autoload.txt: did not have the service")
        elif not new and not any(name.startswith("autoload-") for name in listing(ftp, LOGS) or {}):
            ftp.delete(AUTOLOAD)  # no original kept: we were the ones who created it
            print("autoload.txt: removed, it only had the service")
        else:
            make_folder(ftp, LOGS)  # the upload goes through it
            send(ftp, AUTOLOAD, new)
            print("autoload.txt: our lines are out, the rest is the same")
    with step("deleting the service"):
        print("service: deleted" if remove(ftp, SERVICE, ("othervisor.elf", "meta.json"))
              else "service: was not installed")


# ---- the versions called AnyVR ----

def remove_old_service(ftp, host):
    """Their shortcut, which only their own service can take out, and the service. The line in autoload.txt
    goes together with ours."""
    if listing(ftp, OLD_SHORTCUT) is not None:
        problem = ""
        if old_service_state(host) is None:
            elf = fetch_exact(ftp, f"{OLD_SERVICE}/anyvrd.elf")
            try:
                if elf is None:
                    raise SystemExit("its service is gone")
                start_service(host, elf, old_service_state)
            except SystemExit as error:
                problem = str(error)
        if not problem:
            code, text = service(host, "/api/atalho?remover=1", post=True) or (0, "no answer")
            problem = "" if code == 200 else text
        print("old AnyVR shortcut: removed" if not problem else
              f"warning: the old AnyVR shortcut stayed ({problem}); delete it in the Media tab of the home screen")
    if old_service_state(host) is not None and not stop_service(host):
        raise SystemExit("the old service did not want to leave.")
    if remove(ftp, OLD_SERVICE, ("anyvrd.elf", "meta.json")):
        print("old AnyVR service: deleted")


def remove_old_library(ftp):
    data = fetch(ftp, f"{FAKELIB}/{OLD_LIB}")
    if data and OLD_MARK in data:
        ftp.delete(f"{FAKELIB}/{OLD_LIB}")
        print(f"{OLD_LIB}: removed")


def move_old_data(ftp):
    """Settings and paired headsets go to the new folder; the service then updates the names inside."""
    if listing(ftp, OLD_LOGS) is None or "config.ini" in (listing(ftp, LOGS) or {}):
        return
    try:
        ftp.rename(OLD_LOGS, LOGS)  # only takes the place of a folder that is missing or empty
        print(f"{OLD_LOGS}: moved to {LOGS}")
        return
    except ftplib.Error:
        pass
    make_folder(ftp, LOGS)
    files = dict(OLD_SETTINGS)
    for folder in ("perfis", "profiles"):
        for name in listing(ftp, f"{OLD_LOGS}/{folder}") or {}:
            make_folder(ftp, f"{LOGS}/profiles")
            files[f"{folder}/{name}"] = f"profiles/{name}"
    for name, new in files.items():
        data = fetch(ftp, f"{OLD_LOGS}/{name}")
        if data is not None:
            send(ftp, f"{LOGS}/{new}", data)
    print(f"{OLD_LOGS}: settings copied to {LOGS}; the old folder stays")


# ---- headset ----

def adb(*args):
    """(code, text), or None without adb."""
    program = devices.find_adb()
    if not program:
        return None
    try:
        done = subprocess.run([program, *map(str, args)], capture_output=True, text=True,
                              errors="replace", timeout=300)
    except (OSError, subprocess.TimeoutExpired) as error:
        return 1, str(error)
    return done.returncode, (done.stdout + done.stderr).strip()


def quests():
    """("ready" | "unauthorized" | "none" | "noadb", serial numbers)."""
    answer = adb("devices", "-l")
    if answer is None:
        return "noadb", []
    devices = [line.split() for line in answer[1].splitlines() if len(line.split()) > 1]
    # Only a Quest: a phone connected to the same PC does not get the app.
    found = [fields[0] for fields in devices
             if fields[1] == "device" and any(f.startswith("model:Quest") for f in fields)]
    if found:
        return "ready", found
    return "unauthorized" if any(fields[1] == "unauthorized" for fields in devices) else "none", []


NO_QUEST = {"noadb": "adb not found (Android platform-tools in PATH or ANDROID_HOME)",
            "unauthorized": "allow this computer inside the headset (USB debugging)",
            "none": "no Quest connected over adb (developer mode on and a USB cable)"}


def install_headset():
    """None if it worked; otherwise (reason, True if only the headset is missing)."""
    state, found = quests()
    if state != "ready":
        return NO_QUEST[state], True
    for serial in found:
        code, text = adb("-s", serial, "install", "-r", ROOT / "dist/Othervisor.apk")
        if "INSTALL_FAILED_UPDATE_INCOMPATIBLE" in text:
            return ("the Othervisor on the headset was signed with another key and does not take this one over "
                    "it. Build with the old key (OTHERVISOR_KEY) or remove the app yourself, which deletes "
                    f"its data: adb -s {serial} uninstall {PACKAGE}"), False
        if code or "Success" not in text:
            return f"adb refused the app: {text}", False
        print(f"headset {serial}: Othervisor installed")
        if headset_has_app(OLD_PACKAGE, "-s", serial):
            print(f"headset {serial}: the old AnyVR app is still there and uses the same network port. "
                  f"To remove it: adb -s {serial} uninstall {OLD_PACKAGE}")
    return None


def headset_has_app(package=PACKAGE, *device):
    """True, False, or None when there is no single Quest to ask."""
    answer = adb(*device, "shell", "pm", "path", package)
    if answer is None or (answer[0] and answer[1]):
        return None
    return "package:" in answer[1]


def next_step(host):
    """Checks both sides after the install and says the one thing to do now."""
    state = service_state(host)
    app = headset_has_app()
    paired = bool(state and state.get("paired"))
    checks = [("service on the PS5", state is not None),
              ("libraries on the PS5", bool(state and state.get("libraries"))),
              ("app on the headset", app), ("headset allowed", paired)]
    print("\nCheck:")
    for name, good in checks:
        print(f"  {name}: {'ok' if good else 'missing' if good is False else 'could not tell'}")
    if state is None or not state.get("libraries"):
        step_now = "run install again; if it repeats, restart the PS5 and its homebrew."
    elif not app and not paired:
        step_now = "connect the Quest over USB (developer mode) and run: install --only headset"
    elif not paired:
        step_now = ("open Othervisor on the headset, on the same network as the PS5, and allow it on the page "
                    f"http://{host}:{WEB_PORT}")
    else:
        step_now = "open Othervisor on the headset and use Test and set up, in the Connection tab."
    print(f"Next step: {step_now}")


# ---- commands ----

def installed(ftp):
    """{name: "ours" | "foreign" | None}"""
    state = {}
    for name in LIBS:
        data = fetch(ftp, f"{FAKELIB}/{name}")
        state[name] = None if data is None else "ours" if MARK in data or OLD_MARK in data else "foreign"
    return state


def service_status(ftp, host):
    files = listing(ftp, SERVICE)
    print("service:", "installed" if files and "othervisor.elf" in files else "not installed")
    if listing(ftp, OLD_SERVICE) is not None:
        print("service: the old AnyVR one is still there; install replaces it")
    if listing(ftp, PLDMGR) is None:
        print(f"pldmgr: {PLDMGR} not found")
    else:
        lines = (autoload_read(ftp) or b"").splitlines()
        print("autoload.txt:", "starts the service" if SERVICE_LINE in map(bytes.strip, lines)
              else "without the service")
    print("config.ini:", "exists" if "config.ini" in (listing(ftp, LOGS) or {}) else "does not exist")
    state = service_state(host)
    if state is None:
        print(f"http://{host}:{WEB_PORT}: no answer")
        return
    print(f"http://{host}:{WEB_PORT}: running; shortcut {'created' if state.get('shortcut') else 'absent'}")
    game = state.get("game")
    print("game:", f"{game['name']} ({game['title']})" if game else "none")
    for headset in state["headsets"]:
        print(f"headset: {headset['name']} at {headset['ip']}, seen "
              f"{max(0, state.get('now', 0) - headset['seen'])} s ago")
    if not state["headsets"]:
        print("headset: none on the network")


def status(ftp):
    for name, state in installed(ftp).items():
        print(f"{name}: {state or 'not installed'}")
    config = fetch(ftp, CONFIG)
    if config is None:
        print(f"ShadowMount+: {CONFIG} not found")
        return
    section = re.search(r"^\[fakelib\](.*?)(?=^\[|\Z)", config.decode("utf-8", "replace"),
                        re.M | re.S | re.I)
    lines = [line.strip() for line in (section[1] if section else "").splitlines()]
    active = [line for line in lines if line and line[0] not in ";#"]
    print("ShadowMount+ [fakelib]:", "; ".join(active) or "all default (global on)")


def check_libraries(ftp):
    foreign = [name for name, state in installed(ftp).items() if state == "foreign"]
    if foreign:
        raise SystemExit(f"already in {FAKELIB} and not from this project: {foreign}. Nothing was changed.")


def install_libraries(ftp):
    make_folder(ftp, FAKELIB)
    make_folder(ftp, LOGS)
    try:
        ftp.sendcmd(f"SITE CHMOD 777 {LOGS}")
    except ftplib.Error as error:
        print(f"warning: no guaranteed write permission in {LOGS} ({error}); klog still works")
    for name in LIBS:
        send(ftp, f"{FAKELIB}/{name}", (ROOT / "dist" / name).read_bytes(), direct=False)
        print(f"{name}: installed and checked")
    remove_old_library(ftp)


def install(ftp, host, only):
    check_libraries(ftp)
    if only != "libraries" and listing(ftp, PLDMGR) is None:
        raise SystemExit(f"{PLDMGR} not found: the service needs pldmgr (Payload Manager) on the PS5. "
                         "Nothing was changed. Install pldmgr and repeat, or use --only libraries.")
    if only != "libraries":
        with step("removing the old AnyVR service"):
            remove_old_service(ftp, host)
        with step("moving the old AnyVR settings"):
            move_old_data(ftp)
    with step("copying the libraries"):
        install_libraries(ftp)
    if only != "libraries":
        install_service(ftp, host)
    print("Open the game from scratch (if it was open, close it first).")


def uninstall(ftp, host, only, erase):
    if only != "libraries":
        with step("removing the old AnyVR service"):
            remove_old_service(ftp, host)
        uninstall_service(ftp, host)
    with step("removing the libraries"):
        for name, state in installed(ftp).items():
            if state == "ours":
                ftp.delete(f"{FAKELIB}/{name}")
                print(f"{name}: removed")
            else:
                print(f"{name}: {'not from this project, kept' if state else 'was not installed'}")
        remove_old_library(ftp)
    for folder in (LOGS, OLD_LOGS):
        if listing(ftp, folder) is None:
            continue
        if erase:
            with step(f"deleting {folder}"):
                remove_tree(ftp, folder)
            print(f"{folder}: deleted")
        else:
            print(f"{folder}: settings, paired headsets and logs kept (--erase-data deletes them)")
    if only != "libraries":
        print(f"The headset app stays; to remove it: adb uninstall {PACKAGE}")


def output_file(name):
    folder = ROOT / "logs"
    folder.mkdir(exist_ok=True)
    return folder / f"{time.strftime('%Y%m%d-%H%M%S')}-{name}"


def log(ftp):
    found = False
    for name in (*LIBS, "othervisor.sprx"):
        remote = f"{LOGS}/{name.replace('.sprx', '.log')}"
        data = fetch(ftp, remote)
        if data:
            found = True
            path = output_file(Path(remote).name)
            path.write_bytes(data)
            print(f"{path} ({len(data)} bytes)")
    if not found:
        print(f"no log in {LOGS}: the game did not load the library or cannot write there")


def klog(host):
    path = output_file("klog.log")
    try:
        stream = socket.create_connection((host, 3232), timeout=10)
    except OSError as error:
        raise SystemExit(f"no klog at {host}:3232 ({error})")
    stream.settimeout(None)
    print(f"writing everything to {path}; on the screen, only Othervisor and crashes", flush=True)
    wanted = re.compile(rb"OTHERVISOR|signal|crash|coredump|panic|PRX_|libSceHmd2|libSceVrTracker2", re.I)
    pending = b""
    try:
        with path.open("wb") as output:
            while data := stream.recv(65536):
                output.write(data)
                output.flush()
                *lines, pending = (pending + data).split(b"\n")
                for line in lines:
                    if wanted.search(line):
                        print(line.decode("utf-8", "replace").rstrip(), flush=True)
    except (KeyboardInterrupt, OSError):
        pass
    finally:
        stream.close()


def find():
    """Everything around, and what is remembered."""
    known = devices.remembered()
    consoles = devices.search()
    seen = {one["identity"] for one in consoles}
    for one in consoles:
        mine = known["ps5"].get(one["identity"])
        print(f"PS5 at {one['address']} by {one['path']}, Othervisor {one['version']}: "
              + (f"yours, {mine['name']}" if mine else "not remembered"))
    for address in devices.scan() if not consoles else ():
        print(f"PS5 at {address}, without the service of Othervisor (not installed, or off)")
        seen.add(address)
    around = devices.headsets()
    for one in around:
        mine = known["headset"].get(one["serial"])
        state = "" if one["state"] == "device" else f", {one['state']}: allow this computer inside the headset"
        print(f"{one['model']} by {one['path']}{state}: " + (f"yours, {mine['name']}" if mine else "not remembered"))
    away = [device["name"] for key, device in known["ps5"].items() if key not in seen] + \
        [device["name"] for key, device in known["headset"].items() if key not in {one["serial"] for one in around}]
    if away:
        print("yours, but not found now: " + ", ".join(away))
    if not consoles and not around and not seen:
        print("nothing found: is the PS5 on with homebrew running, and the headset awake with developer mode on?")


def remember(name, host):
    """The PS5 at host, or the only one around, and the only headset around, are yours."""
    done = False
    consoles = devices.search([host] if host else ())
    if len(consoles) > 1:
        raise SystemExit("more than one PS5 answered: give one with --host: " + ", ".join(one["address"] for one in consoles))
    for one in consoles:
        chosen = devices.remember("ps5", one["identity"], one["address"], name)
        print(f"PS5 at {one['address']}: remembered as {chosen}")
        done = True
    if host and not consoles:
        raise SystemExit(f"the service of Othervisor did not answer at {host}: install it first, with --host {host}")
    around = [one for one in devices.headsets() if one["state"] == "device"] if not host else []
    if len(around) == 1:
        one = around[0]
        chosen = devices.remember("headset", one["serial"], one["connection"], name if not consoles else None)
        print(f"{one['model']}: remembered as {chosen}")
        done = True
    elif around:
        raise SystemExit("more than one headset is connected: leave only one")
    if not done:
        raise SystemExit("nothing found to remember: turn the PS5 on, or connect the headset by USB")


def main():
    if len(sys.argv) > 1 and sys.argv[1] not in OWN and not sys.argv[1].startswith("-") and (ROOT / "tools/bench").is_dir():
        sys.path.insert(0, str(ROOT / "tools"))
        from bench import cli
        return cli.main(sys.argv[1:])
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("status", *OWN))
    parser.add_argument("name", nargs="?", help="remember, forget: what you call the device")
    parser.add_argument("--device", help="name of the PS5, when several are remembered")
    parser.add_argument("--host", help="address of the PS5 (default: PS5_HOST, or the one remembered)")
    parser.add_argument("--only", choices=("libraries", "ps5", "headset"),
                        help="install: do only this part; uninstall: takes libraries")
    parser.add_argument("--erase-data", action="store_true",
                        help=f"uninstall: also delete {LOGS} (settings, paired headsets and logs)")
    args = parser.parse_args()
    if args.name and args.command not in ("remember", "forget"):
        parser.error(f"unexpected word: {args.name}")
    if args.command == "find":
        return find()
    if args.command == "remember":
        return remember(args.name, args.host)
    if args.command == "forget":
        return None if args.name and devices.forget(args.name) else f"nothing is remembered as {args.name}"
    if args.only and args.command not in ("install", "uninstall"):
        parser.error("--only is for install and uninstall")
    if args.command == "uninstall" and args.only == "headset":
        parser.error(f"the headset app is removed with: adb uninstall {PACKAGE}")
    if args.erase_data and (args.command != "uninstall" or args.only == "libraries"):
        parser.error("--erase-data is only for the complete uninstall")
    headset = args.command == "install" and args.only in (None, "headset")
    if args.command == "install":
        require({"libraries": LIBS, "ps5": (*LIBS, "othervisor.elf"),
                 "headset": ("Othervisor.apk",)}.get(args.only, BUILD))
    if args.only != "headset":
        args.host = devices.console(args.device, args.host)
    if args.command == "klog":
        return klog(args.host)
    if args.only != "headset":
        ftp = connect(args.host)
        try:
            if args.command == "install":
                install(ftp, args.host, args.only)
            elif args.command == "uninstall":
                uninstall(ftp, args.host, args.only, args.erase_data)
            elif args.command == "status":
                service_status(ftp, args.host)
                status(ftp)
            else:
                log(ftp)
        finally:
            ftp.close()
    if headset and (problem := install_headset()):
        reason, absent = problem
        if absent and args.only is None:
            print(f"headset: app not installed, {reason}. The PS5 is ready; later run: install --only headset")
        else:
            raise SystemExit(f"headset: app not installed, {reason}")
    if args.command == "install" and args.only is None:
        next_step(args.host)


if __name__ == "__main__":
    sys.exit(main())
