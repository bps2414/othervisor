# SPDX-License-Identifier: GPL-3.0-or-later
"""The workbench in the terminal: othervisor.py COMMAND. For people by default, and with --json for scripts and coding
agents: one JSON object on the output, everything else on the error output.

Exit codes: 0 good, 1 it did not work or a round is not good, 2 wrong use, 3 a device was not found, 4 out of time."""
import argparse
import contextlib
import json
import signal
import subprocess
import sys
import time
from pathlib import Path

from .base import ROOT, PS5, Problem, Quest, Watchdog, devices, othervisor, say, wait_for

COMMANDS = {}


def command(name, words, limit=300, *, ps5=False, quest=None, arguments=None):
    """Registers a command. limit: seconds it may take. quest: True = needed, False = used when it is there."""
    def register(function):
        COMMANDS[name] = {"run": function, "help": words, "limit": limit, "ps5": ps5, "quest": quest, "arguments": arguments}
        return function
    return register


def ps5_of(args):
    return PS5(devices.console(args.device, args.host))


def quest_of(args, needed=True):
    try:
        return Quest(devices.headset(args.headset))
    except devices.NotFound:
        if needed or args.headset:
            raise
        return None


# ---- devices ----


@command("status", "what is on, by which path, versions, game, battery, heat, free space and what is missing", 60)
def status(args):
    from . import builds
    out = {"ps5": None, "headset": None, "missing": []}
    try:
        ps5 = ps5_of(args)
    except devices.NotFound as error:
        out["missing"].append(str(error))
    else:
        found = devices.search([ps5.host], 0.8, lambda one: True)
        state = ps5.state()
        out["ps5"] = told = {"address": ps5.host, "path": devices.path_to(ps5.host) if ps5.host[:1].isdigit() else "network",
                             "service": bool(state), "version": found[0]["version"] if found else (state or {}).get("update", {}).get("version"),
                             "build": found[0]["build"] if found else None}
        if state:
            game = state.get("game")
            told |= {"free_mb": state.get("free_mb"), "game": f"{game['name']} ({game['title']})" if game else None,
                     "vr": bool(game) and state["state"].get("connected") == "1", "fps": state["state"].get("fps"),
                     "headsets": [f"{one['name']}, seen {max(0, state['now'] - one['seen'])} s ago" for one in state["headsets"]],
                     "libraries": state.get("libraries")}
            if not state.get("libraries"):
                out["missing"].append("the libraries are not on the PS5: othervisor.py install")
            if (told["free_mb"] or 9999) < 1024:
                out["missing"].append(f"the PS5 has only {told['free_mb']} MB free")
        else:
            out["missing"].append("the service on the PS5 is off: othervisor.py install, or restart its homebrew")
        with contextlib.suppress(SystemExit, OSError):
            told["old"] = [name for name, differs in builds.different(ps5=ps5).items() if differs]
            if told["old"]:
                out["missing"].append("different from what is built here: " + ", ".join(told["old"]))
    try:
        quest = quest_of(args)
    except devices.NotFound as error:
        out["missing"].append(str(error))
    else:
        out["headset"] = facts = {"connection": quest.connection, "path": "network" if ":" in quest.connection else "cable",
                                  "running": bool(quest.running())} | quest.facts()
        built = (ROOT / "quest/VERSION").read_text().strip()
        if not facts["app"]:
            out["missing"].append("the app is not on the headset: othervisor.py install --only headset")
        elif facts["app"] != built:
            out["missing"].append(f"the headset has the app {facts['app']}, and here it is {built}")
        if (facts["battery"] or 100) < 25 and not facts["charging"]:
            out["missing"].append(f"the headset has {facts['battery']}% of battery")
        if (facts["heat"] or 0) >= 2:
            out["missing"].append("the headset is hot: let it rest")
        if (facts["free_mb"] or 9999) < 1024:
            out["missing"].append(f"the headset has only {facts['free_mb']} MB free")
    return out, 0 if not out["missing"] else 1


