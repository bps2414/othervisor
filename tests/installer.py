#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests othervisor.py against a fake PS5 on 127.0.0.1 (FTP, payload loader and service).

    uv run --no-project python tests/installer.py
"""

import contextlib
import http.server
import io
import json
import socket
import socketserver
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import othervisor

ELF = b"\x7fELF" + bytes(range(256)) * 900
AUTOLOAD, FAKELIB, LOGS = othervisor.AUTOLOAD, othervisor.FAKELIB, othervisor.LOGS


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True


def serve(server):
    threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
    return server.server_address[1]


class Console:
    """The disk and the service of the fake PS5."""

    def __init__(self, autoload=b"", pldmgr=True):
        self.files = {"/data/shadowmount/config.ini": b"[fakelib]\n", f"{FAKELIB}/other.sprx": b"x"}
        self.dirs = {"/", "/data", "/data/shadowmount", FAKELIB, "/user", "/user/app"}
        self.web, self.elfs, self.rename, self.shortcut_code = None, [], True, 200
        self.folders = True  # the FTP server renames folders too
        if pldmgr:
            self.dirs |= {othervisor.PLDMGR, f"{othervisor.PLDMGR}/payloads",
                          f"{othervisor.PLDMGR}/payloads/local"}
            if autoload is not None:
                self.files[AUTOLOAD] = autoload
        console = self

        class Bound(Ftp):
            ps5 = console

        class Loader(socketserver.StreamRequestHandler):
            def handle(self):
                console.elfs.append(self.rfile.read())
                console.start()

        othervisor.FTP_PORT = serve(Server(("127.0.0.1", 0), Bound))
        othervisor.LOADER_PORT = serve(Server(("127.0.0.1", 0), Loader))
        with socket.create_server(("127.0.0.1", 0)) as free:
            othervisor.WEB_PORT = free.getsockname()[1]

    def start(self, old=False):
        """old: the service of the versions called AnyVR, with their routes."""
        console = self
        state_path, quit_path, header = (("/api/estado", "/api/sair", "X-AnyVR") if old else
                                         ("/api/state", "/api/quit", "X-Othervisor"))

        class Web(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def answer(self, code, text):
                self.send_response(code)
                self.send_header("Content-Length", str(len(text)))
                self.end_headers()
                self.wfile.write(text.encode())

            def do_GET(self):
                if self.path != state_path:
                    return self.answer(404, "no")
                if old:
                    return self.answer(200, json.dumps({"estado": {}, "oculos": []}))
                self.answer(200, json.dumps({
                    "now": 100, "state": {}, "game": {"title": "PPSA00001", "name": "Game"},
                    "headsets": [{"ip": "10.0.0.2", "id": "a", "seen": 98, "name": "Quest 2"}],
                    "shortcut": othervisor.SHORTCUT in console.dirs}))

            def do_POST(self):
                assert self.headers[header] == "1"
                if old and self.path == "/api/atalho?remover=1":
                    console.dirs.discard(othervisor.OLD_SHORTCUT)
                    return self.answer(200, "ok")
                if self.path == quit_path:
                    self.answer(200, "ok")
                    web, console.web = console.web, None
                    web.shutdown()
                    web.server_close()
                    return
                if old:
                    return self.answer(404, "no")
                if self.path == "/api/setup":
                    console.files.setdefault(f"{LOGS}/config.ini", b"video=1\n")
                    return self.answer(200, "ok")
                ok = console.shortcut_code == 200
                if ok:
                    change = console.dirs.discard if "remove=1" in self.path else console.dirs.add
                    change(othervisor.SHORTCUT)
                self.answer(console.shortcut_code, "ok" if ok else "0x80990018")

        self.web = http.server.ThreadingHTTPServer(("127.0.0.1", othervisor.WEB_PORT), Web)
        serve(self.web)

    def snapshot(self):
        return dict(self.files), set(self.dirs)


class Ftp(socketserver.StreamRequestHandler):
    disable_nagle_algorithm = True  # or each answer waits 40 ms for the one before to be acknowledged

    def say(self, text):
        self.wfile.write(f"{text}\r\n".encode())

    def transfer(self, data=None):
        self.say("150 ok")
        with self.passive.accept()[0] as peer, peer.makefile("rwb") as stream:
            if data is None:
                return stream.read()
            stream.write(data)

    def handle(self):
        files, dirs, cwd = self.ps5.files, self.ps5.dirs, "/"
        self.say("220 fake")
        for raw in self.rfile:
            command, _, path = raw.decode().strip().partition(" ")
            parent = path.rpartition("/")[0] or "/"
            code = "250 ok"
            if command in ("USER", "PASS", "TYPE", "SITE"):
                code = "230 ok" if command != "TYPE" else "200 ok"
            elif command == "PASV":
                self.passive = socket.create_server(("127.0.0.1", 0))
                port = self.passive.getsockname()[1]
                code = f"227 ok (127,0,0,1,{port >> 8},{port & 255})"
            elif command == "LIST":
                inside = lambda items: [i.rpartition("/")[2] for i in items
                                        if i != "/" and (i.rpartition("/")[0] or "/") == cwd]
                lines = [f"drwxrwxrwx 1 0 0 512 Jan 01 00:00 {n}\r\n" for n in inside(dirs)]
                lines += [f"-rwxrwxrwx 1 0 0 {len(files[cwd + '/' + n])} Jan 01 00:00 {n}\r\n"
                          for n in inside(files)]
                self.transfer("".join(lines).encode())
                code = "226 ok"
            elif command == "RETR" and path in files:
                self.transfer(files[path])
                code = "226 ok"
            elif command == "STOR" and parent in dirs:
                files[path] = self.transfer()
                code = "226 ok"
            elif command == "CWD" and path in dirs:
                cwd = path
            elif command == "MKD" and parent in dirs and path not in dirs:
                dirs.add(path)
                code = f'257 "{path}"'
            elif command == "DELE" and path in files:
                del files[path]
                code = "226 File deleted"  # what ftpsrv answers
            elif command == "RMD" and path in dirs and not any(
                    i.startswith(path + "/") for i in [*files, *dirs]):
                dirs.discard(path)
            elif command == "RNFR" and (path in files or path in dirs and self.ps5.folders) and self.ps5.rename:
                source, code = path, "350 ok"
            elif command == "RNTO" and parent in dirs and source in files:
                files[path] = files.pop(source)
            elif command == "RNTO" and parent in dirs and path not in dirs:
                for name in [n for n in files if n.startswith(source + "/")]:
                    files[path + name[len(source):]] = files.pop(name)
                for name in [n for n in dirs if n == source or n.startswith(source + "/")]:
                    dirs.remove(name)
                    dirs.add(path + name[len(source):])
            else:
                code = "550 no"  # NLST and SELF included
            self.say(code)


def run(*args):
    """(output, error) of one command."""
    output, sys.argv, error = io.StringIO(), ["othervisor.py", "--host", "127.0.0.1", *args], ""
    with contextlib.redirect_stdout(output):
        try:
            othervisor.main()
        except SystemExit as stop:
            error = str(stop.code)
    return output.getvalue(), error


def check(text, condition, detail=""):
    print(("ok     " if condition else "FAILED ") + text)
    if not condition:
        raise SystemExit(str(detail))


def main():
    libraries = othervisor.ROOT / "ps5/libraries"
    check("the libraries have the text the installer recognizes them by",
          all(othervisor.MARK in (libraries / name).read_bytes() for name in ("common.c", "build.py")))
    folder = tempfile.TemporaryDirectory()
    othervisor.ROOT = Path(folder.name)
    dist = othervisor.ROOT / "dist"
    dist.mkdir()
    othervisor.START_TIMEOUT, othervisor.POLL = 5, 0.02
    othervisor.adb = lambda *_: (0, "List of devices attached\nabc device model:Pixel_8")

    ps5 = Console(b"x\n")
    before = ps5.snapshot()
    _, error = run("install")
    check("empty dist: names the commands and changes nothing",
          all(c in error for c in ("ps5/libraries/build.py", "ps5/service/build.py", "quest/build.py"))
          and ps5.snapshot() == before, error)
    for name in othervisor.LIBS:
        (dist / name).write_bytes(othervisor.MARK + name.encode() * 500)
    (dist / "othervisor.elf").write_bytes(ELF)
    (dist / "Othervisor.apk").write_bytes(b"apk")

    for label, original in (("with a break at the end", b"repo/etaHEN\n!5000\nlocal/other\nkstuff.elf\n"),
                            ("with no break at the end", b"repo/etaHEN\n!3000"),
                            ("CRLF and stray bytes", b"repo/a\r\n\xff\xfe \r\n\r\nlocal/b\r\n"),
                            ("empty", b""), ("missing", None)):
        for rename in (True, False) if original else (True,):  # sending directly does not look at the autoload
            ps5 = Console(original)
            ps5.dirs.add(LOGS)
            ps5.files[f"{LOGS}/config.ini"] = b"video=1\n"
            files, dirs = ps5.snapshot()
            ps5.rename = True
            if not rename:  # the libraries require renaming; the rest has the direct way
                run("install", "--only", "libraries")
                ps5.rename = False
                othervisor.install_libraries, kept = lambda ftp: None, othervisor.install_libraries
            output, error = run("install")
            first = ps5.files[AUTOLOAD]
            again, error2 = run("install")
            if not rename:
                othervisor.install_libraries = kept
            check(f"autoload {label}, {'renaming' if rename else 'direct upload'}: installs twice",
                  not error + error2 and first == ps5.files[AUTOLOAD]
                  and first.startswith(original or b"") and first.count(b"local/othervisor") == 1
                  and first.count(b"!3000") == (original or b"").count(b"!3000") + 1
                  and ps5.elfs == [ELF, ELF] and othervisor.SHORTCUT in ps5.dirs
                  and ps5.files[f"{LOGS}/config.ini"] == b"video=1\n"
                  and json.loads(ps5.files[f"{othervisor.SERVICE}/meta.json"])["schema"] == 2
                  and "no Quest" in output, output + error + error2)
            backups = [d for n, d in ps5.files.items() if "/autoload-" in n]
            check("  original kept", backups == ([] if original is None else [original]), backups)
            output, error = run("uninstall")
            left = {n: d for n, d in ps5.files.items() if "/autoload-" not in n}
            check("  uninstall gives everything back byte by byte", not error and left == files
                  and ps5.dirs == dirs and ps5.web is None, (output, error, set(left) ^ set(files)))
            _, error = run("uninstall")
            check("  uninstalling again carries on", not error, error)

    for original in (b"repo/a\nlocal/b\n", b"repo/a\nlocal/b"):
        ps5 = Console(original)
        run("install")
        end = b"" if ps5.files[AUTOLOAD].endswith(b"\n") else b"\n"
        ps5.files[AUTOLOAD] = b"first.elf\n" + ps5.files[AUTOLOAD] + end + b"!3000\nlocal/third\n"
        run("uninstall")
        check("lines of others survive", ps5.files[AUTOLOAD]
              == b"first.elf\n" + original.rstrip(b"\n") + b"\n!3000\nlocal/third\n", ps5.files[AUTOLOAD])

    ps5 = Console(pldmgr=False)
    before = ps5.snapshot()
    _, error = run("install")
    check("without pldmgr: clear message and nothing changes",
          "pldmgr" in error and ps5.snapshot() == before, error)
    _, error = run("install", "--only", "libraries")
    check("without pldmgr: --only libraries works", not error and not ps5.elfs)
    _, error = run("uninstall")
    check("without pldmgr: uninstalls", not error and f"{FAKELIB}/other.sprx" in ps5.files, error)

    ps5 = Console(b"x\n")
    ps5.shortcut_code = 500
    output, error = run("install")
    check("a shortcut that fails is only a warning",
          not error and "warning: the shortcut" in output, error)
    ps5.shortcut_code = 200
    run("install")
    output, _ = run("status")
    check("status shows service, game and headset", all(t in output for t in
          ("service: installed", "starts the service", "Game (PPSA00001)",
           "Quest 2 at 10.0.0.2, seen 2 s ago")), output)
    ps5.files[f"{LOGS}/libOthervisorStream.log"] = b"log"
    run("log")
    check("log downloads the one of the streaming",
          [p.read_bytes() for p in othervisor.ROOT.glob("logs/*Stream.log")] == [b"log"])
    ps5.web.shutdown()
    ps5.web.server_close()
    ps5.web = None
    _, error = run("uninstall", "--erase-data")
    check("service down: starts it only to remove the shortcut; --erase-data deletes the folder",
          not error and len(ps5.elfs) == 3 and othervisor.SHORTCUT not in ps5.dirs
          and LOGS not in ps5.dirs and ps5.web is None, error)

    ps5 = Console(b"x\n")
    port, othervisor.LOADER_PORT = othervisor.LOADER_PORT, othervisor.WEB_PORT
    _, error = run("install")
    check("without a loader: says where it stopped",
          error.startswith("Stopped at: starting the service") and "repeat" in error, error)
    othervisor.LOADER_PORT = port
    _, error = run("install")
    check("repeating after the failure completes",
          not error and ps5.files[AUTOLOAD].count(b"local/othervisor") == 1, error)

    old_data, old_service = othervisor.OLD_LOGS, othervisor.OLD_SERVICE
    for folders in (True, False):
        ps5 = Console(b"repo/a\n!3000\nlocal/anyvrd\n")
        ps5.folders = folders
        ps5.dirs |= {old_data, old_service, othervisor.OLD_SHORTCUT}
        ps5.files.update({f"{old_data}/config.ini": b"video=1\n", f"{old_data}/pareados.txt": b"1 Quest\n",
                          f"{old_service}/anyvrd.elf": ELF, f"{old_service}/meta.json": b"{}",
                          f"{FAKELIB}/{othervisor.OLD_LIB}": b"[ANYVR] lib"})
        ps5.start(old=True)
        kept = {n: ps5.files[n] for n in ("/data/shadowmount/config.ini", f"{FAKELIB}/other.sprx")}
        _, error = run("install")
        label = "migration, " + ("folder renamed" if folders else "settings copied")
        check(f"{label}: install", not error, error)
        check("  old service, line, library and shortcut are gone",
              old_service not in ps5.dirs and not any(n.startswith(old_service + "/") for n in ps5.files)
              and b"anyvr" not in ps5.files[AUTOLOAD] and f"{FAKELIB}/{othervisor.OLD_LIB}" not in ps5.files
              and othervisor.OLD_SHORTCUT not in ps5.dirs, (sorted(ps5.files), sorted(ps5.dirs)))
        check("  settings and paired headsets are in the new folder",
              ps5.files.get(f"{LOGS}/config.ini") == b"video=1\n"
              and ps5.files.get(f"{LOGS}/{'pareados.txt' if folders else 'paired.txt'}") == b"1 Quest\n"
              and (old_data in ps5.dirs) != folders, sorted(ps5.files))
        ours = (f"{FAKELIB}/", f"{othervisor.SERVICE}/", f"{LOGS}/", f"{old_data}/")
        new = [n for n in ps5.files if n not in kept and n != AUTOLOAD and not n.startswith(ours)]
        check("  nothing else changed", not new and all(ps5.files[n] == d for n, d in kept.items())
              and ps5.files[AUTOLOAD] == b"repo/a\n!3000\nlocal/othervisor\n", (new, ps5.files[AUTOLOAD]))
        ps5.web.shutdown()
        ps5.web.server_close()

    calls = []

    def signature(*args):
        calls.append(args)
        return ((0, "List of devices attached\n1WM device product:hollywood model:Quest_2")
                if args[0] == "devices" else (1, "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: x]"))
    othervisor.adb = signature
    _, error = run("install", "--only", "headset")
    check("another signature: explains and does not uninstall", "another key" in error
          and not any("uninstall" in args for args in calls), error)
    folder.cleanup()


if __name__ == "__main__":
    main()
