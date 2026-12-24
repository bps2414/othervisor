#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/simulators/fake_ps5.py and fake_headset.py against the real code on the other side.

    simulators.py program folder app|ps5|alone [network]

program is tests/simulators.cpp compiled; app = fake_ps5.py with the app, ps5 = fake_headset.py with the PS5, alone =
by address only and the two with each other; "network" = we are in a network of our own (tests/run.py
creates one), where broadcast works and can be switched off.
"""
import os
import re
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
SIMULATORS = os.path.join(HERE, "..", "tools", "simulators")
sys.path.insert(0, SIMULATORS)
import fake_ps5 as proto  # noqa: E402

FFMPEG = shutil.which("ffmpeg") and shutil.which("ffprobe")
FAKE_PS5, FAKE_HEADSET = (os.path.join(SIMULATORS, name) for name in ("fake_ps5.py", "fake_headset.py"))
PROGRAM = FOLDER = ""
OWN_NETWORK = False
failures = 0


def check(condition, text):
    global failures
    if not condition:
        failures += 1
        print(f"    FAILED: {text}")
    return condition


def path(name):
    return os.path.join(FOLDER, name)


def make_video(name):
    """0.4 s between whole pictures; without ffmpeg, NALs right in shape and with random content."""
    if FFMPEG:
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=640x360:r=60:d=4",
                        "-c:v", "libx264", "-preset", "ultrafast", "-bf", "0", "-g", "24", "-b:v", "12M",
                        "-maxrate", "12M", "-bufsize", "2M", "-pix_fmt", "yuv420p", name], check=True)
        return
    import random
    random.seed(1)
    sps = bytes([0, 0, 0, 1, 0x67, 66, 0xC0, 30]) + bits("1 1 1 010 0 000010100 0000010111 1 1 1 00101 1 00101 1 0")
    # 40x23 blocks with 8 lines cropped = 640x360
    with open(name, "wb") as f:
        for i in range(240):
            body = bytes(random.randrange(1, 256) for _ in range(random.randrange(3000, 40000)))
            f.write((sps + b"\0\0\0\1\x68\xce\x3c\x80" if i % 24 == 0 else b"")
                    + b"\0\0\0\1" + (b"\x65\x88" if i % 24 == 0 else b"\x41\x9a") + body)


def bits(text):
    text = text.replace(" ", "")
    text += "0" * (-len(text) % 8)
    return bytes(int(text[i:i + 8], 2) for i in range(0, len(text), 8))


def run(tool, program, seconds):
    """Both at once; the program has the last word, the tool gets a limit for safety."""
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", ASAN_OPTIONS="detect_leaks=0")
    with open(path("tool.txt"), "w+", encoding="utf-8") as log:
        side = subprocess.Popen([sys.executable, *tool], stdout=log, stderr=subprocess.STDOUT, env=env)
        try:
            main = subprocess.run([PROGRAM, *program], capture_output=True, text=True, timeout=seconds + 30, env=env)
            code, out = main.returncode, main.stdout + main.stderr[:2000]
        except subprocess.TimeoutExpired:
            code, out = -1, "    hung\n"
        try:
            side_code = side.wait(seconds + 10)
        except subprocess.TimeoutExpired:
            side.kill()
            side_code = -1
        log.seek(0)
        text = log.read()
    sys.stdout.write(out)
    check(code == 0, f"the program ended with {code}")
    if not check(side_code == 0 and "Traceback" not in text, f"{os.path.basename(tool[0])} ended with {side_code}"):
        print("\n".join("      " + line for line in text.splitlines()[-12:]))
    return text


def check_order(name, received, frames, least):
    """The pictures are those of the file, byte for byte, in order, and only a whole one follows a jump."""
    index = {}
    for i, (_, data) in enumerate(frames):
        index.setdefault(data, i)
    places = [index.get(data) for data in received]
    check(None not in places, f"{name}: {places.count(None)} of {len(places)} pictures are not those of the file")
    bad = sum(b is not None and b != (a + 1) % len(frames) and not frames[b][0]
              for a, b in zip(places, places[1:]) if a is not None)
    check(bad == 0, f"{name}: {bad} jumps without a whole picture")
    check(len(received) >= least, f"{name}: only {len(received)} pictures, expected {least:.0f}")


def decodes(name):
    if FFMPEG:
        errors = subprocess.run(["ffmpeg", "-v", "error", "-i", name, "-f", "null", "-"],
                                capture_output=True, text=True).stderr
        check(not errors, f"{os.path.basename(name)} does not decode cleanly: {errors[:300]}")


def read_dump(name):
    out = []
    with open(name, "rb") as f:
        while head := f.read(12):
            out.append(f.read(struct.unpack("<3I", head)[2]))
    return out


def broadcast(on):
    if OWN_NETWORK:
        subprocess.run(["ip", "link", "set", "d0", "up" if on else "down"], check=True)
        if on:
            subprocess.run(["ip", "route", "replace", "default", "dev", "d0"], check=True)


def local():
    return [] if OWN_NETWORK else ["--host", "127.0.0.1"]


def prepare(video):
    """The pictures of the video, checked and written the way the program reads them."""
    make_video(video)
    with open(video, "rb") as f:
        data = f.read()
    frames = proto.split_frames(data, False)
    check(b"".join(d for _, d in frames) == data, "splitting into pictures lost bytes")
    check(proto.video_size(data, False) == (640, 360), f"size read: {proto.video_size(data, False)}")
    with open(path("pictures.bin"), "wb") as f:
        for i, (key, body) in enumerate(frames):
            f.write(struct.pack("<3I", i, key, len(body)) + body)
    return frames


def split_like_ffmpeg(video, frames):
    """The split into pictures against that of who knows the subject."""
    if not FFMPEG:
        return
    probe = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "packet=size,flags", "-of", "csv=p=0", video],
                           capture_output=True, text=True).stdout.split()
    check([(int(line.split(",")[0]), "K" in line) for line in probe] == [(len(d), k) for k, d in frames],
          "the split into pictures differs from ffprobe's")
    hevc = path("input.h265")
    made = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=640x360:r=60:d=1", "-c:v",
                           "libx265", "-preset", "ultrafast", "-bf", "0", "-x265-params", "keyint=20:log-level=none",
                           hevc], capture_output=True).returncode == 0
    if made:
        with open(hevc, "rb") as f:
            data = f.read()
        parts = proto.split_frames(data, True)
        check(len(parts) == 60 and sum(k for k, _ in parts) == 3 and proto.video_size(data, True) == (640, 360),
              f"H.265: {len(parts)} pictures, {proto.video_size(data, True)}")


def app(video, frames):
    print("fake_ps5.py with the app's Client, 2% loss:")
    broadcast(True)
    text = run([FAKE_PS5, video, "--loss", "2", "--seconds", "7", *local()], ["app", "5", path("app.bin")], 7)
    received = read_dump(path("app.bin"))
    check_order("app", received, frames, 5 * 60 * 0.7)
    with open(path("app.h264"), "wb") as f:
        f.write(b"".join(received))
    decodes(path("app.h264"))
    # what it prints is what the app sent
    for wanted in (r"Test Quest at [\d.]+, displays of 72, 90, 120 Hz, H.265 yes",
                   r"head \+0.10 \+1.60 -0.20 m, yaw \+17 pitch \+0 \(ok\)",
                   r"left -0.20 \+1.10 -0.40 m, yaw \+0 pitch \+29 \(estimated\)", r"right .* \(lost\)",
                   r"buttons A X MENU R2 \|", r"sticks \+0.00 \+0.00 / \+0.00 -0.75 \| triggers 0.00 0.80",
                   r"eyes 64.0 mm \| display 41 ms", r"delay 33 ms, decodes in 4.0 ms", r"[1-9]\d* resends",
                   r"headset disconnected: the app closed"):
        check(re.search(wanted, text), f"fake_ps5.py did not show {wanted!r}")


def ps5(video, frames):
    print("fake_headset.py with the PS5's network, 2% loss:")
    broadcast(True)
    text = run([FAKE_HEADSET, "--loss", "2", "--seconds", "11", "--output", path("recorded")],
               ["ps5", "8", path("pictures.bin"), *local()[1:]], 11)
    with open(path("recorded.h264"), "rb") as f:
        data = f.read()
    check_order("recording", [d for _, d in proto.split_frames(data, False)], frames, 8 * 60 * 0.7)
    decodes(path("recorded.h264"))
    rows = re.findall(r"(\d+) pictures \(\d+ whole\), ([\d.]+) Mbit/s, delay (-?[\d.]+) ms", text)
    middle = rows[2:6]
    check(len(middle) == 4 and all(30 < int(q) < 75 and 5 < float(m) < 30 and 0 < float(a) < 100 for q, m, a in middle),
          f"odd rate or delay: {middle}")
    lost = re.findall(r"(\d+) of (\d+) packets lost", text)
    check(lost and 0.01 < int(lost[-1][0]) / int(lost[-1][1]) < 0.04, f"measured loss: {lost[-1:]}")
    check(re.search(r"sound (19\d|20\d|21\d|18\d) packets", text), "sound did not arrive in rhythm")
    check(re.search(r"rumble 0 [1-9]", text), "the rumble did not arrive")
    # the goodbye is a single packet and may be one of the 2%: then the silence ends the session
    check(re.search(r"PS5 disconnected: (the game closed VR|no answer)", text), "did not see the end of the session")


def alone(video, frames):
    print(f"by address only, on 127.0.0.1{'' if OWN_NETWORK else ' (no network of our own: broadcast not tested)'}:")
    broadcast(False)
    text = run([FAKE_HEADSET, "--seconds", "4", "--output", path("recorded")],
               ["ps5", "2", path("pictures.bin"), "127.0.0.1"], 4)
    check("PS5 disconnected: the game closed VR" in text, "the goodbye did not arrive, with no loss")
    if OWN_NETWORK:  # without broadcast, the headset announcing itself to --host is enough for the fake PS5
        with open(path("announce.txt"), "w+", encoding="utf-8") as log:
            side = subprocess.Popen([sys.executable, FAKE_PS5, video, "--seconds", "3"], stdout=log)
            code = subprocess.run([sys.executable, FAKE_HEADSET, "--host", "127.0.0.1", "--seconds", "2.5", "--output",
                                   path("recorded")], stdout=subprocess.DEVNULL).returncode
            check(side.wait() == 0 and code == 0, "the two simulators did not find each other by the announcement")


def main():
    global PROGRAM, FOLDER, OWN_NETWORK
    if len(sys.argv) < 4 or sys.argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0 if len(sys.argv) > 1 else 2
    PROGRAM, FOLDER, which = sys.argv[1:4]
    OWN_NETWORK = len(sys.argv) > 4
    video = path("input.h264")
    frames = prepare(video)
    {"app": app, "ps5": ps5, "alone": alone}[which](video, frames)
    if which == "app":
        split_like_ffmpeg(video, frames)
    print("simulators:", f"{failures} failures" if failures else "all passed")
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())