@command("wifi", "the headset by the network too, without the cable, until it restarts", 60, quest=True)
def wifi(args, quest):
    if ":" in quest.connection:
        return {"connection": quest.connection}, 0
    address = quest.shell("ip -4 -o addr show wlan0").split("inet ")[-1].split("/")[0].strip()
    if not address[:1].isdigit():
        raise Problem("the headset is not on a Wi-Fi network")
    serial = quest.shell("getprop ro.serialno")
    quest.adb("tcpip", "5555")
    connection = f"{address}:5555"
    if not wait_for(lambda: "connected" in (devices.adb("connect", connection, seconds=6) or (1, ""))[1], 20, 1):
        raise Problem(f"the headset did not answer at {connection}")
    devices.remember("headset", serial, connection)
    return {"connection": connection}, 0


# ---- building and sending ----


@command("build", "builds what changed: libraries, service, quest, or all of them", 900,
         arguments=lambda p: p.add_argument("parts", nargs="*", metavar="PART", help="libraries, service, quest (default: all)"))
def build(args):
    from . import builds
    wrong = set(args.parts) - set(builds.PARTS)
    if wrong:
        raise Problem(f"unknown part: {', '.join(wrong)}")
    changed = builds.build(tuple(args.parts) or tuple(builds.PARTS))
    return {"changed": changed}, 0


@command("send", "sends what is different from what the devices have, and starts it", 600, ps5=True, quest=False)
def send(args, ps5, quest):
    from . import builds
    builds.keep()
    return {"sent": builds.install(ps5, quest)}, 0


def versions_arguments(p):
    p.add_argument("--good", metavar="NAME", help="says that this version works")
    p.add_argument("--bad", metavar="NAME", help="says that it does not")


@command("versions", "the versions kept here, and which ones a round found good", 30, arguments=versions_arguments)
def versions(args):
    from . import builds
    for name, good in ((args.good, True), (args.bad, False)):
        if name:
            builds.judge(name, good)
    return {"now": builds.current(), "versions": builds.versions()}, 0


@command("rollback", "goes back to the last version that worked, here and on the devices", 600, ps5=True, quest=False,
         arguments=lambda p: p.add_argument("name", nargs="?", help="that version instead"))
def rollback(args, ps5, quest):
    from . import builds
    chosen = builds.restore(args.name)
    say(f"back to {chosen['name']}: {chosen['commit']} {chosen['subject']}")
    return {"version": chosen, "sent": builds.install(ps5, quest)}, 0


def watch_arguments(p):
    p.add_argument("--game", help="opens this game again when the libraries change")
    p.add_argument("--test", action="store_true", help="also runs the tests of what changed")


@command("watch", "save a file, and what changed is built, sent and started again; Ctrl+C ends", None, ps5=False, arguments=watch_arguments)
def watch(args):
    from . import builds, rounds
    ps5, quest = None, None
    with contextlib.suppress(devices.NotFound):
        ps5 = ps5_of(args)
    with contextlib.suppress(devices.NotFound):
        quest = quest_of(args)
    say("watching; " + (" and ".join(name for name, there in (("the PS5", ps5), ("the headset", quest)) if there) or "no device: only building"))
    title = rounds.title_of(args.game) if args.game else None
    parts = {"libraries": ("ps5/libraries", "ps5/link", "protocol"), "service": ("ps5/service", "protocol", "locales", "brand", "ps5/libraries"),
             "quest": ("quest", "protocol", "locales", "brand")}

    def seen():
        return {path: path.stat().st_mtime_ns for folder in {one for group in parts.values() for one in group}
                for path in (ROOT / folder).rglob("*") if path.is_file() and "__pycache__" not in path.parts}

    before = seen()
    try:
        while True:
            time.sleep(0.5)
            now = seen()
            touched = {str(path.relative_to(ROOT)).replace("\\", "/") for path in now.keys() | before.keys() if now.get(path) != before.get(path)}
            if not touched:
                continue
            time.sleep(0.3)  # an editor may save several at once
            before = seen()
            say("changed: " + ", ".join(sorted(touched)))
            wanted = tuple(part for part, folders in parts.items() if any(name.startswith(f"{folder}/") for name in touched for folder in folders))
            try:
                changed = builds.build(wanted)
                if args.test:
                    subprocess.run([sys.executable, "tests/run.py", "--changed"], cwd=ROOT)
                if changed and (ps5 or quest):
                    if title and ps5 and any(name in othervisor.LIBS for name in changed):
                        ps5.close(title)
                    sent = builds.install(ps5 if any(name != "Othervisor.apk" for name in changed) else None,
                                          quest if "Othervisor.apk" in changed else None)
                    if quest and "Othervisor.apk" in sent:
                        quest.start_app()
                    if title and ps5 and any(name in othervisor.LIBS for name in sent):
                        ps5.open(title)
            except (Exception, SystemExit) as error:
                say(str(error))
    except KeyboardInterrupt:
        return {}, 0


