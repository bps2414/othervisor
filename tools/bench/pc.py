# SPDX-License-Identifier: GPL-3.0-or-later
"""Everything on this computer: the app of the headset in a window (quest/desktop), the service of the PS5, and a fake
PS5 or the calls recorded from a game, in a network of their own that can be made as bad as one wants.

Runs on Linux; on Windows it goes through WSL by itself. What it cannot show: how the headset feels, how fast and how hot
it is, and faults of the GPU and of the encoder of the PS5."""
import contextlib
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from . import faults, pictures
from .base import LOGS, ROOT, Problem, ffmpeg, say, wait_for

# Tangents of what the left eye sees: outer, inner, up, down. Those of the Quest 2 are the ones it told; the others come
# from the published fields of view, and the headset itself may say otherwise.
PROFILES = {
    "quest2": ("Quest 2", "72,80,90,120", (0.93, 1.0, 1.11, 1.19)),
    "quest3": ("Quest 3", "72,80,90,120", (1.376, 0.839, 0.966, 1.111)),
    "quest3s": ("Quest 3S", "72,80,90,120", (0.93, 1.0, 1.11, 1.19)),
    "questpro": ("Quest Pro", "72,90", (1.2, 0.9, 1.0, 1.1)),
    "panel": ("Panel up close", "72,80,90,120", (0.5, 0.5, 0.22, 0.42)),  # no headset: what is ahead at about its real size, to read
}
# Each way: what the wire itself does. pulled = nothing goes through from second 10 to 18, again and again.
NETWORKS = {
    "good": "",
    "weak-wifi": "delay 4ms 6ms distribution normal loss 1% 25% rate 45mbit",
    "busy-router": "delay 12ms 20ms distribution normal loss 0.3% rate 80mbit",
    "cable-pulled": "",
}
NAMES = {"loss": ("loss", "%"), "rate": ("rate", "mbit"), "duplicate": ("duplicate", "%"), "reorder": ("reorder", "%")}
OWN_NETWORK = """ip link set lo up && ip link add d0 type dummy && ip addr add 10.77.0.1/24 brd + dev d0 &&
ip link set d0 up && ip route add default dev d0 && exec "$@" """
INSIDE = "OTHERVISOR_PC_INSIDE"
APP = "quest/desktop"


def netem(text):
    """What tc wants for a network given by name or as loss=2,delay=20,jitter=10,rate=40."""
    if text in NETWORKS:
        return NETWORKS[text]
    parts = dict(one.partition("=")[::2] for one in text.split(","))
    try:
        values = {name: float(value) for name, value in parts.items()}
    except ValueError:
        raise Problem(f"network: {text} is none of {', '.join(NETWORKS)}, nor like loss=2,delay=20,jitter=10,rate=40") from None
    if wrong := set(values) - {"delay", "jitter", *NAMES}:
        raise Problem(f"network: unknown {', '.join(sorted(wrong))}")
    out = [f"delay {values.get('delay', 0):g}ms {values['jitter']:g}ms distribution normal" if values.get("jitter") else
           f"delay {values.get('delay', 0):g}ms"]
    return " ".join(out + [f"{NAMES[name][0]} {values[name]:g}{NAMES[name][1]}" for name in values if name in NAMES])


def tc(what):
    """The same for every packet of this small network. netem needs a queue longer than its own default."""
    subprocess.run(["tc", "qdisc", "del", "dev", "lo", "root"], capture_output=True)
    if what:
        done = subprocess.run(f"tc qdisc add dev lo root netem limit 20000 {what}".split(), capture_output=True, text=True)
        if done.returncode:
            raise Problem(f"network: {done.stderr.strip()} (the module sch_netem of Linux is needed)")


def linux_path(path):
    path = Path(path).resolve()
    if os.name != "nt":
        return str(path)
    return f"/mnt/{path.drive[0].lower()}{path.as_posix()[2:]}"


