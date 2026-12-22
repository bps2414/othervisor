#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The installer with a window: a page served only to this computer, opened in the browser. It finds the
PS5, watches for the Quest and runs the same install and uninstall as othervisor.py.

    uv run --no-project python installer/ui.py [--no-browser]

On Windows, double-click Install-Windows.bat.
"""

import argparse
import contextlib
import ftplib
import http.server
import ipaddress
import json
import locale
import re
import secrets
import socket
import sys
import threading
import time
import webbrowser
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parent / "brand"))
import othervisor  # noqa: E402
from brand import css, languages, logo  # noqa: E402

FONT = HERE.parent / "brand/Onest.woff2"
# An address or a name of the local network, nothing else.
LABEL = "[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
HOST = re.compile(rf"{LABEL}(?:\.{LABEL}){{0,7}}")
IDLE = 15 * 60  # with no page asking for this long, and nothing running, the program leaves
# What othervisor.py says it is doing, in the order it does it.
STEPS = {
    "removing the old AnyVR service": "setup.step.old", "moving the old AnyVR settings": "setup.step.old",
    "copying the libraries": "setup.step.libraries", "copying the service": "setup.step.service",
    "turning the service on in autoload.txt": "setup.step.autoload", "starting the service": "setup.step.start",
    "removing the shortcut": "setup.step.remove", "stopping the service": "setup.step.remove",
    "taking the service out of autoload.txt": "setup.step.remove", "deleting the service": "setup.step.remove",
    "removing the libraries": "setup.step.remove",
}


def own_networks():
    """The private /24 networks this computer is on."""
    addresses = []
    with contextlib.suppress(OSError), socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect(("192.0.2.1", 9))  # sends nothing: only asks which address would be used
        addresses.append(probe.getsockname()[0])
    with contextlib.suppress(OSError):
        addresses += socket.gethostbyname_ex(socket.gethostname())[2]
    networks = []
    for address in addresses:
        ip = ipaddress.ip_address(address)
        network = ipaddress.ip_network(f"{address}/24", strict=False)
        if ip.is_private and not ip.is_loopback and not ip.is_link_local and network not in networks:
            networks.append(network)
    return networks[:3]


def port_open(host, port):
    try:
        socket.create_connection((host, port), timeout=0.8).close()
        return True
    except OSError:
        return False


def is_console(host):
    """An FTP server with the folders of a PS5."""
    try:
        ftp = othervisor.connect(host)
    except SystemExit:
        return False
    try:
        return othervisor.listing(ftp, "/user/app") is not None
    except ftplib.all_errors:
        return False
    finally:
        ftp.close()


def find_consoles(hosts=None):
    if hosts is None:
        hosts = [str(host) for network in own_networks() for host in network.hosts()]
    with ThreadPoolExecutor(64) as pool:
        answering = [host for host, good in zip(hosts, pool.map(lambda h: port_open(h, othervisor.FTP_PORT), hosts))
                     if good]
    return [host for host in answering if is_console(host)]


def check_console(host):
    """What the console has of what the install needs."""
    result = {"host": host, "ftp": False, "pldmgr": False, "shadowmount": False, "installed": False,
              "foreign": False}
    try:
        ftp = othervisor.connect(host)
    except SystemExit:
        return result
    try:
        result["ftp"] = True
        result["pldmgr"] = othervisor.listing(ftp, othervisor.PLDMGR) is not None
        result["shadowmount"] = othervisor.listing(ftp, "/data/shadowmount") is not None
        state = othervisor.installed(ftp).values()
        result["installed"] = "ours" in state
        result["foreign"] = "foreign" in state
    except ftplib.all_errors:
        result["ftp"] = False
    finally:
        ftp.close()
    return result


class Job:
    """One install or uninstall at a time, with what it says as it goes."""

    def __init__(self):
        self.lock = threading.Lock()
        self.data = {"action": None, "running": False, "ok": None, "step": None, "headset": None,
                     "error": "", "log": []}

    def write(self, text):  # takes the place of stdout while the installer runs
        if text.strip():
            self.data["log"].append(text.rstrip())
        return len(text)

    def flush(self):
        pass

    def start(self, action, host, remove_app=False):
        with self.lock:
            if self.data["running"]:
                return False
            self.data = {"action": action, "running": True, "ok": None, "step": None, "headset": None,
                         "error": "", "log": []}
        threading.Thread(target=self.run, args=(action, host, remove_app), daemon=True).start()
        return True

    def run(self, action, host, remove_app):
        try:
            with contextlib.redirect_stdout(self):
                if action == "install":
                    othervisor.require(othervisor.BUILD)
                    self.on_console(host, lambda ftp: othervisor.install(ftp, host, None))
                    self.data["headset"] = self.app_to_quest()
                elif action == "headset":
                    othervisor.require(("Othervisor.apk",))
                    self.data["headset"] = self.app_to_quest()
                    if self.data["headset"] != "installed":
                        raise SystemExit(self.data["error"] or "no Quest ready over USB")
                else:
                    self.on_console(host, lambda ftp: othervisor.uninstall(ftp, host, None, False))
                    if remove_app:
                        self.app_off_quest()
            self.data["ok"] = True
        except (SystemExit, Exception) as error:  # the page has to hear about any failure
            self.data["ok"], self.data["error"] = False, str(error) or type(error).__name__
        finally:
            self.data["running"] = False

    @staticmethod
    def on_console(host, work):
        ftp = othervisor.connect(host)
        try:
            work(ftp)
        finally:
            ftp.close()

    def app_to_quest(self):
        """"installed", or why not: the headset is not a reason to fail the install on the console."""
        state = othervisor.quests()[0]
        if state != "ready":
            return state
        problem = othervisor.install_headset()
        if problem:
            self.data["error"] = problem[0]
            return "failed"
        return "installed"

    @staticmethod
    def app_off_quest():
        state, found = othervisor.quests()
        if state != "ready":
            raise SystemExit(f"headset: app not removed, {othervisor.NO_QUEST[state]}")
        for serial in found:
            if othervisor.headset_has_app(othervisor.PACKAGE, "-s", serial) is False:
                print(f"headset {serial}: Othervisor was not installed")
                continue
            code, text = othervisor.adb("-s", serial, "uninstall", othervisor.PACKAGE)
            if code or "Success" not in text:
                raise SystemExit(f"headset {serial}: app not removed, {text}")
            print(f"headset {serial}: Othervisor removed")


class Installer:
    def __init__(self):
        self.token = secrets.token_urlsafe(24)
        self.job = Job()
        self.search = {"running": False, "done": False, "found": []}
        self.last_seen = time.monotonic()
        self.hosts = None  # the tests give their own list
        othervisor.on_step = lambda name: self.job.data.__setitem__("step", STEPS.get(name))

    def look(self):
        if self.search["running"]:
            return
        self.search = {"running": True, "done": False, "found": []}

        def work():
            try:
                found = find_consoles(self.hosts)
            except OSError:
                found = []
            self.search = {"running": False, "done": True, "found": found}

        threading.Thread(target=work, daemon=True).start()

    def state(self):
        return {"search": self.search, "job": self.job.data, "quest": othervisor.quests()[0]}

    def page(self):
        text = (HERE / "page.html").read_text(encoding="utf-8")
        return text.replace("/*COLORS*/", css()).replace("<!--LOGO-->", logo(' class="logo"'))


def handler(installer, server_close):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def send(self, code, body, kind="application/json"):
            data = body if isinstance(body, bytes) else (
                json.dumps(body) if kind == "application/json" else body).encode()
            self.send_response(code)
            self.send_header("Content-Type", f"{kind}; charset=utf-8" if kind != "font/woff2" else kind)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def ours(self):
            """Only this computer, by its address: no other site can point a browser here."""
            return self.headers.get("Host") == f"127.0.0.1:{self.server.server_address[1]}"

        def allowed(self):
            return self.ours() and secrets.compare_digest(self.headers.get("X-Setup", ""), installer.token)

        def do_GET(self):
            if not self.ours():
                return self.send(403, {})
            if self.path == "/":
                return self.send(200, installer.page(), "text/html")
            if self.path == "/font":
                return self.send(200, FONT.read_bytes(), "font/woff2")
            if not self.allowed():
                return self.send(403, {})
            installer.last_seen = time.monotonic()
            if self.path == "/api/texts":
                return self.send(200, {code: {k: v for k, v in table.items() if k == "_name" or k.startswith("setup.")}
                                       for code, table in languages().items()})
            if self.path == "/api/state":
                return self.send(200, installer.state())
            self.send(404, {})

        def do_POST(self):
            if not self.allowed():
                return self.send(403, {})
            installer.last_seen = time.monotonic()
            try:
                size = min(int(self.headers.get("Content-Length") or 0), 4096)
                body = json.loads(self.rfile.read(size) or b"{}")
                host = str(body.get("host", "")).strip()
            except (ValueError, AttributeError):
                return self.send(400, {})
            if host and not HOST.fullmatch(host):
                return self.send(400, {})
            if self.path == "/api/search":
                installer.look()
                return self.send(200, {})
            if self.path == "/api/check" and host:
                return self.send(200, check_console(host))
            if self.path == "/api/run":
                action = body.get("action")
                if action not in ("install", "uninstall", "headset") or (action != "headset" and not host):
                    return self.send(400, {})
                return self.send(200, {"started": installer.job.start(action, host, bool(body.get("remove_app")))})
            if self.path == "/api/close" and not installer.job.data["running"]:
                self.send(200, {})
                return server_close()
            self.send(404, {})

    return Handler


def serve(installer):
    """The server, already listening, and the address of the page."""
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), None)
    server.daemon_threads = True
    server.RequestHandlerClass = handler(installer, lambda: threading.Thread(target=server.shutdown).start())
    return server, f"http://127.0.0.1:{server.server_address[1]}/#{installer.token}"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--no-browser", action="store_true", help="only print the address of the page")
    args = parser.parse_args()
    installer = Installer()
    server, address = serve(installer)

    def watch():
        while time.monotonic() - installer.last_seen < IDLE or installer.job.data["running"]:
            time.sleep(10)
        server.shutdown()

    threading.Thread(target=watch, daemon=True).start()
    tables = languages()
    system = (locale.getlocale()[0] or "").lower()
    code = "pt-BR" if system.startswith(("pt", "portuguese")) else "es" if system.startswith(("es", "spanish")) else "en"
    print(tables[code]["setup.console"])
    print(f"\n  {address}\n", flush=True)
    if not args.no_browser:
        webbrowser.open(address)
    with contextlib.suppress(KeyboardInterrupt):
        server.serve_forever(0.2)
    server.server_close()


if __name__ == "__main__":
    sys.exit(main())