# ---- driving ----


def game_arguments(p):
    p.add_argument("title", nargs="?", help="its title id, or part of a name in `games`")
    p.add_argument("--name", help="what you call it")
    p.add_argument("--press", nargs="+", metavar="BUTTON", help="what gets from its start into VR, as in `press`")
    p.add_argument("--wait", type=float, help="seconds before pressing")


@command("games", "your games: what rounds run, and the buttons that take each one into VR", 10, arguments=game_arguments)
def games(args):
    from . import rounds
    if args.title:
        rounds.set_game(rounds.title_of(args.title), name=args.name, press=args.press, wait=args.wait)
    return {"games": rounds.games()}, 0


def one_game(p):
    p.add_argument("title", help="title id, or part of a name in `games`")


@command("open", "opens a game on the PS5", 90, ps5=True, arguments=one_game)
def open_(args, ps5):
    from . import rounds
    title = rounds.title_of(args.title)
    ps5.open(title)
    good = wait_for(lambda: ((ps5.state() or {}).get("game") or {}).get("title") == title, 40, 1)
    return {"open": bool(good), "title": title}, 0 if good else 1


@command("close", "closes a game on the PS5", 60, ps5=True, arguments=one_game)
def close(args, ps5):
    from . import rounds
    title = rounds.title_of(args.title)
    ps5.close(title)
    return {"closed": title}, 0


@command("press", "presses buttons: on the PS5 (up cross wait:2 ps:1.2), or on the headset with --quest (panel at:446,220)", 300,
         arguments=lambda p: (p.add_argument("buttons", nargs="+"), p.add_argument("--quest", action="store_true")))
def press(args):
    if args.quest:
        quest_of(args).hands(args.buttons)
    else:
        import press as presser
        done = subprocess.run([sys.executable, presser.__file__, "--host", ps5_of(args).host, *args.buttons], capture_output=True, text=True)
        if done.returncode:
            raise Problem(done.stderr.strip()[-500:] or "the buttons were not pressed")
    return {"pressed": args.buttons}, 0


def photo_arguments(p):
    p.add_argument("what", choices=("headset", "tv", "both"), nargs="?", default="both")
    p.add_argument("--output", type=Path, help="folder (default: a new one in logs/bench)")


@command("photo", "a photo of what the headset shows and of the PS5 screen, and what is wrong in them", 90, arguments=photo_arguments)
def photo(args):
    from . import pictures, rounds
    folder = args.output or rounds.new_folder("photo")
    folder.mkdir(parents=True, exist_ok=True)
    out = {}
    if args.what != "tv":
        quest = quest_of(args, needed=args.what == "headset")
        if quest and quest.photo(folder / "headset.png"):
            out["headset"] = {"file": str(folder / "headset.png")} | pictures.check(folder / "headset.png")
    if args.what != "headset":
        _, shot = rounds.tv_photo(ps5_of(args), folder)
        if shot:
            out["tv"] = {"file": str(shot)} | pictures.check(shot)
    if not out:
        raise Problem("no photo could be taken")
    return out, 1 if any(one["problems"] for one in out.values()) else 0


