# SPDX-License-Identifier: GPL-3.0-or-later
"""The two devices as the workbench sees them, and what every command shares."""
import contextlib
import io
import json
import os
import re
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / folder) for folder in ("installer", "tools", "tools/console", "tools/quest", "tools/simulators")
                if str(ROOT / folder) not in sys.path]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
import devices  # noqa: E402
import othervisor  # noqa: E402

LOGS = ROOT / "logs/bench"
PACKAGE = othervisor.PACKAGE
listeners = []  # the page follows what is said through these


def say(*words):
    """What a person reads while a command works: on the error output, so that --json stays clean."""
    text = " ".join(map(str, words))
    print(text, file=sys.stderr, flush=True)
    for listener in list(listeners):
        listener(text)


class Problem(SystemExit):
    """Something that did not work, in words."""


def wait_for(ready, seconds, every=0.25):
    """What ready() gave once it was true, or the last thing it gave: every wait here ends."""
    end = time.monotonic() + seconds
    while True:
        value = ready()
        if value or time.monotonic() >= end:
            return value
        time.sleep(every)


def program(name):
    """A program of this computer, or a clear end."""
    import shutil
    found = shutil.which(name)
    if not found:
        raise Problem(f"{name} is needed for this and was not found in PATH")
    return found


class PS5:
    """The console, through the service of Othervisor, FTP and the payload loader."""

    def __init__(self, host):
        self.host = host

    def get(self, path, seconds=6, binary=False):
        with urllib.request.urlopen(f"http://{self.host}:{othervisor.WEB_PORT}{path}", timeout=seconds) as answer:
            data = answer.read()
        return data if binary else data.decode("utf-8", "replace")

    def post(self, path, body=b"", seconds=15):
        request = urllib.request.Request(f"http://{self.host}:{othervisor.WEB_PORT}{path}", headers={"X-Othervisor": "1"},
                                         data=body if isinstance(body, bytes) else body.encode())
        try:
            with urllib.request.urlopen(request, timeout=seconds) as answer:
                return answer.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as error:
            raise Problem(f"the PS5 refused {path}: {error.read().decode('utf-8', 'replace')}") from None

    def state(self, seconds=6):
        """What the page of the service shows, or None when it does not answer."""
        try:
            state = json.loads(self.get("/api/state", seconds))
        except (OSError, ValueError):
            return None
        # What the last game wrote stays on the console after it closes, also when the console restarts.
        if state["now"] - int(state["state"].get("time") or 0) >= 10:
            state["game"] = None
            state["state"] |= {"connected": "0", "fps": "0"}
        return state

    @contextlib.contextmanager
    def ftp(self):
        connection = othervisor.connect(self.host)
        try:
            yield connection
        finally:
            connection.close()

    def fetch(self, path):
        with self.ftp() as ftp:
            return othervisor.fetch(ftp, path)

    def log(self, name):
        try:
            return self.get(f"/api/log?name={name}")
        except OSError:
            return ""

    def config(self, text):
        self.post("/api/config", text)

    def adjust(self, lines):
        """Changes these keys and leaves the others as they are."""
        self.post("/api/adjust", "\n".join(lines) + "\n")

    def open(self, title):
        import open_game
        with contextlib.redirect_stdout(io.StringIO()):
            open_game.send(self.host, open_game.build(title, True))

    def close(self, title):
        import open_game
        with contextlib.redirect_stdout(io.StringIO()):
            open_game.send(self.host, open_game.build(title, False))


class Quest:
    """The headset, through adb."""

    def __init__(self, connection):
        self.connection = connection

    def adb(self, *args, seconds=30, binary=False):
        done = devices.adb("-s", self.connection, *args, seconds=seconds, binary=binary)
        if done is None:
            raise Problem("adb was not found: set ANDROID_HOME, or put it in PATH")
        return done

    def shell(self, command, seconds=30):
        code, text = self.adb("shell", command, seconds=seconds)
        return text if not code else ""

    def wake(self):
        import wait
        self.shell(wait.WAKE)

    def release(self):
        import wait
        self.shell(wait.RELEASE)

    def start_app(self):
        self.shell(f"am start -n {PACKAGE}/android.app.NativeActivity")

    def stop_app(self):
        self.shell(f"am force-stop {PACKAGE}")

    def running(self):
        return self.shell(f"pidof {PACKAGE}")

    def photo(self, path):
        code, data = self.adb("exec-out", "screencap", "-p", binary=True)
        if code or data[:4] != b"\x89PNG":
            return None
        Path(path).write_bytes(data)
        return path

    def hands(self, words):
        import hands
        player = hands.Hands(devices.find_adb(), self.connection)
        for word in words:
            player.play(word)

    def facts(self):
        """Battery, heat, free space and version of the app."""
        text = self.shell("dumpsys battery; echo ==; dumpsys thermalservice | head -3; echo ==; df -k /data | tail -1; echo ==; "
                          f"dumpsys package {PACKAGE} | grep versionName; echo ==; getprop ro.product.model")
        battery, heat, disk, app, model = (text.split("==") + [""] * 5)[:5]

        def number(pattern, where):
            found = re.search(pattern, where)
            return int(found[1]) if found else None

        free = re.search(r"\s(\d+)\s+\d+%", disk)
        version = re.search(r"versionName=(\S+)", app)
        return {"battery": number(r"level: (\d+)", battery), "charging": bool(re.search(r"(AC|USB|Wireless) powered: true", battery)),
                "temperature": (number(r"temperature: (\d+)", battery) or 0) / 10 or None,
                "heat": number(r"Thermal Status: (\d+)", heat), "free_mb": int(free[1]) >> 10 if free else None,
                "app": version[1] if version else None, "model": model.strip() or None}


class Watchdog:
    """The time limit of a whole command: it is stopped as if with Ctrl+C, so that everything is put back, and
    by force if that takes too long too."""

    def __init__(self, seconds, grace=60):
        self.late, self.ended = False, threading.Event()
        if seconds:
            threading.Thread(target=self._watch, args=(seconds, grace), daemon=True).start()

    def _watch(self, seconds, grace):
        import _thread
        if self.ended.wait(seconds):
            return
        self.late = True
        say(f"the time limit of {seconds:.0f} s passed: stopping and putting everything back")
        _thread.interrupt_main()
        if not self.ended.wait(grace):
            os._exit(4)


def ffmpeg(*args, seconds=60, **options):
    return subprocess.run([program("ffmpeg"), "-v", "error", "-nostdin", "-y", *map(str, args)], capture_output=True,
                          timeout=seconds, **options)
