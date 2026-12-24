# SPDX-License-Identifier: GPL-3.0-or-later
"""The workbench as a page of this computer: what the commands of cli.py do, with live screens, charts and history. It
only answers to this computer, and only to whoever has the address with its token, as the window of the installer."""
import collections
import contextlib
import http.cookies
import http.server
import json
import os
import re
import secrets
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import webbrowser
from pathlib import Path

from . import builds, faults, history, pc, rounds
from .base import LOGS, PS5, ROOT, Quest, devices, othervisor, program

sys.path.insert(0, str(ROOT / "brand"))
from brand import css, languages, logo  # noqa: E402

HERE = Path(__file__).resolve().parent
FONT = ROOT / "brand/Onest.woff2"
# Commands the page may ask for; the others are for the terminal.
ALLOWED = {"build", "send", "round", "ab", "soak", "rollback", "versions", "open", "close", "press", "photo", "report", "test", "pc",
           "calls", "games", "wifi", "logs", "remember", "status"}
KINDS = {".png": "image/png", ".mp4": "video/mp4", ".zip": "application/zip"}
LINE = re.compile(r"\[OTHERVISOR\] (\w+) (\d+)ms t\d+ (.*)")


class Job:
    """One command at a time, as in the terminal, with what it says and its result."""

    def __init__(self):
        self.lock, self.process = threading.Lock(), None
        self.data = {"number": 0, "command": None, "running": False, "said": [], "result": None, "error": "", "code": None, "stopping": False}

    def start(self, name, words):
        with self.lock:
            if self.data["running"]:
                return False
            line = [sys.executable, str(ROOT / "othervisor.py"), name, *words, *([] if name in othervisor.OWN else ["--json"])]
            options = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == "nt" else {"start_new_session": True}
            self.process = subprocess.Popen(line, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                            text=True, encoding="utf-8", errors="replace", env=os.environ | {"PYTHONUTF8": "1"}, **options)
            self.data = {"number": self.data["number"] + 1, "command": name, "running": True, "said": [], "result": None, "error": "",
                         "code": None, "stopping": False}
        threading.Thread(target=self.follow, args=(self.process, self.data, name), daemon=True).start()
        return True

    @staticmethod
    def follow(process, data, name):
        def listen():
            for line in process.stderr:
                data["said"] = [*data["said"], line.rstrip()][-200:]

        listener = threading.Thread(target=listen, daemon=True)
        listener.start()
        text = process.stdout.read()
        process.wait()
        listener.join(5)
        try:
            told = json.loads(text)
            data["result"], data["error"] = told["result"], told.get("error", "")
        except (ValueError, KeyError, TypeError):
            data["said"] = [*data["said"], *text.splitlines()]
            if process.returncode:
                data["error"] = "\n".join(data["said"][-6:])
        data["code"], data["running"] = process.returncode, False

    def stop(self):
        """As Ctrl+C in the terminal: the command puts everything back and ends."""
        if self.process and self.process.poll() is None:
            self.data["stopping"] = True
            self.process.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGINT)


class Around:
    """The state of the devices, asked again only while somebody looks at the page."""

    def __init__(self):
        self.seen, self.ps5, self.quest, self.told = 0, None, None, {"ps5": None, "headset": None, "looked": False}
        self.numbers = collections.deque(maxlen=300)
        threading.Thread(target=self.work, daemon=True).start()

    def work(self):
        facts_at = 0
        while True:
            if time.monotonic() - self.seen > 8:
                time.sleep(0.3)
                continue
            state = self.ps5.state(2) if self.ps5 else None
            if not state:
                self.ps5 = None
                with contextlib.suppress(devices.NotFound, OSError):
                    self.ps5 = PS5(devices.console())
                    state = self.ps5.state(2)
            ps5 = None
            if self.ps5:
                ps5 = {"address": self.ps5.host, "service": bool(state)}
            if state:
                numbers = {name: rounds.number(state["state"] or {}, name) for name in ("fps", "latency_us", "kbits", "connected", "lost_frames")}
                self.numbers.append(numbers | {"time": time.time()})
                ps5 |= {"game": state.get("game"), "free_mb": state.get("free_mb"), "build": state.get("build"), "numbers": numbers,
                        "version": (state.get("update") or {}).get("version")}
            headset = self.told["headset"]
            if time.monotonic() - facts_at > 10:
                facts_at, headset, self.quest = time.monotonic(), None, None
                with contextlib.suppress(devices.NotFound, OSError, SystemExit):
                    self.quest = Quest(devices.headset())
                    headset = self.quest.facts() | {"running": bool(self.quest.running()), "cable": ":" not in self.quest.connection}
            self.told = {"ps5": ps5, "headset": headset, "looked": True}
            time.sleep(1.5)


