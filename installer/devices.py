# SPDX-License-Identifier: GPL-3.0-or-later
"""Finds the PS5 and the headset by themselves, and remembers which ones are yours.

The service of the PS5 answers a search on the network (FIND and HERE in protocol/stream_proto.h) with a random
number it made for itself: with it a console is the same one when the router gives it another address. A headset
is known by its serial number in adb. What is remembered stays on this computer, in ~/.othervisor/devices.json
(or OTHERVISOR_HOME). Nothing leaves the local network.
"""
import contextlib
import ftplib
import ipaddress
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HEADER = struct.Struct("<IBBHI")
MAGIC, VERSION, HERE, FIND, RADIO = 0x31525641, 2, 8, 48, 9778
HERE_BODY = struct.Struct("<QH16s16s")
FTP_PORT = 2121


def home():
    return Path(os.environ.get("OTHERVISOR_HOME") or Path.home() / ".othervisor")


# ---- this computer ----


def own_addresses():
    """The addresses of this computer on private networks, those of a direct cable (169.254) included."""
    found = []
    with contextlib.suppress(OSError), socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect(("192.0.2.1", 9))  # sends nothing: only asks which address would be used
        found.append(probe.getsockname()[0])
    with contextlib.suppress(OSError):
        found += socket.gethostbyname_ex(socket.gethostname())[2]
    if os.name != "nt" and shutil.which("ip"):  # there the name of the computer often gives only 127.0.1.1
        told = subprocess.run(["ip", "-4", "-o", "address"], capture_output=True, text=True).stdout
        found += re.findall(r"inet ([\d.]+)/", told)
    good = [address for address in dict.fromkeys(found)
            if (ip := ipaddress.ip_address(address)).is_private and not ip.is_loopback]
    return good[:12]


def own_networks():
    """The private /24 networks this computer is on, without the ones of a direct cable."""
    networks = [ipaddress.ip_network(f"{address}/24", strict=False) for address in own_addresses()
                if not ipaddress.ip_address(address).is_link_local]
    return list(dict.fromkeys(networks))[:3]


def path_to(address):
    """cable = straight from this computer to the device; network = through the router; here = this computer."""
    ip = ipaddress.ip_address(address)
    return "here" if ip.is_loopback else "cable" if ip.is_link_local else "network"


# ---- PS5 ----


def search(hosts=(), seconds=1.0, enough=None):
    """The consoles whose service answers, by broadcast on every network of this computer and at those addresses.
    enough(console) = that one was all we wanted."""
    ask = HEADER.pack(MAGIC, VERSION, FIND, HEADER.size, 0)
    radios, found = [], {}
    try:
        for address in ["", *(own_addresses() if not hosts else [])]:
            radio = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            radios.append(radio)
            radio.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            radio.setblocking(False)
            with contextlib.suppress(OSError):
                radio.bind((address, 0))
        started, asked = time.monotonic(), 0
        while (passed := time.monotonic() - started) < seconds:
            if passed >= asked * 0.3:  # a packet may be lost
                asked += 1
                for radio in radios:
                    for host in hosts or ("255.255.255.255",):
                        with contextlib.suppress(OSError):
                            radio.sendto(ask, (host, RADIO))
            for radio in radios:
                while True:
                    try:
                        data, (address, _) = radio.recvfrom(2048)
                    except (BlockingIOError, ConnectionResetError, OSError):
                        break
                    if console := read_here(data, address):
                        before = found.get(console["identity"])
                        if not before or (before["path"] != "cable" and console["path"] == "cable"):
                            found[console["identity"]] = console  # by both ways, the cable
                        if enough and enough(console):
                            return list(found.values())
            time.sleep(0.01)
    finally:
        for radio in radios:
            radio.close()
    return list(found.values())