def through_wsl(args):
    """The same command, in WSL."""
    if not shutil.which("wsl"):
        raise Problem("this needs WSL, with Ubuntu 24.04 (docs/BUILDING.md)")
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or str(Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk")
    line = ["wsl", "env", f"ANDROID_HOME={linux_path(sdk)}", "python3", "othervisor.py", "pc", "--limit", "0",
            "--network", args.network, "--profile", args.profile, "--seconds", str(args.seconds)]
    for name in ("video", "calls", "motion", "record_motion"):
        if value := getattr(args, name):
            line += [f"--{name.replace('_', '-')}", linux_path(value)]
    line += ["--hidden"] if args.hidden else []
    line += ["--loading"] if args.loading else []
    line += ["--flat"] if args.flat else []
    line += ["--json"] if args.json else []
    line += ["--script", *args.script] if args.script else []
    done = subprocess.run(line, cwd=ROOT, stdout=subprocess.PIPE if args.json else None)
    if args.json:
        import json
        told = json.loads(done.stdout or b"{}")
        if error := told.get("error"):
            raise Problem(error)
        return told.get("result", {}), done.returncode
    return {}, done.returncode


def test_video(folder):
    """A picture with something different for each eye, made once."""
    path = folder / "test-2560x1280.h264"
    if not path.exists():
        folder.mkdir(parents=True, exist_ok=True)
        done = ffmpeg("-f", "lavfi", "-i", "testsrc2=1320x1280:r=60:d=5", "-filter_complex",
                      "split[a][b];[a]crop=1280:1280:40:0[l];[b]crop=1280:1280:0:0[r];[l][r]hstack", "-c:v", "libx264", "-preset",
                      "ultrafast", "-bf", "0", "-g", "30", "-b:v", "20M", "-pix_fmt", "yuv420p", path)
        if done.returncode:
            raise Problem(done.stderr.decode(errors="replace")[-500:])
    return path


def black_video(folder, source):
    """Half a second of nothing in the size of that video: what a game that loads sends."""
    path = folder / "black.h264"
    done = ffmpeg("-r", "60", "-i", source, "-frames:v", "30", "-vf", "drawbox=t=fill:c=black", "-c:v", "libx264", "-preset",
                  "ultrafast", "-bf", "0", "-g", "30", "-pix_fmt", "yuv420p", path)
    if done.returncode:
        raise Problem(done.stderr.decode(errors="replace")[-500:])
    return path


def motion(path, target):
    """A movement for the app: one written by it, or the head from a log of the headset with debug.othervisor.trace 1."""
    text = Path(path).read_text(encoding="utf-8", errors="replace")
    traced = re.findall(r"trace (\d+) \d+ \d+ \d+ -?\d+(?: [-\d.]+){7}((?: [-\d.]+){7})", text)
    if not traced:
        return Path(path)
    start = int(traced[0][0])
    lines = [f"{(int(at) - start) / 1e6:.4f}{pose}" for at, pose in traced if int(at) >= start]
    target.write_text("\n".join(lines) + "\n")
    return target


class Properties:
    """What setprop does on the headset, here: a file the app reads."""

    def __init__(self, path, **first):
        self.path, self.values = path, first
        self.write()

    def write(self):
        partial = self.path.with_suffix(".part")
        partial.write_text("".join(f"{name} {value}\n" for name, value in self.values.items() if value != ""))
        partial.replace(self.path)

    def set(self, name, value):
        self.values[name] = value
        self.write()


def player(properties, folder, photos, ps5):
    """The actions of tools/quest/hands.py, and some of the computer: sleep wake recenter both:1 set:name=value, and
    ps5:eyes ps5:flat (another picture takes over) ps5:bye ps5:lost (it goes quiet) ps5:back."""
    import hands

    class Hands(hands.Hands):
        def adb(self, *args, **_):
            found = re.fullmatch(r"setprop (\S+) '(.*)'", args[-1])
            properties.set(found[1], found[2])

        def play(self, word):
            name, _, rest = word.partition(":")
            if name == "photo":
                photos.append(photo(properties, folder, rest or f"photo{len(photos) + 1}.png"))
            elif name in ("sleep", "wake"):
                properties.set("desktop.sleep", "1" if name == "sleep" else "0")
            elif name == "recenter":
                properties.set("desktop.recenter", "1")
                time.sleep(0.2)
                properties.set("desktop.recenter", "")
            elif name == "both":
                properties.set("desktop.both", rest or "1")
            elif name == "ps5":
                ps5(rest)
            elif name == "set":
                properties.set(*rest.split("=", 1))
            else:
                super().play(word)

    return Hands("", None)


def photo(properties, folder, name):
    raw = folder / f"{Path(name).stem}-{time.monotonic_ns()}.pam"
    properties.set("desktop.photo", raw.name)
    if not wait_for(raw.exists, 5, 0.02):
        raise Problem("the app did not take the photo: it draws nothing while it sleeps")
    target = folder / Path(name).name
    ffmpeg("-i", raw, "-pix_fmt", "rgb24", target)
    raw.unlink()
    return target.name


def run(args):
    if args.profile not in PROFILES:
        raise Problem(f"profile: one of {', '.join(PROFILES)}")
    netem(args.network)
    if os.name == "nt":
        return through_wsl(args)
    if os.environ.get(INSIDE):
        return inside(args, Path(os.environ[INSIDE]))
    folder = Path(tempfile.mkdtemp(prefix="othervisor-pc-"))
    from objects import work_folder
    work = work_folder("pc")
    work.mkdir(parents=True, exist_ok=True)
    say("building")
    steps = [[sys.executable, "quest/build.py", "--desktop", str(work / "app")],
             [sys.executable, "ps5/service/build.py", "--host", str(work / "service"), str(work / "ps5")]]
    if args.calls:
        steps.append([sys.executable, "tools/bench/calls.py", "--build", str(work / "calls")])
    running = [subprocess.Popen(step, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) for step in steps]
    for step, one in zip(steps, running):
        text = one.communicate()[0]
        if one.returncode:
            raise Problem(f"{step[1]} did not build\n{text[-4000:]}")
    (work / "ps5/web").mkdir(parents=True, exist_ok=True)
    env = os.environ | {INSIDE: str(folder), "OTHERVISOR_PC_WORK": str(work)}
    try:
        done = subprocess.run(["unshare", "-rn", "bash", "-c", OWN_NETWORK, "-", sys.executable, "othervisor.py", *sys.argv[1:]],
                              cwd=ROOT, env=env, stdout=subprocess.PIPE if args.json else None)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    if args.json:
        import json
        told = json.loads(done.stdout or b"{}")
        if error := told.get("error"):
            raise Problem(error)
        return told.get("result", {}), done.returncode
    return {}, done.returncode


def inside(args, folder):
    """In the network of our own."""
    work = Path(os.environ["OTHERVISOR_PC_WORK"])
    name, rates, view = PROFILES[args.profile]
    properties = Properties(folder / "properties", **{"ro.product.model": name})
    env = os.environ | {"OTHERVISOR_DESKTOP": str(folder), "OTHERVISOR_FONT": str(ROOT / "brand/Onest.ttf"), "OTHERVISOR_RATES": rates,
                        "OTHERVISOR_VIEW": " ".join(map(str, view)), "OTHERVISOR_HIDDEN": "1" if args.hidden else "",
                        "EGL_PLATFORM": "surfaceless"}
    if args.motion:
        env["OTHERVISOR_MOTION"] = str(motion(args.motion, folder / "movement.txt"))
    if args.record_motion:
        env["OTHERVISOR_MOTION_OUT"] = str(args.record_motion)
    if args.hidden:
        env["OTHERVISOR_VIDEO"] = str(folder / "seen.mp4")
    logs, running, photos, over = [], [], [], threading.Event()
    left = False  # the fake PS5 said goodbye because it was told to

    def start(title, command, **options):
        log = open(folder / f"{title}.log", "a", encoding="utf-8")
        logs.append(log)
        running.append(subprocess.Popen(list(map(str, command)), stdout=log, stderr=subprocess.STDOUT, cwd=ROOT, **options))
        return running[-1]

    def pull():
        while not over.wait(10):
            tc("loss 100%")
            say("the cable is out")
            over.wait(8)
            tc("")
            say("the cable is back")

    failed = ""
    start("service", [work / "service"], env=os.environ | {"ASAN_OPTIONS": "detect_leaks=0"})
    if args.calls:
        ps5 = start("ps5", [sys.executable, "tools/bench/calls.py", "--play", args.calls, "--program", work / "calls",
                              *(["--once"] if args.hidden else [])])
    else:
        video = args.video or test_video(work)

        def fake(picture):
            return start("ps5", [sys.executable, "tools/simulators/fake_ps5.py", video, "--picture", picture,
                                 *(["--loading", black_video(folder, video)] if args.loading and picture == "eyes" else [])])
        ps5 = fake("flat" if args.flat else "eyes")

    def act(what):
        nonlocal ps5, left
        if args.calls:
            raise Problem("ps5: only without --calls")
        if what in ("lost", "back"):
            ps5.send_signal(signal.SIGSTOP if what == "lost" else signal.SIGCONT)
        elif what in ("bye", "eyes", "flat"):
            ps5.send_signal(signal.SIGCONT)
            ps5.send_signal(signal.SIGINT)
            ps5.wait(5)
            left = what == "bye"
            if what != "bye":
                ps5 = fake(what)
        else:
            raise Problem(f"ps5: {what} is none of eyes, flat, bye, lost, back")
    app = start("app", [work / "app"], env=env)
    began = time.monotonic()
    try:
        tc(netem(args.network))
        if args.network == "cable-pulled":
            threading.Thread(target=pull, daemon=True).start()
        if args.script:
            wait_for(lambda: "video: decoder" in (folder / "app.log").read_text(errors="replace") or app.poll() is not None, 15)
            time.sleep(1)
            hands = player(properties, folder, photos, act)
            for word in args.script:
                if app.poll() is not None:
                    break
                hands.play(word)
        elif not args.hidden:
            say("the window is open; Esc closes it")
        while app.poll() is None and not (args.seconds and time.monotonic() - began > args.seconds) and \
                not (args.script and args.hidden and not args.seconds):
            if not left and ps5.poll() is not None:
                if args.calls and not ps5.returncode:
                    break  # the recording ended
                failed = "the fake PS5 ended: " + (folder / "ps5.log").read_text(errors="replace")[-600:]
                break
            time.sleep(0.2)
        if app.poll() is None:
            properties.set("desktop.quit", "1")
            with contextlib.suppress(subprocess.TimeoutExpired):
                app.wait(10)
    finally:
        over.set()
        for one in reversed(running):
            if one.poll() is None:
                one.send_signal(signal.SIGINT if one is ps5 else signal.SIGTERM)
        for one in running:
            try:
                one.wait(5)
            except subprocess.TimeoutExpired:
                one.kill()
        for log in logs:
            log.close()
    kept = LOGS / f"{time.strftime('%Y%m%d-%H%M%S')}-pc"
    kept.mkdir(parents=True)
    for path in folder.iterdir():
        if path.suffix in (".log", ".png", ".mp4"):
            shutil.copy2(path, kept)
    problems = []
    if app.returncode not in (0, None):
        problems.append({"kind": "crash", "text": f"the app ended with {app.returncode}"})
    if (kept / "seen.mp4").exists():
        with contextlib.suppress(Problem):
            seen = pictures.check(kept / "seen.mp4", still_is_wrong=False)["problems"]
            problems += [one for one in seen if one["kind"] != "black" or one["at"]]  # it opens in the dark
    problems += [{"kind": one["id"], "text": one["cause"]} for one in faults.known(kept) if one["serious"]]
    if failed:
        problems.append({"kind": "ps5", "text": failed})
    out = {"folder": str(kept.relative_to(ROOT)), "photos": photos, "problems": problems, **numbers(kept)}
    return out, 1 if problems else 0


def numbers(folder):
    """What the fake PS5 heard from the app."""
    text = (folder / "ps5.log").read_text(encoding="utf-8", errors="replace")
    heard = re.findall(r"headset in 0\.5 s: (\d+) pictures, (\d+) lost, .*?delay (\d+) ms", text)
    if not heard:
        sent = sorted(int(one) for one in re.findall(r"video: (\d+) fps", text))  # from recorded calls, the PS5 code itself says it
        return {"fps": sent[len(sent) // 2]} if sent else {}
    delays = sorted(int(one[2]) for one in heard if one[2] != "0") or [None]  # 0 = not measured yet
    middle = sorted(int(one[0]) * 2 for one in heard)[len(heard) // 2]
    return {"fps": middle, "lost": sum(int(one[1]) for one in heard), "delay_ms": delays[len(delays) // 2]}
