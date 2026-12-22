#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the installer with a window (installer/ui.py) through its page's requests, against the fake PS5 of
tests/installer.py and a fake adb.

    python3 tests/installer_ui.py
"""

import http.client
import json
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "installer")]
import installer as fake  # noqa: E402  (tests/installer.py)
import othervisor  # noqa: E402
import ui  # noqa: E402

check = fake.check


def main():
    folder = tempfile.TemporaryDirectory()
    othervisor.ROOT = Path(folder.name)
    (Path(folder.name) / "dist").mkdir()
    for name in (*othervisor.LIBS, "othervisor.elf", "Othervisor.apk"):
        (Path(folder.name) / "dist" / name).write_bytes(othervisor.MARK + name.encode() * 200)

    quest = {"state": "device", "installed": False}

    def adb(*args):
        if args[:2] == ("devices", "-l"):
            line = f"ABC123 {quest['state']} model:Quest_2" if quest["state"] else ""
            return 0, f"List of devices attached\n{line}"
        if "install" in args:
            quest["installed"] = True
            return 0, "Success"
        if "uninstall" in args:
            if args[:2] != ("-s", "ABC123"):
                return 1, "more than one device"
            quest["installed"] = False
            return 0, "Success"
        return 0, "package:/x" if quest["installed"] else ""

    othervisor.adb = adb
    ps5 = fake.Console(b"x\n")
    ps5.dirs.add("/user/app")

    installer = ui.Installer()
    installer.hosts = ["127.0.0.1"]
    server, address = ui.serve(installer)
    threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
    port = server.server_address[1]

    def ask(path, body=None, token=installer.token, host=None):
        connection = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
        headers = {"X-Setup": token}
        if host:
            headers["Host"] = host
        connection.request("POST" if body is not None else "GET", path,
                           json.dumps(body) if body is not None else None, headers)
        answer = connection.getresponse()
        data = answer.read()
        connection.close()
        kind = answer.headers.get("Content-Type", "")
        return answer.status, json.loads(data) if "json" in kind else data

    def finished():
        for _ in range(600):
            job = ask("/api/state")[1]["job"]
            if not job["running"]:
                return job
            time.sleep(0.05)
        raise SystemExit("the job did not end")

    code, page = ask("/")
    check("page with the colors and the logo", code == 200 and b"--accent: #" in page and b'class="logo"' in page)
    check("font served", ask("/font")[0] == 200)
    check("without the token nothing is told or done",
          ask("/api/state", token="")[0] == 403 and ask("/api/run", {"action": "uninstall", "host": "127.0.0.1"},
                                                       token="wrong")[0] == 403)
    check("another host name is refused", ask("/", host=f"evil.example:{port}")[0] == 403
          and ask("/api/state", host=f"evil.example:{port}")[0] == 403)
    check("what is not an address is refused", all(ask("/api/check", {"host": host})[0] == 400 for host in (
        "127.0.0.1/x", "a..b", "-s", "x" * 64, "\u0663.1.1.1", "a b")))
    texts = ask("/api/texts")[1]
    check("texts in three languages", set(texts) == {"en", "es", "pt-BR"} and "setup.title" in texts["pt-BR"])

    ask("/api/search", {})
    for _ in range(200):
        search = ask("/api/state")[1]["search"]
        if search["done"]:
            break
        time.sleep(0.05)
    check("finds the console", search["found"] == ["127.0.0.1"], search)
    found = ask("/api/check", {"host": "127.0.0.1"})[1]
    check("says what the console has", found["ftp"] and found["pldmgr"] and found["shadowmount"]
          and not found["installed"] and not found["foreign"], found)

    quest["state"] = "unauthorized"
    check("sees the Quest waiting for permission", ask("/api/state")[1]["quest"] == "unauthorized")
    quest["state"] = None
    ask("/api/run", {"action": "install", "host": "127.0.0.1"})
    job = finished()
    check("installs on the PS5 without a Quest", job["ok"] and job["headset"] == "none" and ps5.elfs
          and f"{othervisor.FAKELIB}/libSceHmd2.sprx" in ps5.files, job)
    check("then reports it as installed", ask("/api/check", {"host": "127.0.0.1"})[1]["installed"])

    quest["state"] = "device"
    ask("/api/run", {"action": "headset"})
    job = finished()
    check("adds the app to the Quest afterwards", job["ok"] and job["headset"] == "installed"
          and quest["installed"], job)

    ask("/api/run", {"action": "uninstall", "host": "127.0.0.1"})
    job = finished()
    check("removes from the PS5", job["ok"] and f"{othervisor.FAKELIB}/libSceHmd2.sprx" not in ps5.files
          and f"{othervisor.FAKELIB}/other.sprx" in ps5.files, job)

    check("leaves the app when not asked", quest["installed"])
    ask("/api/run", {"action": "uninstall", "host": "127.0.0.1", "remove_app": True})
    job = finished()
    check("removes the app from that Quest", job["ok"] and not quest["installed"], job)
    quest["state"] = None
    ask("/api/run", {"action": "uninstall", "host": "127.0.0.1", "remove_app": True})
    job = finished()
    check("says when the app could not be removed", job["ok"] is False and "app not removed" in job["error"], job)

    othervisor.FTP_PORT = 1
    ask("/api/run", {"action": "install", "host": "127.0.0.1"})
    job = finished()
    check("a console that does not answer is explained", job["ok"] is False and "FTP" in job["error"], job)

    check("closes when asked", ask("/api/close", {})[0] == 200)
    server.server_close()
    folder.cleanup()
    print("installer window: all passed")


if __name__ == "__main__":
    main()