def record_arguments(p):
    p.add_argument("--seconds", type=int, default=20)
    p.add_argument("--output", type=Path, help="folder (default: a new one in logs/bench)")
    p.add_argument("--screen", action="store_true", help="the PS5 screen, and not the game in VR")


@command("record", "records what the PS5 sends, as a video, with a fake headset", 900, ps5=True, arguments=record_arguments)
def record(args, ps5):
    from . import pictures, rounds
    folder = args.output or rounds.new_folder("video")
    folder.mkdir(parents=True, exist_ok=True)
    done = subprocess.run([sys.executable, str(rounds.FAKE), "--host", ps5.host, "--still", *(["--screen"] if args.screen else []),
                           "--seconds", str(args.seconds), "--output", str(folder / "video")], capture_output=True, text=True,
                          timeout=args.seconds + 30)
    found = sorted(folder.glob("video*.h26?"))
    if not found:
        raise Problem("nothing arrived: " + "\n".join(done.stdout.splitlines()[-3:]))
    return {"files": [str(path) for path in found], "problems": pictures.check(found[-1], eyes=not args.screen)["problems"]}, 0


def logs_arguments(p):
    p.add_argument("--find", metavar="TEXT", help="only the lines with this")
    p.add_argument("--lines", type=int, default=60, help="of each log, from the end")


@command("logs", "the logs of both devices, and the faults known in them", 60, arguments=logs_arguments)
def logs(args):
    from . import faults, rounds
    texts = {}
    with contextlib.suppress(devices.NotFound):
        ps5 = ps5_of(args)
        texts = {name: ps5.log(name) for name in rounds.LOG_NAMES}
    quest = quest_of(args, needed=not texts)
    if quest:
        code, text = quest.adb("logcat", "-d", "-v", "time", "-s", "Othervisor:V", "DEBUG:V", "libc:F")
        texts["headset"] = text if not code else ""
    out = {name: [line for line in text.splitlines() if not args.find or args.find.lower() in line.lower()][-args.lines:]
           for name, text in texts.items() if text}
    return {"logs": out, "faults": [one | {"log": name} for name, text in texts.items() for one in faults.recognize(text)]}, 0


# ---- testing and measuring ----


def test_arguments(p):
    p.add_argument("tests", nargs="*", metavar="TEST")
    p.add_argument("--all", action="store_true", help="also what already passed as it is now")
    p.add_argument("--long", action="store_true", help="with more and different random input")


@command("test", "the tests on the PC, only of what changed since they passed", 900, arguments=test_arguments)
def test(args):
    options = [*([] if args.all or args.long else ["--changed"]), *(["--long"] if args.long else [])]
    done = subprocess.run([sys.executable, "tests/run.py", *options, *args.tests], cwd=ROOT, stdout=sys.stderr if args.json else None)
    return {"passed": done.returncode == 0}, done.returncode and 1


def round_arguments(p):
    p.add_argument("titles", nargs="*", metavar="GAME", help="title ids or names (default: every one in `games`)")
    p.add_argument("--seconds", type=int, default=60, help="how long to watch each one")
    p.add_argument("--fake", action="store_true", help="with the fake headset, even if the headset is there")
    p.add_argument("--no-build", action="store_true", help="with what is in dist/")
    p.add_argument("--no-install", action="store_true", help="with what the devices have")
    p.add_argument("--set", nargs="+", default=[], metavar="KEY=VALUE", help="settings of config.ini, only for this round")


@command("round", "builds, installs, plays each game, measures, closes, and says what got better or worse", 3600, ps5=True, arguments=round_arguments)
def round_(args, ps5):
    from . import rounds
    quest = None if args.fake else quest_of(args, needed=False)
    if not quest:
        say("with the fake headset")
    titles = [rounds.title_of(word) for word in args.titles] or list(rounds.games())
    results = rounds.run(ps5, quest and quest.connection, titles, args.seconds, install=not args.no_install,
                         build=not args.no_build, settings=args.set)
    return {"rounds": results}, 0 if all(one["good"] for one in results) else 1