class Live:
    """A screen as a sequence of JPEG pictures, which every browser shows by itself. One at a time for each device."""

    def __init__(self):
        self.running = {}

    def stop(self, which):
        for process in self.running.pop(which, ()):
            with contextlib.suppress(OSError):
                process.kill()

    def show(self, which, around, out):
        self.stop(which)
        folder = Path(tempfile.mkdtemp(prefix="othervisor-live-"))
        try:
            source, feed = self.source(which, around, folder)
            painter = subprocess.Popen([program("ffmpeg"), "-v", "error", "-fflags", "nobuffer", "-flags", "low_delay", "-probesize", "4096",
                                        "-i", "pipe:0", "-vf", "fps=20,scale='min(1280,iw)':-2", "-q:v", "6", "-f", "mpjpeg", "-boundary_tag",
                                        "picture", "pipe:1"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            self.running[which] = (source, painter)
            threading.Thread(target=feed, args=(source, painter.stdin), daemon=True).start()
            while data := painter.stdout.read1(65536):
                out.write(data)
        except OSError:
            pass  # the page went away
        finally:
            self.stop(which)
            for path in folder.glob("*"):
                with contextlib.suppress(OSError):
                    path.unlink()
            with contextlib.suppress(OSError):
                folder.rmdir()

    @staticmethod
    def source(which, around, folder):
        if which == "headset":
            source = subprocess.Popen([devices.find_adb(), "-s", around.quest.connection, "exec-out", "screenrecord", "--output-format=h264",
                                       "--bit-rate", "8000000", "--time-limit", "180", "-"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

            def feed(source, into):
                with contextlib.suppress(OSError, ValueError):
                    while data := source.stdout.read1(65536):
                        into.write(data)
                        into.flush()
                    into.close()
        else:
            source = subprocess.Popen([sys.executable, str(rounds.FAKE), "--host", around.ps5.host, "--still", "--screen", "--seconds", "600",
                                       "--output", str(folder / "tv")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

            def feed(source, into):
                with contextlib.suppress(OSError, ValueError):
                    file = None
                    while source.poll() is None:
                        if not file and (made := sorted(folder.glob("tv*.h26?"))):
                            file = open(made[0], "rb")
                        data = file.read(262144) if file else b""
                        if data:
                            into.write(data)
                            into.flush()
                        else:
                            time.sleep(0.02)
                    into.close()
        return source, feed


def one_round(number):
    """Everything of a round for its page: numbers, seconds, logs with their time, and what is known to be wrong."""
    found = [one for one in history.read(limit=2000) if one["id"] == number]
    if not found:
        return None
    result = found[0]
    folder = ROOT / result["folder"]
    samples, lines = [], []
    with contextlib.suppress(OSError, ValueError):
        samples = json.loads((folder / "samples.json").read_text(encoding="utf-8"))
    for path in sorted(folder.glob("*.log")):
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            part = LINE.match(line)
            if part and part[1].startswith("lib"):  # of the game: the service counts its time from another start
                lines.append({"ms": int(part[2]), "text": part[3][:400]})
    lines.sort(key=lambda one: one["ms"])
    before = history.read(result["game"], headset=result["headset"], before=number, limit=1)
    return result | {"samples": samples, "log": lines[-4000:], "faults": faults.known(folder) if folder.exists() else [],
                     "photos": [path.name for path in sorted(folder.glob("*.png"))], "before": before[0]["id"] if before else None}


class Bench:
    def __init__(self):
        self.token, self.job, self.around, self.live = secrets.token_urlsafe(24), Job(), Around(), Live()

    def page(self):
        text = (HERE / "page.html").read_text(encoding="utf-8")
        return text.replace("/*COLORS*/", css()).replace("<!--LOGO-->", logo(' class="logo"'))

    def facts(self):
        """What does not change by itself."""
        now = None
        with contextlib.suppress(SystemExit):
            now = builds.current()
        return {"games": rounds.games(), "versions": builds.versions(), "now": now, "networks": list(pc.NETWORKS),
                "profiles": {name: one[0] for name, one in pc.PROFILES.items()},
                "metrics": {name: {"unit": one[1], "more": one[2], "part": one[3], "least": one[4]} for name, one in history.METRICS.items()},
                "rounds": [{key: one.get(key) for key in ("id", "time", "game", "name", "version", "headset", "good", "metrics", "problems",
                                                          "settings", "seconds")} for one in history.read(limit=100)]}


def handler(bench):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *_):
            pass

        def send(self, code, body, kind="application/json", cookie=None):
            data = body if isinstance(body, bytes) else (json.dumps(body) if kind == "application/json" else body).encode()
            self.send_response(code)
            self.send_header("Content-Type", f"{kind}; charset=utf-8" if kind.startswith(("text", "application/json")) else kind)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            if cookie:
                self.send_header("Set-Cookie", f"bench={cookie}; HttpOnly; SameSite=Strict; Path=/")
            self.end_headers()
            self.wfile.write(data)

        def ours(self):
            """Only this computer, by its address: no other site can point a browser here."""
            return self.headers.get("Host") == f"127.0.0.1:{self.server.server_address[1]}"

        def known(self, header_only=False):
            """The token: in a header, which another site cannot send, or for pictures in a cookie."""
            given = self.headers.get("X-Bench", "")
            if not given and not header_only:
                cookies = http.cookies.SimpleCookie(self.headers.get("Cookie", ""))
                given = cookies["bench"].value if "bench" in cookies else ""
            return self.ours() and secrets.compare_digest(given.encode(), bench.token.encode())

        def do_GET(self):
            path, _, query = self.path.partition("?")
            asked = dict(urllib.parse.parse_qsl(query))
            if not self.ours():
                return self.send(403, {})
            if path == "/":
                return self.send(200, bench.page(), "text/html")
            if path == "/font":
                return self.send(200, FONT.read_bytes(), "font/woff2")
            if path.startswith(("/live/", "/media/")):
                return self.picture(path) if self.known() else self.send(403, {})
            if not self.known(header_only=True):
                return self.send(403, {})
            if path == "/api/texts":
                return self.send(200, {code: {k: v for k, v in table.items() if k == "_name" or k.startswith("bench.")}
                                       for code, table in languages().items()}, cookie=bench.token)
            if path == "/api/now":
                bench.around.seen = time.monotonic()
                return self.send(200, bench.around.told | {"job": bench.job.data, "history": list(bench.around.numbers)})
            if path == "/api/facts":
                return self.send(200, bench.facts())
            if path == "/api/round" and asked.get("id", "").isdigit():
                found = one_round(int(asked["id"]))
                return self.send(200 if found else 404, found or {})
            self.send(404, {})

        def picture(self, path):
            _, area, *rest = path.split("/")
            if area == "media" and len(rest) in (1, 2):
                file = LOGS.joinpath(*rest).resolve()
                if file.is_relative_to(LOGS.resolve()) and file.suffix in KINDS and file.is_file():
                    return self.send(200, file.read_bytes(), KINDS[file.suffix])
            if area == "live" and rest[0] in ("tv", "headset"):
                there = bench.around.ps5 if rest[0] == "tv" else bench.around.quest
                if not there or (rest[0] == "tv" and bench.job.data["running"]):  # a round uses the same ports
                    return self.send(409, {})
                self.send_response(200)
                self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=picture")
                self.send_header("Connection", "close")
                self.end_headers()
                self.close_connection = True
                return bench.live.show(rest[0], bench.around, self.wfile)
            self.send(404, {})

        def do_POST(self):
            if not self.known(header_only=True):
                return self.send(403, {})
            try:
                body = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length") or 0), 65536)) or b"{}")
                command, words = str(body.get("command", "")), [str(word) for word in body.get("args", [])]
            except (ValueError, AttributeError, TypeError):
                return self.send(400, {})
            if self.path == "/api/run":
                if command not in ALLOWED:
                    return self.send(400, {})
                bench.live.stop("tv")
                return self.send(200, {"started": bench.job.start(command, words)})
            if self.path == "/api/stop":
                bench.job.stop()
                return self.send(200, {})
            self.send(404, {})

    return Handler


def serve(port=0):
    """The server, already listening, and the address of the page."""
    bench = Bench()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler(bench))
    server.daemon_threads = True
    return server, f"http://127.0.0.1:{server.server_address[1]}/#{bench.token}", bench


def run(args):
    server, address, bench = serve(args.port)
    print(f"the workbench is at\n\n  {address}\n\nCtrl+C ends it", file=sys.stderr, flush=True)
    if not args.no_browser:
        webbrowser.open(address)
    try:
        server.serve_forever(0.3)
    except KeyboardInterrupt:
        pass
    finally:
        bench.job.stop()
        for which in ("tv", "headset"):
            bench.live.stop(which)
        if bench.job.process:
            with contextlib.suppress(subprocess.TimeoutExpired):
                bench.job.process.wait(60)
        server.server_close()
    return {}, 0