def read_here(data, address):
    if len(data) != HEADER.size + HERE_BODY.size:
        return None
    magic, version, kind, size, _ = HEADER.unpack_from(data)
    if (magic, version, kind, size) != (MAGIC, VERSION, HERE, len(data)):
        return None
    identity, web, number, build = HERE_BODY.unpack_from(data, HEADER.size)
    text = [part.split(b"\0")[0].decode("ascii", "replace") for part in (number, build)]
    return {"identity": f"{identity:x}", "address": address, "path": path_to(address), "web": web,
            "version": text[0], "build": text[1]}


def port_open(host, port, limit=0.8):
    try:
        socket.create_connection((host, port), timeout=limit).close()
        return True
    except OSError:
        return False


def is_console(host, port=FTP_PORT):
    """An FTP server with the folders of a PS5: for one where the service is not installed or is off."""
    ftp = ftplib.FTP()
    try:
        ftp.connect(host, port, timeout=5)
        ftp.login()
        ftp.cwd("/user/app")
        return True
    except ftplib.all_errors:
        return False
    finally:
        ftp.close()


def scan(hosts=None, port=FTP_PORT):
    """The addresses with the FTP server of a PS5: slower, but it needs nothing of ours there."""
    if hosts is None:
        hosts = [str(host) for network in own_networks() for host in network.hosts()]
    with ThreadPoolExecutor(64) as pool:
        answering = [host for host, good in zip(hosts, pool.map(lambda host: port_open(host, port), hosts)) if good]
    return [host for host in answering if is_console(host, port)]


# ---- what is yours ----