def compare_arguments(p):
    p.add_argument("old", nargs="?", help="number of a round, or a version (default: the one before)")
    p.add_argument("new", nargs="?", help="the other one (default: the last)")
    p.add_argument("--game", help="of this game")


@command("compare", "what got better and worse between two rounds", 30, arguments=compare_arguments)
def compare(args):
    from . import history, rounds
    title = rounds.title_of(args.game) if args.game else None

    def pick(word, among):
        found = [one for one in among if str(one["id"]) == word or (one["version"] or "").startswith(word)]
        if not found:
            raise Problem(f"no round {word}")
        return found[0]

    known = history.read(title, limit=500)
    if not known:
        raise Problem("no round was run yet")
    new = pick(args.new, known) if args.new else known[0]
    same = [one for one in known if one["game"] == new["game"] and one["headset"] == new["headset"] and one["id"] < new["id"]]
    if not same and not args.old:
        raise Problem("there is only one round of this game")
    old = pick(args.old, known if args.new else same) if args.old else same[0]
    told = history.compare(old, new)
    return told | {"game": new["name"], "verdict": history.verdict(told)}, 1 if told["broke"] or told["worse"] else 0


def history_arguments(p):
    p.add_argument("game", nargs="?")
    p.add_argument("--last", type=int, default=15, help="how many")


@command("history", "the numbers of the last rounds", 30, arguments=history_arguments)
def history_(args):
    from . import history, rounds
    return {"rounds": history.read(rounds.title_of(args.game) if args.game else None, limit=args.last)}, 0


def ab_arguments(p):
    one_game(p)
    p.add_argument("--a", nargs="+", default=[], metavar="KEY=VALUE", help="settings of A (default: as they are)")
    p.add_argument("--b", nargs="+", required=True, metavar="KEY=VALUE", help="settings of B")
    p.add_argument("--seconds", type=int, default=45, help="of each round")
    p.add_argument("--turns", type=int, default=2, help="how many times each")
    p.add_argument("--fake", action="store_true", help="with the fake headset")


@command("ab", "the same game with two settings, in turns, and which one is better", 3600, ps5=True, arguments=ab_arguments)
def ab(args, ps5):
    from . import rounds
    quest = None if args.fake else quest_of(args, needed=False)
    told = rounds.ab(ps5, quest and quest.connection, rounds.title_of(args.title), args.a, args.b, args.seconds, args.turns)
    return told, 0


def soak_arguments(p):
    one_game(p)
    p.add_argument("--minutes", type=int, default=30)
    p.add_argument("--with", dest="actions", nargs="+", default=["play"], choices=("play", "reopen", "network", "sleep"),
                   help="in turns: play a stretch, close and open again, lose the network, sleep and wake")
    p.add_argument("--fake", action="store_true", help="with the fake headset")


@command("soak", "a long round left alone: 30 minutes or more, opening again, losing the network, sleeping", None, ps5=True, arguments=soak_arguments)
def soak(args, ps5):
    from . import rounds
    quest = None if args.fake else quest_of(args, needed=False)
    results = rounds.soak(ps5, quest and quest.connection, rounds.title_of(args.title), args.minutes, tuple(args.actions))
    return {"rounds": results}, 0 if results and all(one["good"] for one in results) else 1


def bisect_arguments(p):
    one_game(p)
    p.add_argument("--good", required=True, metavar="COMMIT", help="one that worked, as a tag")
    p.add_argument("--bad", default="HEAD", metavar="COMMIT")
    p.add_argument("--problem", metavar="KIND", help="only this problem counts: black, frozen, torn, 'no picture'...")
    p.add_argument("--seconds", type=int, default=40)
    p.add_argument("--fake", action="store_true", help="with the fake headset")


@command("bisect", "finds which commit broke a game, with a round for each one tried", None, ps5=True, arguments=bisect_arguments)
def bisect(args, ps5):
    from . import rounds
    quest = None if args.fake else quest_of(args, needed=False)
    return rounds.bisect(ps5, quest and quest.connection, rounds.title_of(args.title), args.good, args.bad, args.seconds, args.problem), 0


