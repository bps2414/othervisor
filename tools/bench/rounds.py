# SPDX-License-Identifier: GPL-3.0-or-later
"""A round: a game from start to end on the devices, with nobody touching anything, and what it told."""
import contextlib
import json
import os
import secrets
import shutil
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

from . import builds, faults, history, pictures
from .base import LOGS, ROOT, Problem, Quest, devices, othervisor, say, wait_for

FAKE_ID, FAKE = "fa150", ROOT / "tools/simulators/fake_headset.py"
LOG_NAMES = ("libOthervisorStream", "libSceHmd2", "libSceVrTracker2", "othervisor")
STATION = f"{othervisor.LOGS}/station.txt"


# ---- games ----


def games():
    """What is known of your games: {title: {"name", "press", "wait"}}, in ~/.othervisor/games.json."""
    try:
        return json.loads((devices.home() / "games.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def set_game(title, **facts):
    known = games()
    known[title] = known.get(title, {}) | {key: value for key, value in facts.items() if value is not None}
    devices.home().mkdir(parents=True, exist_ok=True)
    (devices.home() / "games.json").write_text(json.dumps(known, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    return known[title]


def title_of(word):
    """The title id of a game given by its id or by part of its name."""
    known = games()
    found = [word] if word in known else [title for title, facts in known.items() if word.lower() in facts.get("name", "").lower()]
    if len(found) == 1:
        return found[0]
    import open_game
    try:
        return open_game.title_id(word)
    except Exception:
        raise Problem(f"{word}: " + ("several games have that in the name: " + ", ".join(found) if found else
                                     "not a title id, nor the name of a game in othervisor.py games")) from None


# ---- one at a time ----


class Station:
    """The console and the headset are used by one round at a time, on this computer and on any other. The note on
    the console has an end, so that a computer that died does not keep it."""

    LEASE = 180

    def __init__(self, ps5):
        self.ps5, self.mine, self.ended = ps5, secrets.token_hex(4), threading.Event()

    def _note(self):
        data = (self.ps5.fetch(STATION) or b"").decode("ascii", "replace").split()
        return (data[0], int(data[1])) if len(data) == 2 and data[1].isdigit() else (None, 0)

    def _now(self):
        state = self.ps5.state()
        return state["now"] if state else int(time.time())

    def _write(self, until):
        with self.ps5.ftp() as ftp:
            othervisor.send(ftp, STATION, f"{self.mine} {until}\n".encode())

    def __enter__(self):
        LOGS.mkdir(parents=True, exist_ok=True)
        self.file = open(LOGS / "lock", "a+")
        try:
            if os.name == "nt":
                import msvcrt
                self.file.seek(0)
                msvcrt.locking(self.file.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(self.file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            self.file.close()
            raise Problem("another round is running on this computer") from None
        try:
            who, until = self._note()
            left = until - self._now()
            if who and 0 < left <= self.LEASE:
                raise Problem(f"another computer is using this PS5; its turn ends in {left} s if it does not go on")
            self._write(self._now() + self.LEASE)
            if self._note()[0] != self.mine:
                raise Problem("another computer took this PS5 at the same time")
        except BaseException:
            self.file.close()
            raise
        threading.Thread(target=self._renew, daemon=True).start()
        return self

    def _renew(self):
        while not self.ended.wait(self.LEASE / 3):
            with contextlib.suppress(Exception, SystemExit):
                self._write(self._now() + self.LEASE)

    def __exit__(self, *_):
        self.ended.set()
        with contextlib.suppress(Exception, SystemExit), self.ps5.ftp() as ftp:
            if self._note()[0] == self.mine:
                ftp.delete(STATION)
        self.file.close()


# ---- the headset, real or not ----


class Fake:
    """tools/simulators/fake_headset.py in the place of the headset: it records what arrives."""

    kind = "fake"

    def __init__(self, ps5, folder):
        self.ps5, self.folder, self.process = ps5, folder, None

    def start(self, seconds):
        self.report = open(self.folder / "vr.txt", "w", encoding="utf-8")
        self.process = subprocess.Popen([sys.executable, str(FAKE), "--host", self.ps5.host, "--still", "--head-turns", "5",
                                         "--seconds", str(seconds), "--output", str(self.folder / "vr")],
                                        stdout=self.report, stderr=subprocess.STDOUT)
        # The console asks its owner about a headset it does not know; this one is the workbench itself.
        state = self.ps5.state() or {}
        if FAKE_ID not in {one["id"] for one in state.get("paired", ())}:
            wait_for(lambda: FAKE_ID in {one["id"] for one in (self.ps5.state() or {}).get("requests", ())}, 5)

    def allow(self):
        state = self.ps5.state() or {}
        if FAKE_ID in {one["id"] for one in state.get("requests", ())}:
            self.ps5.post(f"/api/allow?id={FAKE_ID}")
            say("the fake headset is allowed on this PS5 from now on")

    def facts(self):
        return {}

    def photo(self, name):
        return None

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            with contextlib.suppress(subprocess.TimeoutExpired):
                self.process.wait(5)
        if self.process:
            self.report.close()

    def videos(self):
        return sorted(path for path in self.folder.glob("vr*.h26?") if path.stat().st_size > 10000)


class Real:
    """The headset itself, awake with nobody wearing it."""

    kind = "headset"

    def __init__(self, quest, folder):
        self.quest, self.folder, self.logcat = quest, folder, None

    def start(self, seconds):
        self.quest.wake()
        self.log = open(self.folder / "headset.log", "wb")
        self.logcat = subprocess.Popen([devices.find_adb(), "-s", self.quest.connection, "logcat", "-T", "1", "-v", "time",
                                        "Othervisor:V", "DEBUG:V", "libc:F", "AndroidRuntime:E", "*:S"], stdout=self.log,
                                       stderr=subprocess.DEVNULL)
        self.quest.start_app()

    def allow(self):
        pass

    def facts(self):
        return self.quest.facts()

    def photo(self, name):
        return self.quest.photo(self.folder / name)

    def stop(self):
        self.quest.stop_app()
        self.quest.release()
        if self.logcat:
            self.logcat.terminate()
            self.logcat.wait(5)
            self.log.close()

    def videos(self):
        return []


# ---- the round ----


def number(state, name):
    try:
        return float(state.get(name, 0))
    except ValueError:
        return 0.0


def measure(samples, started, first, facts_before, facts_after, seconds):
    """The numbers of a round, from what the PS5 said every second."""
    metrics = {"start_s": round(first - started, 1) if first else None}
    steady = [one for one in samples if one["fps"] > 0][2:]  # the first seconds are the encoder waking up
    if len(steady) >= 3:
        fps = sorted(one["fps"] for one in steady)
        minutes = max((steady[-1]["at"] - steady[0]["at"]) / 60, 1 / 60)
        metrics |= {"fps": round(statistics.median(fps), 1), "fps_low": round(fps[len(fps) // 20], 1),
                    "delay_ms": round(statistics.median(one["latency_us"] for one in steady) / 1000, 1),
                    "decode_ms": round(statistics.median(one["decode_us"] for one in steady) / 1000, 1),
                    "kbits": round(statistics.median(one["kbits"] for one in steady)),
                    "lost_minute": round(max(0, steady[-1]["lost_frames"] - steady[0]["lost_frames"]) / minutes, 1),
                    "dropped_minute": round(sum(one["dropped"] for one in steady) / minutes, 1)}
    if facts_before.get("temperature") and facts_after.get("temperature"):
        metrics["heat_rise"] = round(facts_after["temperature"] - facts_before["temperature"], 1)
    if seconds >= 600 and facts_before.get("battery") and facts_after.get("battery") and not facts_after.get("charging"):
        metrics["battery_hour"] = round((facts_before["battery"] - facts_after["battery"]) * 3600 / seconds, 1)
    return {name: value for name, value in metrics.items() if value is not None}


def tv_photo(ps5, folder):
    """A few seconds of the PS5 screen, as the headset would get it, and one picture of it."""
    with open(folder / "tv.txt", "w", encoding="utf-8") as report:
        subprocess.run([sys.executable, str(FAKE), "--host", ps5.host, "--still", "--screen", "--seconds", "7",
                        "--output", str(folder / "tv")], stdout=report, stderr=subprocess.STDOUT, timeout=30)
    found = sorted(folder.glob("tv*.h26?"), key=lambda path: -path.stat().st_size)
    return (found[0], pictures.snapshot(found[0], folder / "tv.png", 3)) if found else (None, None)


def play(ps5, headset, title, seconds, folder, enter=150, settings=(), on_sample=None):
    """Opens the game, enters VR, watches and closes. The result, with the good and the bad."""
    facts = games().get(title, {})
    samples, problems, first = [], [], None
    before = ps5.state()
    if before is None:
        raise Problem(f"the service of the PS5 at {ps5.host} does not answer: othervisor.py install")
    old_config = before.get("config")
    started, opened = time.monotonic(), False
    facts_before = headset.facts()
    try:
        if settings:
            ps5.adjust(settings)
        if before.get("game") and before["game"]["title"] == title:
            ps5.close(title)  # from scratch, or the libraries of before are the ones tested
            time.sleep(3)
        headset.start(enter + seconds + 30)
        ps5.open(title)
        opened, started = True, time.monotonic()
        say(f"{facts.get('name', title)}: opened, waiting for the picture")
        if facts.get("press"):
            time.sleep(facts.get("wait", 10))
            import press
            subprocess.run([sys.executable, press.__file__, "--host", ps5.host, *facts["press"]], timeout=120)

        def sample():
            headset.allow()
            state = ps5.state(3)
            if not state:
                return None
            one = {name: number(state["state"], name) for name in
                   ("fps", "latency_us", "decode_us", "kbits", "target_kbits", "lost_frames", "lost_packets", "dropped", "connected",
                    "convert_us", "encode_us", "log_ms")}
            one["at"] = round(time.monotonic() - started, 1)
            one["title"] = (state.get("game") or {}).get("title")
            samples.append(one)
            if on_sample:
                on_sample(one)
            return one

        if not wait_for(lambda: (one := sample()) and one["title"] == title and one["connected"] and one["fps"] > 0, enter, 1):
            last = samples[-1] if samples else None
            problems.append({"kind": "no picture", "at": enter, "text": f"no picture in {enter} s: "
                             + ("the PS5 stopped answering" if not last else "the game never said it was open" if last["title"] != title
                                else "the game was open and never drew in VR" if not last["connected"] else "connected, and nothing drawn")})
        else:
            first = time.monotonic()
            say(f"picture after {first - started:.0f} s; watching for {seconds} s")
            silent = gone = 0
            shot = False
            while (left := seconds - (time.monotonic() - first)) > 0:
                one = sample()
                silent = 0 if one else silent + 1
                gone = 0 if not one or one["title"] == title else gone + 1
                if silent >= 8 or gone >= 5:
                    break
                if not shot and left < seconds / 2:
                    shot = True
                    headset.photo("headset.png")
                time.sleep(min(1, max(0, left)))
            # However short the round, it only is good if the game is still there at the end.
            at = round(time.monotonic() - started)
            last = wait_for(sample, 10, 1)
            if not last:
                problems.append({"kind": "no answer", "at": at, "text": "the PS5 stopped answering"})
            elif last["title"] != title:
                problems.append({"kind": "closed", "at": at, "text": "the game closed by itself"})
            elif not last["connected"] or last["fps"] <= 0:
                problems.append({"kind": "stopped", "at": at, "text": "the game is open, and its picture stopped coming"})
        for name in LOG_NAMES:
            if text := ps5.log(name):
                (folder / f"{name}.log").write_text(text, encoding="utf-8")
    finally:
        # whatever happened: the headset sleeps again, the game closes and the settings are the ones of before
        for undo in (lambda: headset.stop(), lambda: opened and not problems_of_silence(problems) and tv(ps5, folder, problems),
                     lambda: opened and ps5.close(title),
                     lambda: settings and old_config is not None and ps5.config(old_config)):
            try:
                undo()
            except (Exception, SystemExit) as error:
                say(f"while putting things back: {error}")
    facts_after = headset.facts()
    videos = headset.videos()
    for video in videos:
        with contextlib.suppress(Problem, subprocess.TimeoutExpired):
            told = pictures.check(video, eyes=True)
            problems += [one for one in told["problems"]
                         if not loading(one, told["pictures"] / 5, video == videos[-1])]
    if (folder / "headset.png").exists():
        problems += pictures.check(folder / "headset.png")["problems"]
    metrics = measure(samples, started, first, facts_before, facts_after, seconds)
    problems += [{"kind": one["id"], "at": None, "text": one["cause"]} for one in faults.known(folder) if one["serious"]]
    result = {"time": int(time.time()), "game": title, "name": facts.get("name", title), "headset": headset.kind, "seconds": seconds,
              "metrics": metrics, "problems": problems, "good": not problems, "folder": str(folder.relative_to(ROOT)),
              "settings": list(settings), "version": None}
    (folder / "samples.json").write_text(json.dumps(samples), encoding="utf-8")
    return result


def loading(problem, seconds, last):
    """The black before the first picture of a game: in the PS5 screen, recorded before the game is in VR, or at the start
    of the video of the game. One that lasts until its end is still a fault."""
    return problem["kind"] == "black" and (not last or problem["at"] < 1 and problem["at"] + problem["seconds"] < seconds - 1)


def problems_of_silence(problems):
    return any(one["kind"] in ("no answer", "closed") for one in problems)


def tv(ps5, folder, problems):
    video, _ = tv_photo(ps5, folder)
    if not video:
        problems.append({"kind": "no tv", "at": None, "text": "the PS5 screen did not arrive"})
        return
    problems += [one | {"text": "TV: " + one["text"], "kind": "tv " + one["kind"]}
                 for one in pictures.check(video, still_is_wrong=False)["problems"]]


def new_folder(title):
    folder = LOGS / f"{time.strftime('%Y%m%d-%H%M%S')}-{title}"
    folder.mkdir(parents=True)
    return folder


def run(ps5, connection, titles, seconds=60, install=True, build=True, settings=(), on_sample=None, version=None):
    """Builds, installs, plays each game, keeps the numbers and compares them. The results."""
    if not titles:
        raise Problem("no game: give its title id, or tell your games with othervisor.py games TITLE_ID --name NAME")
    quest = Quest(connection) if connection else None
    results = []
    if build:
        builds.build()
    name = builds.keep() if version is None else version
    with Station(ps5):
        if install:
            builds.install(ps5, quest)
        for title in titles:
            folder = new_folder(title)
            headset = Real(quest, folder) if quest else Fake(ps5, folder)
            result = play(ps5, headset, title, seconds, folder, settings=settings, on_sample=on_sample)
            result["version"] = name
            last = history.read(title, headset=headset.kind, limit=1)
            usual = history.usual(title, headset.kind)
            result["id"] = history.add(result)
            result["compared"] = history.compare(last[0], result) if last else None
            result["usual"] = history.compare(usual, result) if usual else None
            (folder / "round.json").write_text(json.dumps(result, indent=1, ensure_ascii=False), encoding="utf-8")
            results.append(result)
            say(describe(result))
    builds.judge(name, all(one["good"] for one in results))
    return results


def describe(result):
    numbers = ", ".join(f"{words} {result['metrics'][name]:g}{' ' + unit if unit else ''}"
                        for name, (words, unit, *_) in history.METRICS.items() if name in result["metrics"])
    lines = [f"{result['name']} with {'the headset' if result['headset'] == 'headset' else 'the fake headset'}: "
             + ("good" if result["good"] else "NOT GOOD"), f"  {numbers or 'no numbers'}"]
    lines += [f"  {one['text']}" for one in result["problems"]]
    if result["compared"]:
        lines.append(f"  against the last round ({result['compared']['from_version']}): {history.verdict(result['compared'])}")
    if result["usual"] and result["usual"]["worse"]:
        lines.append(f"  against what is usual: {history.verdict(result['usual'])}")
    lines.append(f"  kept in {result['folder']}")
    return "\n".join(lines)


# ---- one thing against another ----


def ab(ps5, connection, title, a, b, seconds=45, turns=2, on_sample=None):
    """The same game with the settings a and with b, in turns, so that what changes with time counts for both."""
    results = {"a": [], "b": []}
    for turn in range(turns):
        for name, settings in (("a", a), ("b", b)) if turn % 2 == 0 else (("b", b), ("a", a)):
            say(f"{name.upper()}: {' '.join(settings) or 'as it is'}")
            results[name] += run(ps5, connection, [title], seconds, install=not turn and name == "a", build=False, settings=settings,
                                 on_sample=on_sample)

    def middle(rounds):
        names = {name for one in rounds for name in one["metrics"]}
        return {"metrics": {name: statistics.median(one["metrics"][name] for one in rounds if name in one["metrics"]) for name in names},
                "problems": [problem for one in rounds for problem in one["problems"]], "version": " ".join(rounds[0]["settings"]), "id": None}

    told = history.compare(middle(results["a"]), middle(results["b"]))
    return {"a": middle(results["a"]), "b": middle(results["b"]), "compared": told, "verdict": f"B is {history.verdict(told)}",
            "rounds": results["a"] + results["b"]}


# ---- long ones ----


def soak(ps5, connection, title, minutes, actions=("play",), on_sample=None):
    """Left alone for a long time. actions, in turns until the time is over: play = a stretch of the game; reopen = closes
    and opens it; network = the headset loses the network for some seconds; sleep = the headset sleeps and wakes."""
    quest = Quest(connection) if connection else None
    if not quest and {"network", "sleep"} & set(actions):
        raise Problem("network and sleep need the headset itself")
    end, results, turn = time.monotonic() + minutes * 60, [], 0
    stretch = max(60, min(600, minutes * 60 // max(1, len(actions))))
    with Station(ps5):
        while (left := end - time.monotonic()) > 45:
            action = actions[turn % len(actions)]
            turn += 1
            seconds = int(min(left - 30, 90 if action != "play" else minutes * 60 if actions == ("play",) else stretch))
            folder = new_folder(title)
            headset = Real(quest, folder) if quest else Fake(ps5, folder)
            timers = []
            if action in ("network", "sleep"):
                off, on = {"network": ("svc wifi disable", "svc wifi enable"),
                           "sleep": ("input keyevent KEYCODE_SLEEP", "input keyevent KEYCODE_WAKEUP")}[action]
                if action == "network" and ":" in quest.connection:
                    raise Problem("network needs the headset on the USB cable: over Wi-Fi nobody could turn it on again")
                # one command that ends by itself: the network comes back even if this computer goes away
                timers = [threading.Timer(50, lambda: quest.shell(f"nohup sh -c '{off}; sleep 8; {on}' >/dev/null 2>&1 &"))]
            for timer in timers:
                timer.daemon = True
                timer.start()
            say(f"{action}, {seconds} s; {left / 60:.0f} min left")
            result = play(ps5, headset, title, max(30, seconds), folder, on_sample=on_sample)
            for timer in timers:
                timer.cancel()
            result |= {"version": builds.current(), "action": action}
            if action != "play":  # what an interruption costs is not what the game does
                result["headset"] += " " + action
            result["id"] = history.add(result)
            say(describe(result | {"compared": None, "usual": None}))
            results.append(result)
    return results


# ---- which change broke it ----


def bisect(ps5, connection, title, good, bad="HEAD", seconds=40, kind=None):
    """The first commit between two with which a round of this game is not good (kind: with that problem). Each one is
    built in a copy of the repository of its own; what is being worked on is not touched."""
    commits = builds.git("rev-list", "--reverse", "--ancestry-path", f"{good}..{bad}").split()
    if not commits:
        raise Problem(f"there is nothing between {good} and {bad}")
    copy = ROOT / "build/bisect"
    say(f"{len(commits)} commits, some {len(commits).bit_length()} rounds")
    kept = builds.keep()
    subprocess.run(["git", "worktree", "remove", "--force", str(copy)], cwd=ROOT, capture_output=True)
    made = subprocess.run(["git", "worktree", "add", "--detach", str(copy), commits[-1]], cwd=ROOT, capture_output=True, text=True)
    if made.returncode:
        raise Problem(f"no copy of the repository: {made.stderr}")
    shutil.copytree(ROOT / "build/downloads", copy / "build/downloads", dirs_exist_ok=True)
    low, high, told = 0, len(commits) - 1, {}
    env = {"OTHERVISOR_KEY": str(ROOT / "signing/local.keystore")} | os.environ  # signed as the app already there

    def works(commit):
        subprocess.run(["git", "checkout", "-q", "--detach", commit], cwd=copy, check=True, capture_output=True)
        for part, command in builds.COMMANDS.items():
            if part == "quest" and not connection:
                continue
            line = [sys.executable, *command] if part == "quest" else builds.linux(command)
            done = subprocess.run(line, cwd=copy, capture_output=True, text=True, errors="replace", env=env)
            if done.returncode:
                say(f"{commit[:9]} does not build: it is taken as broken")
                return False
        for name in builds.FILES:
            if (copy / "dist" / name).exists():
                (builds.DIST / name).write_bytes((copy / "dist" / name).read_bytes())
        result = run(ps5, connection, [title], seconds, build=False, version=commit[:12])[0]
        return result["good"] if not kind else kind not in {one["kind"] for one in result["problems"]}

    try:
        while low < high:
            middle = (low + high) // 2
            told[commits[middle]] = works(commits[middle])
            say(f"{commits[middle][:9]} {builds.git('log', '-1', '--format=%s', commits[middle])}: {'good' if told[commits[middle]] else 'bad'}")
            low, high = (middle + 1, high) if told[commits[middle]] else (low, middle)
    finally:
        subprocess.run(["git", "worktree", "remove", "--force", str(copy)], cwd=ROOT, capture_output=True)
        builds.restore(kept)
        builds.install(ps5, Quest(connection) if connection else None)
    return {"commit": commits[low], "subject": builds.git("log", "-1", "--format=%s", commits[low]), "tried": len(told)}
