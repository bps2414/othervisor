#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plays the PS5, to test the headset app without a console.

    uv run --no-project python tools/simulators/fake_ps5.py video.h264 [--host 192.168.0.50] [--fps 60] [--seconds 30]

It calls the headset by broadcast (and at --host, for a network that blocks broadcast), sends the video
in a loop, a 440 Hz tone and rumble while the trigger is pulled, and shows every second what the headset
sends back. The video is H.264 or H.265 in Annex B, with no B-frames and with frequent whole pictures,
because the stream jumps to the next one when the headset asks:

    ffmpeg -i movie.mp4 -vf scale=2560:1440 -c:v libx264 -bf 0 -g 30 -b:v 20M video.h264
"""
import argparse
import math
import os
import random
import select
import socket
import struct
import sys
import threading
import time
from collections import OrderedDict

# ---- protocol (protocol/stream_proto.h) ----

MAGIC, VERSION = 0x31525641, 2
PORT_HEADSET, PORT_SERVICE = 9777, 9778
CHUNK, MAX_CHUNKS, SOUND_FRAMES = 1360, 1536, 240
HELLO, SESSION, VIDEO, SOUND, RUMBLE, CLOCK = range(1, 7)
JOIN, STATE, LOST, KEY, ASK_CLOCK, STATS, BYE, ANNOUNCE = range(32, 40)
HUB, DEVICE, VIEW, PACE, MARK = 40, 43, 44, 45, 47

HEADER = struct.Struct("<IBBHI")
BODY = {
    HELLO: struct.Struct("<16s"),
    SESSION: struct.Struct("<4B4H"),
    SOUND: struct.Struct("<IQ960s"),
    RUMBLE: struct.Struct("<2B"),
    CLOCK: struct.Struct("<2Q"),
    JOIN: struct.Struct("<Q32s8H2B2x"),
    STATE: struct.Struct("<IQif" + "13fI" * 3 + "2I8f"),
    LOST: struct.Struct("<IH64H"),
    KEY: struct.Struct("<I"),
    STATS: struct.Struct("<6I"),
    BYE: struct.Struct("<"),
    DEVICE: struct.Struct("<4B2H"),
    HUB: struct.Struct("<Q2IB3x"),
    VIEW: struct.Struct("<4f"),
    PACE: struct.Struct("<i"),
    MARK: struct.Struct("<I4B" + "6B3HI" * 60),
}
BODY[ASK_CLOCK], BODY[ANNOUNCE] = BODY[CLOCK], BODY[JOIN]
CHUNK_HEAD = struct.Struct("<IHHIQ")        # avr_video, without the header
FRAME = struct.Struct("<I4B2H2Qi3f4f8f2HI")  # avr_frame
# What a game does with --loading, over and over: loads in the dark, plays, loads again, plays and stops on a picture.
LOADING = ((14, "black"), (23, "plays"), (7, "black"), (4, "plays"), (5, "stopped"), (4, "plays"))
BUTTONS = ("A", "B", "X", "Y", "L3", "R3", "MENU", "L2", "R2", "OPTIONS", "CREATE")


def pack(kind, session, *values):
    body = BODY[kind]
    return HEADER.pack(MAGIC, VERSION, kind, HEADER.size + body.size, session) + body.pack(*values)


def unpack(data):
    """(kind, session, body) or None. The body of a video packet comes as bytes, the rest already open."""
    if len(data) < HEADER.size:
        return None
    magic, version, kind, size, session = HEADER.unpack_from(data)
    if magic != MAGIC or version != VERSION or size != len(data):
        return None
    if kind == VIDEO:
        return (kind, session, data[HEADER.size:]) if size > HEADER.size + CHUNK_HEAD.size else None
    if kind not in BODY or size != HEADER.size + BODY[kind].size:
        return None
    return kind, session, BODY[kind].unpack_from(data, HEADER.size)


def open_socket(port=0, wait=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
    s.settimeout(wait)
    s.bind(("", port))
    return s


def send_to(s, data, address):
    try:
        s.sendto(data, address)
    except OSError:
        pass  # no route or a closed port on the other side: UDP guarantees nothing anyway


def receive_from(s):
    try:
        return s.recvfrom(2048)
    except OSError:  # timeout, or Windows saying an earlier send found nobody
        return b"", None


# ---- video file ----

def split_nals(data):
    """Where each NAL starts (with its start code) and where its content starts."""
    out, at = [], data.find(b"\0\0\1")
    while at >= 0:
        out.append((at - 1 if at and data[at - 1] == 0 else at, at + 3))
        at = data.find(b"\0\0\1", at + 3)
    return out


def split_frames(data, hevc):
    """[(whole, bytes)], one per picture. A whole picture always carries the parameters with it."""
    nals = split_nals(data)
    frames, start, has_slice, key, own = [], None, False, False, set()
    parameters = OrderedDict()

    def close(end):
        body = data[start:end]
        if key:
            body = b"".join(v for k, v in parameters.items() if k not in own) + body
        frames.append((key, body))

    for i, (begin, payload) in enumerate(nals):
        end = nals[i + 1][0] if i + 1 < len(nals) else len(data)
        if payload + 2 >= end:
            continue
        if hevc:
            kind = data[payload] >> 1 & 63
            is_slice, is_key, is_set = kind < 32, 16 <= kind <= 21, 32 <= kind <= 34
            first = is_slice and data[payload + 2] & 0x80
            opens = is_set or kind in (35, 39)
        else:
            kind = data[payload] & 31
            is_slice, is_key, is_set = 1 <= kind <= 5, kind == 5, kind in (7, 8)
            first = is_slice and data[payload + 1] & 0x80
            opens = is_set or kind in (6, 9)
        if start is None:
            start = begin
        elif has_slice and (first or opens):
            close(begin)
            start, has_slice, key, own = begin, False, False, set()
        if is_set:
            parameters[kind] = data[begin:end]
            own.add(kind)
        has_slice |= is_slice
        key |= is_key
    if has_slice:
        close(len(data))
    return frames


class Bits:
    def __init__(self, nal):
        self.data, self.at = nal.replace(b"\0\0\3", b"\0\0"), 0

    def get(self, count=1):
        value = 0
        for _ in range(count):
            value = value << 1 | self.data[self.at >> 3] >> (7 - self.at % 8) & 1
            self.at += 1
        return value

    def number(self):  # Exp-Golomb
        zeros = 0
        while not self.get():
            zeros += 1
        return (1 << zeros) - 1 + self.get(zeros)


def video_size(data, hevc):
    """Width and height from the SPS; None if it uses something not worth reading here."""
    for _, payload in split_nals(data):
        kind = data[payload] >> 1 & 63 if hevc else data[payload] & 31
        if kind != (33 if hevc else 7):
            continue
        bits = Bits(data[payload + (2 if hevc else 1):payload + 200])
        try:
            return size_of_hevc(bits) if hevc else size_of_h264(bits)
        except IndexError:
            return None
    return None


def size_of_h264(b):
    profile = b.get(8)
    b.get(16)
    b.number()
    chroma = 1
    if profile in (100, 110, 122, 244, 44, 83, 86, 118, 128):
        chroma = b.number()
        if chroma == 3:
            b.get()
        b.number(), b.number(), b.get()
        if b.get():
            return None  # scaling tables
    b.number()
    order = b.number()
    if order == 0:
        b.number()
    elif order == 1:
        return None
    b.number(), b.get()
    width, height = (b.number() + 1) * 16, b.number() + 1
    frame_only = b.get()
    height *= 16 * (2 - frame_only)
    if not frame_only:
        b.get()
    b.get()
    return crop(b, width, height, chroma, 2 - frame_only)


def size_of_hevc(b):
    b.get(4)
    layers = b.get(3)
    b.get(1 + 96)
    if layers:
        return None
    b.number()
    chroma = b.number()
    if chroma == 3:
        b.get()
    width, height = b.number(), b.number()
    return crop(b, width, height, chroma, 1)


def crop(b, width, height, chroma, fields):
    if b.get():
        left, right, top, bottom = (b.number() for _ in range(4))
        width -= (left + right) * (2 if chroma in (1, 2) else 1)
        height -= (top + bottom) * (2 if chroma == 1 else 1) * fields
    return width, height


# ---- console ----

class Console:
    def __init__(self, options, frames, width, height, black=()):
        self.options, self.frames, self.width, self.height = options, frames, width, height
        self.black = black
        self.socket = open_socket()
        try:
            self.announces = open_socket(PORT_SERVICE)
        except OSError:
            self.announces = None  # another program already listens for the announcements
        self.running, self.session, self.peer = True, 0, None
        self.device = self.heard = self.joined = 0
        self.name, self.want_key = "", False
        self.last_state, self.state, self.stats = 0, None, None
        self.sent = OrderedDict()  # the last pictures, to send again what was lost
        self.start = time.perf_counter()
        self.clear()

    def clear(self):
        self.count = dict(pictures=0, bytes=0, poses=0, resends=0, whole=0, requests=0)
        self.pressed = self.touched = 0

    def now(self):  # as on the console, a clock that is not the headset's
        return time.perf_counter_ns() // 1000 + 5_000_000_000

    def send(self, data):
        peer = self.peer
        if peer and random.random() * 100 >= self.options.loss:
            send_to(self.socket, data, peer)

    def hello(self, address):
        send_to(self.socket, pack(HELLO, 0, self.options.title.encode()[:15]), address)

    def send_session(self):
        o = self.options
        self.send(pack(SESSION, self.session, 1, o.codec, 1, 0, self.width, self.height, o.fps, o.hz))

    def leave(self, why):
        print(f"headset disconnected: {why}", flush=True)
        self.session, self.peer, self.state = 0, None, None

    def join(self, body, address):
        device, name = body[:2]
        same = self.session and device == self.device
        if self.session and (not same or address[0] != self.peer[0]):
            return
        self.peer, self.heard, self.last_state = address, self.now(), 0
        if not same:
            self.device, self.name = device, name.split(b"\0")[0].decode("ascii", "replace")
            self.session = (self.heard ^ device) & 0xFFFFFFFF | 1
            self.joined += 1
            rates = [str(r) for r in body[2:10] if r]
            print(f"headset connected: {self.name} at {address[0]}, displays of {', '.join(rates)} Hz, "
                  f"H.265 {'yes' if body[10] else 'no'}", flush=True)
        self.want_key = True
        self.send_session()

    def receive(self, data, address):
        packet = unpack(data)
        if not packet:
            return
        kind, session, body = packet
        if kind == JOIN:
            self.join(body, address)
            return
        if not self.session or session != self.session or address[0] != self.peer[0]:
            return
        self.heard, self.peer = self.now(), address
        if kind == STATE and body[0] > self.last_state:
            self.last_state, self.state = body[0], body
            self.count["poses"] += 1
            self.pressed |= body[46]
            self.touched |= body[47]
            for hand in (0, 1):
                self.pressed |= (body[52 + hand] > 0.6) << 7 + hand
        elif kind == LOST:
            packets = self.sent.get(body[0], ())
            for index in body[2:2 + min(body[1], 64)]:
                if index < len(packets):
                    self.count["resends"] += 1
                    self.send(packets[index])
        elif kind == KEY:
            self.want_key = True
            self.count["requests"] += 1
        elif kind == ASK_CLOCK:
            self.send(pack(CLOCK, self.session, body[0], self.now()))
        elif kind == STATS:
            self.stats = body
        elif kind == BYE:
            self.leave("the app closed")

    def receive_loop(self):
        hello = session = 0
        sockets = [s for s in (self.socket, self.announces) if s]
        while self.running:
            for s in select.select(sockets, (), (), 0.02)[0]:
                data, address = receive_from(s)
                if s is self.socket:
                    self.receive(data, address)
                else:
                    packet = unpack(data)
                    if packet and packet[0] == ANNOUNCE and not self.session:
                        self.hello((address[0], PORT_HEADSET))
            now = self.now()
            if self.session and now - self.heard > 2_000_000:
                self.leave("no answer")
            if self.session and now - session > 1_000_000:
                session = now
                self.send_session()
            if not self.session and now - hello > 500_000:
                hello = now
                if self.options.host:
                    self.hello((self.options.host, PORT_HEADSET))
                self.hello(("255.255.255.255", PORT_HEADSET))

    def sound_loop(self):
        sequence = sample = 0
        due = time.perf_counter()
        while self.running:
            due += SOUND_FRAMES / 48000
            time.sleep(max(0.0, due - time.perf_counter()))
            if not self.session or self.black:  # no tone from a game that loads
                continue
            tone = [int(8000 * math.sin((sample + i) * 440 * math.tau / 48000))
                    for i in range(SOUND_FRAMES)]
            sample = (sample + SOUND_FRAMES) % 48000
            sequence += 1
            samples = struct.pack(f"<{SOUND_FRAMES * 2}h", *(v for v in tone for _ in (0, 1)))
            self.send(pack(SOUND, self.session, sequence, self.now(), samples))
            state = self.state
            if sequence % 10 == 0 and state and max(state[52:54]) > 0.05:
                strength = (int(255 * min(max(v, 0.0), 1.0)) for v in state[52:54])
                self.send(pack(RUMBLE, self.session, *strength))

    def send_frame(self, number, key, data):
        """The same split as net_video, in ps5/libraries/stream_net.c."""
        now, state, o = self.now(), self.state, self.options
        pose = state[4:11] if state else (0, 1.6, 0, 0, 0, 0, 1)  # where the head was
        whole = FRAME.pack(number, key, o.picture == "flat", o.codec, 0, self.width, self.height,
                           state[1] if state else 0, now, 0, *pose,
                           1.2, 1.0, 1.1, 1.1, 1.0, 1.2, 1.1, 1.1, 0, 0, number) + data
        count = (len(whole) + CHUNK - 1) // CHUNK
        if count > MAX_CHUNKS:
            print(f"a picture of {len(data)} bytes does not fit in the protocol: use a lower bitrate")
            return
        packets = []
        for i in range(count):
            chunk = whole[i * CHUNK:(i + 1) * CHUNK]
            size = HEADER.size + CHUNK_HEAD.size + len(chunk)
            packets.append(HEADER.pack(MAGIC, VERSION, VIDEO, size, self.session)
                           + CHUNK_HEAD.pack(number, i, count, len(whole), self.now()) + chunk)
        self.sent[number] = packets
        while len(self.sent) > 64:
            self.sent.popitem(last=False)
        for i, packet in enumerate(packets):
            self.send(packet)
            if i % 12 == 11 and i + 1 < count:
                time.sleep(0.0002)  # in short bursts, as on the PS5
        self.count["pictures"] += 1
        self.count["whole"] += key
        self.count["bytes"] += len(whole)

    def video_loop(self):
        number = at = 0
        due = shown = time.perf_counter()
        limit = self.options.seconds
        frames, joined, begun = self.frames, 0, 0
        while not limit or time.perf_counter() - self.start < limit:
            due = max(due + 1 / self.options.fps, time.perf_counter() - 0.1)
            time.sleep(max(0.0, due - time.perf_counter()))
            if time.perf_counter() - shown >= 1:
                shown += 1
                self.report()
            if not self.session:
                continue
            if self.black:
                if joined != self.joined:
                    joined, begun = self.joined, time.perf_counter()
                does = self.does(time.perf_counter() - begun)
                if does == "stopped":
                    continue
                if (does == "black") != (frames is self.black):
                    frames, at, self.want_key = self.black if does == "black" else self.frames, 0, True
            if self.want_key:
                self.want_key = False
                while not frames[at][0]:
                    at = (at + 1) % len(frames)
            number += 1
            self.send_frame(number, *frames[at])
            at = (at + 1) % len(frames)

    @staticmethod
    def does(seconds):
        seconds %= sum(long for long, _ in LOADING)
        for long, what in LOADING:
            if seconds < long:
                return what
            seconds -= long

    def report(self):
        c, s = self.count, self.state
        pressed, touched = self.pressed, self.touched
        self.clear()
        if not self.session:
            print("looking for the headset...", flush=True)
            return
        line = (f"{time.perf_counter() - self.start:.0f} s: {c['pictures']} pictures "
                f"({c['whole']} whole, {c['requests']} requests), {c['bytes'] * 8 / 1e6:.1f} Mbit/s, "
                f"{c['resends']} resends, {c['poses']} poses")
        if self.stats:
            frames, lost, lost_packets, packets, latency, decode = self.stats
            line += (f" | headset in 0.5 s: {frames} pictures, {lost} lost, {lost_packets} of "
                     f"{packets} packets lost, delay {latency / 1000:.0f} ms, "
                     f"decodes in {decode / 1000:.1f} ms")
        print(line, flush=True)
        if s:
            print(f"   head {place(s, 4)} | left {place(s, 18)} | right {place(s, 32)}")
            print(f"   buttons {names(pressed)} | touch {names(touched)} | sticks "
                  f"{s[48]:+.2f} {s[49]:+.2f} / {s[50]:+.2f} {s[51]:+.2f} | triggers {s[52]:.2f} "
                  f"{s[53]:.2f} | grips {s[54]:.2f} {s[55]:.2f} | eyes {s[3] * 1000:.1f} mm | "
                  f"display {s[2] / 1000:.0f} ms", flush=True)

    def run(self):
        threads = [threading.Thread(target=t, daemon=True) for t in (self.receive_loop, self.sound_loop)]
        for t in threads:
            t.start()
        try:
            self.video_loop()
        except KeyboardInterrupt:
            pass
        self.running = False
        for t in threads:
            t.join(1)
        if self.session:
            send_to(self.socket, pack(BYE, self.session), self.peer)
        return 0 if self.joined else 1


def place(s, at):
    x, y, z, i, j, k, w = s[at:at + 7]
    yaw = math.degrees(math.atan2(2 * (w * j + i * k), 1 - 2 * (i * i + j * j)))
    pitch = math.degrees(math.asin(max(-1.0, min(1.0, 2 * (w * i - j * k)))))
    kind = ("lost", "estimated", "lost", "ok")[s[at + 13] & 3]
    return f"{x:+.2f} {y:+.2f} {z:+.2f} m, yaw {yaw:+.0f} pitch {pitch:+.0f} ({kind})"


def names(bits):
    return " ".join(n for i, n in enumerate(BUTTONS) if bits >> i & 1) or "-"


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("video", help=".h264 or .h265 file (Annex B)")
    p.add_argument("--host", help="address of the headset, if broadcast does not reach it (127.0.0.1 works)")
    p.add_argument("--fps", type=int, default=60, help="pictures a second")
    p.add_argument("--hz", type=int, default=0, help="display rate asked for; 0 = the headset chooses")
    p.add_argument("--picture", choices=("eyes", "flat"), default="eyes", help="eyes side by side or cinema")
    p.add_argument("--size", help="if the file does not say: 2560x1440")
    p.add_argument("--title", default="FAKE00000", help="game title id sent to the headset")
    p.add_argument("--loading", metavar="BLACK", help="a black video of the same size: plays a game that loads in the dark")
    p.add_argument("--loss", type=float, default=0, help="%% of packets thrown away on purpose")
    p.add_argument("--seconds", type=float, default=0, help="stops by itself; 0 = until Ctrl+C")
    options = p.parse_args()
    hevc = os.path.splitext(options.video)[1].lower() in (".h265", ".hevc", ".265")
    options.codec = 2 if hevc else 1
    with open(options.video, "rb") as f:
        data = f.read()
    frames = split_frames(data, hevc)
    keys = sum(key for key, _ in frames)
    size = video_size(data, hevc)
    if options.size:
        size = tuple(map(int, options.size.lower().split("x")))
    if not keys:
        sys.exit("no whole picture in the file: is it really H.264/H.265 in Annex B?")
    if not size:
        sys.exit("could not read the size from the file: pass --size 2560x1440")
    print(f"video: {len(frames)} pictures, {keys} whole, {size[0]}x{size[1]}", flush=True)
    if len(frames) > keys * options.fps:
        print("  few whole pictures: each request from the headset jumps far ahead (use -g 30)")
    black = ()
    if options.loading:
        with open(options.loading, "rb") as f:
            black = split_frames(f.read(), hevc)
    return Console(options, frames, *size, black).run()


if __name__ == "__main__":
    sys.exit(main())