# ---- problems ----


def report_arguments(p):
    p.add_argument("--round", metavar="FOLDER", type=Path, help="of a round, instead of what the devices have now")
    p.add_argument("--note", default="", help="what you saw")


@command("report", "one file with everything about a problem and nothing about you", 120, arguments=report_arguments)
def report(args):
    from . import report as writer
    ps5 = quest = None
    if not args.round:
        with contextlib.suppress(devices.NotFound):
            ps5 = ps5_of(args)
        quest = quest_of(args, needed=not ps5)
    return {"file": str(writer.write(args.round, ps5, quest, args.note))}, 0


@command("explain", "known faults and crashes in a log, with the function and the line", 60,
         arguments=lambda p: p.add_argument("files", nargs="+", type=Path, metavar="LOG"))
def explain(args):
    from . import faults, report
    out = {"faults": [], "crashes": []}
    for path in args.files:
        text = path.read_text(encoding="utf-8", errors="replace")
        out["faults"] += [one | {"log": path.name} for one in faults.recognize(text)]
        if told := report.explain(text):
            out["crashes"].append(told)
    return out, 0


# ---- without devices, and the page ----


def pc_arguments(p):
    p.add_argument("--video", type=Path, help="H.264 or H.265 the fake PS5 shows (default: a test picture)")
    p.add_argument("--loading", action="store_true", help="the game loads in the dark first, and twice more later on")
    p.add_argument("--flat", action="store_true", help="the PS5 screen in place of a game in VR")
    p.add_argument("--calls", type=Path, help="calls recorded from a game: plays them with the real libraries of the PS5")
    p.add_argument("--network", default="good", help="good, weak-wifi, busy-router, cable-pulled, or loss=2,delay=20,jitter=10")
    p.add_argument("--profile", default="quest2", help="headset to look like: quest2, quest3, quest3s, questpro; or panel, to read the panel up close")
    p.add_argument("--motion", type=Path, help="movement to play back, recorded with --record-motion or with the headset")
    p.add_argument("--record-motion", type=Path, help="writes the movement of mouse and keyboard here")
    p.add_argument("--script", nargs="+", default=[], metavar="ACTION", help="what to do by itself: panel at:446,220 photo:panel.png wait:2")
    p.add_argument("--seconds", type=float, default=0, help="ends by itself")
    p.add_argument("--hidden", action="store_true", help="without a window")


@command("pc", "the app of the headset in a window, with a fake PS5 or recorded calls, all on this computer", None, arguments=pc_arguments)
def pc(args):
    from . import pc as desktop
    return desktop.run(args)


def calls_arguments(p):
    one_game(p)
    p.add_argument("--seconds", type=int, default=60)
    p.add_argument("--output", type=Path)


@command("calls", "records what a game asks of the libraries, to play it back on the PC", 900, ps5=True, arguments=calls_arguments)
def calls(args, ps5):
    from . import calls as recorder
    from . import rounds
    return recorder.record(ps5, rounds.title_of(args.title), args.seconds, args.output), 0


def app_arguments(p):
    p.add_argument("--no-browser", action="store_true", help="only prints the address")
    p.add_argument("--port", type=int, default=0)


@command("app", "the workbench in a page on this computer", None, arguments=app_arguments)
def app(args):
    from . import server
    return server.run(args)


# ---- the terminal ----


def show(value, indent=0):
    """A result for a person."""
    pad = "  " * indent
    if isinstance(value, dict):
        for key, one in value.items():
            if one is None or one == [] or one == {} or one == "":
                continue
            if isinstance(one, (dict, list)):
                print(f"{pad}{str(key).replace('_', ' ')}:")
                show(one, indent + 1)
            else:
                print(f"{pad}{str(key).replace('_', ' ')}: {'yes' if one is True else 'no' if one is False else one}")
    elif isinstance(value, list):
        for one in value:
            if isinstance(one, dict) and "text" in one:
                print(f"{pad}{one['text']}")
            elif isinstance(one, dict):
                show(one, indent)
                print()
            else:
                print(f"{pad}{one}")