def remembered():
    try:
        known = json.loads((home() / "devices.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        known = {}
    return {"ps5": known.get("ps5", {}), "headset": known.get("headset", {})}


def write(known):
    folder = home()
    folder.mkdir(parents=True, exist_ok=True)
    partial = folder / "devices.json.new"
    partial.write_text(json.dumps(known, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    os.replace(partial, folder / "devices.json")


def remember(kind, identity, address, name=None):
    """This device is yours: from now on it is found by itself. Without a name it keeps the one it had."""
    known = remembered()
    before = known[kind].get(identity, {})
    names = {device["name"] for key, device in known[kind].items() if key != identity}
    base = name or before.get("name") or ("PS5" if kind == "ps5" else "Quest")
    if name in names:
        raise SystemExit(f"another device is already called {name}")
    number = 2
    chosen = base
    while chosen in names:
        chosen, number = f"{base} {number}", number + 1
    known[kind][identity] = {"name": chosen, "address": address, "seen": int(time.time())}
    write(known)
    return chosen


def forget(name):
    known = remembered()
    gone = [(kind, key) for kind in known for key, device in known[kind].items() if name in (device["name"], key)]
    for kind, key in gone:
        del known[kind][key]
    write(known)
    return bool(gone)


class NotFound(SystemExit):
    """No device, or more than one, or one that nobody said is theirs."""


def console(name=None, host=None):
    """The address of your PS5: the one given, else the one remembered, wherever the router put it now."""
    host = host or os.environ.get("PS5_HOST")
    if host:
        return host
    mine = remembered()["ps5"]
    if name:
        mine = {key: device for key, device in mine.items() if name in (device["name"], key)}
        if not mine:
            raise NotFound(f"no PS5 called {name} is remembered")
    if len(mine) > 1:
        # only one of them on is as good as only one
        on = [one for one in search() if one["identity"] in mine]
        if len(on) == 1:
            remember("ps5", on[0]["identity"], on[0]["address"])
            return on[0]["address"]
        raise NotFound("which PS5? give its name with --device: " + ", ".join(device["name"] for device in mine.values()))
    if mine:
        (identity, device), = mine.items()

        def same(one):
            return one["identity"] == identity

        found = [one for one in search([device["address"]], 0.7, same) if same(one)] or \
                [one for one in search(seconds=1.5, enough=lambda one: same(one) and one["path"] == "cable") if same(one)]
        if found:
            if found[0]["address"] != device["address"]:
                remember("ps5", identity, found[0]["address"])
            return found[0]["address"]
        if port_open(device["address"], FTP_PORT):  # on, with the service off
            return device["address"]
        raise NotFound(f"{device['name']} did not answer: is it on, with homebrew running? "
                       "An address by hand works too: --host ADDRESS")
    found = search()
    if found:
        raise NotFound("found " + ", ".join(f"a PS5 at {one['address']}" for one in found)
                       + ", which nobody said is yours yet: othervisor.py remember [NAME] [--host ADDRESS]")
    raise NotFound("no PS5 is remembered and none answered: give its address with --host, "
                   "or turn it on and use othervisor.py remember")


# ---- headset ----


def find_adb():
    """The adb program: from ANDROID_HOME, from PATH, or where Android Studio puts it."""
    tool = "adb.exe" if os.name == "nt" else "adb"
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    if sdk and (Path(sdk) / "platform-tools" / tool).exists():
        return str(Path(sdk) / "platform-tools" / tool)
    return shutil.which("adb")


def adb(*args, seconds=20, binary=False):
    """(exit code, output), or None without adb."""
    program = find_adb()
    if not program:
        return None
    try:
        done = subprocess.run([program, *map(str, args)], capture_output=True, timeout=seconds)
    except (OSError, subprocess.TimeoutExpired) as error:
        return 1, b"" if binary else str(error)
    if binary:
        return done.returncode, done.stdout
    return done.returncode, (done.stdout + done.stderr).decode("utf-8", "replace").strip()


HEADSETS = re.compile(r"hollywood|eureka|seacliff|panther|Quest", re.I)


def headsets():
    """The headsets adb sees: {"connection", "serial", "model", "path", "state"}. One seen by cable and by the network
    comes once, by the cable."""
    answer = adb("devices", "-l")
    found = {}
    for line in (answer[1].splitlines()[1:] if answer else ()):
        parts = line.split()
        if len(parts) < 2:
            continue
        connection, state = parts[:2]
        if state == "device" and not HEADSETS.search(line):
            continue
        model = re.search(r"model:(\S+)", line)
        path = "network" if ":" in connection or "._adb" in connection else "cable"
        serial = connection
        if state == "device" and path == "network":
            told = adb("-s", connection, "shell", "getprop", "ro.serialno")
            serial = told[1] if told and not told[0] and told[1] else connection
        one = {"connection": connection, "serial": serial, "model": (model[1] if model else "headset").replace("_", " "),
               "path": path, "state": state}
        if serial not in found or path == "cable":
            found[serial] = one
    return list(found.values())


def headset(name=None):
    """What adb calls your headset (-s). One remembered on the network is connected again."""
    mine = remembered()["headset"]
    if name:
        mine = {key: device for key, device in mine.items() if name in (device["name"], key)}
        if not mine:
            raise NotFound(f"no headset called {name} is remembered")
    if not find_adb():
        raise NotFound("adb was not found: set ANDROID_HOME, or put it in PATH")

    def ready():
        seen = [one for one in headsets() if one["state"] == "device"]
        return [one for one in seen if one["serial"] in mine] if mine else seen

    on = ready()
    if not on:
        for device in mine.values():
            if ":" in device["address"]:
                adb("connect", device["address"], seconds=6)
        on = ready()
    if len(on) == 1:
        if not mine:
            raise NotFound(f"found a {on[0]['model']}, which nobody said is yours yet: othervisor.py remember [NAME]")
        return on[0]["connection"]
    if on:
        raise NotFound("which headset? give its name with --headset: " + ", ".join(
            mine[one["serial"]]["name"] for one in on))
    waiting = [one for one in headsets() if one["state"] == "unauthorized"]
    if waiting:
        raise NotFound("the headset is waiting for you to allow this computer: put it on and accept")
    raise NotFound("no headset: plug it by USB with developer mode on, or wake it")