def show_history(told):
    for one in reversed(told["rounds"]):
        numbers = one["metrics"]
        print(f"{one['id']:4} {time.strftime('%d/%m %H:%M', time.localtime(one['time']))} {one['name'][:26]:26} {(one['version'] or '')[:8]:8} "
              f"{one['headset']:8} {numbers.get('fps', 0):5.0f} fps {numbers.get('delay_ms', 0):5.0f} ms {numbers.get('start_s', 0):4.0f} s  "
              + ("good" if one["good"] else "; ".join(problem["text"] for problem in one["problems"])[:90]))


def show_versions(told):
    for one in told["versions"]:
        print(f"{'*' if one['name'] == told['now'] else ' '} {one['name']} {time.strftime('%d/%m %H:%M', time.localtime(one['time']))} "
              f"{ {True: 'good', False: 'bad', None: '?'}[one['good']]:4} {one['commit']}{'+' if one['changed'] else ' '} {one['subject'][:80]}")


def show_logs(told):
    for name, lines in told["logs"].items():
        print(f"== {name}")
        print("\n".join(lines))
    show({"faults": told["faults"]})


SHOWN = {"history": show_history, "versions": show_versions, "logs": show_logs, "round": lambda told: None, "soak": lambda told: None,
         "ab": lambda told: print(told["verdict"]),
         "explain": lambda told: (show({"faults": told["faults"]}), print("\n".join(told["crashes"]) or "no crash of ours in it"))}


def main(words):
    for stream in (sys.stdout, sys.stderr):
        with contextlib.suppress(AttributeError):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(prog="othervisor.py", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog="From the installer: " + ", ".join(othervisor.OWN) + " (othervisor.py --help).")
    commands = parser.add_subparsers(dest="command", required=True, metavar="COMMAND")
    shared = argparse.ArgumentParser(add_help=False)
    shared.add_argument("--json", action="store_true", help="the result as one JSON object")
    shared.add_argument("--limit", type=float, help="seconds the command may take; 0 = no limit")
    shared.add_argument("--host", help="address of the PS5 (default: PS5_HOST, or the one remembered)")
    shared.add_argument("--device", help="name of the PS5, when several are remembered")
    shared.add_argument("--headset", help="name of the headset, when several are remembered")
    for name, one in COMMANDS.items():
        sub = commands.add_parser(name, help=one["help"], description=one["help"], parents=[shared])
        if one["arguments"]:
            one["arguments"](sub)
    commands.add_parser("help", help="this")
    args = parser.parse_args(words)
    if args.command == "help":
        parser.print_help()
        return 0
    chosen = COMMANDS[args.command]
    if hasattr(signal, "SIGBREAK"):  # how the page asks for a stop on Windows
        signal.signal(signal.SIGBREAK, signal.default_int_handler)
    dog = Watchdog(args.limit if args.limit is not None else chosen["limit"])
    result, code, error = {}, 1, ""
    try:
        with contextlib.redirect_stdout(sys.stderr if args.json else sys.stdout):
            given = [args]
            if chosen["ps5"]:
                given.append(ps5_of(args))
            if chosen["quest"] is not None:
                given.append(quest_of(args, chosen["quest"]))
            result, code = chosen["run"](*given)
    except devices.NotFound as missing:
        error, code = str(missing), 3
    except KeyboardInterrupt:
        error, code = ("out of time", 4) if dog.late else ("stopped", 1)
    except SystemExit as stop:
        error, code = str(stop.code), 1
    except (OSError, subprocess.SubprocessError, ValueError) as problem:
        error, code = f"{type(problem).__name__}: {problem}", 1
    finally:
        dog.ended.set()
    if args.json:
        print(json.dumps({"command": args.command, "ok": code == 0, "code": code} | ({"error": error} if error else {}) | {"result": result},
                         ensure_ascii=False))
    else:
        if result:
            SHOWN.get(args.command, show)(result)
        if error:
            print(error, file=sys.stderr)
    return code

