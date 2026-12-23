#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plays the headset, to test the PS5 without a Quest.

    uv run --no-project python tools/simulators/fake_headset.py [--host 192.168.0.10] [--output video] [--seconds 30]

It announces itself on the network (and to the PS5 given by --host, for a network that blocks broadcast),
joins the session, records the video to video.h264 or video.h265 and sends a moving head and hands,
sticks, triggers and one button at a time, with a short menu press (Options) and a long one (Create).
Every second it shows rate, losses and delay.
"""
import argparse
import math
import os
import random
import sys
import threading
import time

sys.dont_write_bytecode = True
import fake_ps5 as proto  # noqa: E402  (same folder: the protocol lives there)

ALIVE, FRAME_LIMIT, ASK_AGAIN, QUIET, KEY_AGAIN = 3_000_000, 40_000, 10_000, 4_000, 100_000
AHEAD_LIMIT = 120


def local_us():
    return time.perf_counter_ns() // 1000


class Pending:
    def __init__(self, count, size, now):
        self.count, self.size, self.first, self.last, self.asked = count, size, now, now, 0
        self.parts, self.requested = {}, set()

    def complete(self):
        return self.count and len(self.parts) == self.count

    def data(self):
        return b"".join(self.parts[i] for i in range(self.count))


class Frames:
    """Puts the pictures back together and asks for what is missing, by the rules of quest/src/client.cpp."""

    def __init__(self, send, deliver):
        self.send, self.deliver = send, deliver
        self.pending, self.expected, self.last_seen = {}, 0, 0
        self.waiting_key, self.key_asked = True, local_us()
        self.packets = self.lost_packets = self.lost_frames = 0

    def lose_sync(self, now):
        self.waiting_key, self.key_asked = True, now
        self.send(proto.KEY, self.last_seen)

    def receive(self, body, now):
        self.packets += 1
        number, index, count, size, _ = proto.CHUNK_HEAD.unpack_from(body)
        chunk = body[proto.CHUNK_HEAD.size:]
        if not 0 < count <= proto.MAX_CHUNKS or index >= count or size <= proto.FRAME.size:
            return
        if (size + proto.CHUNK - 1) // proto.CHUNK != count or \
                len(chunk) != min(proto.CHUNK, size - index * proto.CHUNK):
            return
        if number < self.expected:
            return
        if self.last_seen and number - self.last_seen > AHEAD_LIMIT:
            self.pending.clear()
            self.lose_sync(now)
        self.last_seen = max(self.last_seen, number)
        frame = self.pending.get(number)
        if not frame or not frame.count:
            first = frame.first if frame else now
            frame = self.pending[number] = Pending(count, size, now)
            frame.first = first
        if (frame.count, frame.size) != (count, size) or index in frame.parts:
            return
        frame.parts[index], frame.last = chunk, now
        if frame.complete():
            self.check(now)

    def ask(self, number, frame, now):
        if now - frame.asked < ASK_AGAIN:
            return
        if not frame.count:
            missing = list(range(64))  # no packet arrived: asks for the start blindly
        else:
            whole = now - frame.last > QUIET or number != self.last_seen
            end = frame.count if whole else max(frame.parts) + 1
            missing = [i for i in range(end) if i not in frame.parts][:64]
            self.lost_packets += len(set(missing) - frame.requested)
            frame.requested.update(missing)
        if missing:
            frame.asked = now
            self.send(proto.LOST, number, len(missing), *(missing + [0] * (64 - len(missing))))

    def finish(self, number):
        data = self.pending[number].data()
        self.expected = number + 1
        self.pending = {n: f for n, f in self.pending.items() if n > number}
        self.deliver(data)

    def check(self, now):
        while True:
            if self.waiting_key:
                keys = [n for n, f in self.pending.items() if f.complete() and f.parts[0][4]]
                if keys:
                    self.waiting_key = False
                    self.finish(max(keys))
                    continue
                for n, frame in list(self.pending.items()):
                    if frame.complete() or now - frame.first > 4 * FRAME_LIMIT:
                        del self.pending[n]
                    elif frame.count:
                        self.ask(n, frame, now)
                if now - self.key_asked > KEY_AGAIN:
                    self.lose_sync(now)
                return
            if not self.pending:
                return
            frame = self.pending.get(self.expected)
            if not frame:
                frame = self.pending[self.expected] = Pending(0, 0, now)
                self.ask(self.expected, frame, now)
                return
            if frame.complete():
                self.finish(self.expected)
                continue
            if now - frame.first > FRAME_LIMIT:
                self.lost_frames += 1
                del self.pending[self.expected]
                self.lose_sync(now)
                continue
            for n, other in self.pending.items():
                if not other.complete():
                    self.ask(n, other, now)
            return


# ---- movement ----

def pose(t, x, y, z, radius, speed, tilt, swing):
    """A circle around (x, y, z), turning from side to side with a fixed tilt."""
    a, turn = t * speed, swing * math.sin(t * speed)
    cy, sy, cp, sp = math.cos(turn / 2), math.sin(turn / 2), math.cos(tilt / 2), math.sin(tilt / 2)
    return (x + radius * math.sin(a), y + radius * math.cos(a), z,
            cy * sp, sy * cp, -sy * sp, cy * cp,  # turns around the room's vertical axis, then tilts
            radius * speed * math.cos(a), -radius * speed * math.sin(a), 0,
            0, swing * speed * math.cos(a), 0, 3)


def buttons(t):
    """A 6.4 s round: six buttons for 0.4 s each, a short menu press (0.2 s) and a long one (1 s)."""
    t %= 6.4
    if t < 3.6:
        return 1 << int(t / 0.6) if t % 0.6 < 0.4 else 0
    return 1 << 6 if t < 3.8 or 4.6 <= t < 5.6 else 0


def press(text):
    """"12:options:1.5" = Options held from second 12 for 1.5 s (0.2 when not said)."""
    start, name, *held = text.split(":")
    return float(start), 1 << proto.BUTTONS.index(name.upper()), float(held[0]) if held else 0.2


def aim(text):
    """"12:-10:5" = from second 12 on the right hand points 10 degrees to the left and 5 up."""
    return tuple(map(float, text.split(":")))


def pointing(right, up):
    turn, tilt = math.radians(-right) / 2, math.radians(up) / 2
    cy, sy, cp, sp = math.cos(turn), math.sin(turn), math.cos(tilt), math.sin(tilt)
    return (0.25, 1.1, -0.4, cy * sp, sy * cp, -sy * sp, cy * cp, 0, 0, 0, 0, 0, 0, 3)


# ---- headset ----

class Headset:
    def __init__(self, options):
        self.options = options
        self.socket = proto.open_socket(proto.PORT_HEADSET, 0.002)
        self.running, self.session, self.peer = True, 0, None
        self.heard = self.sequence = self.connections = self.total = self.sound_last = 0
        self.samples, self.offset, self.trip = [], None, 0
        self.frames = Frames(self.send, self.deliver)
        self.file, self.rumble, self.last_stats = None, (0, 0), (0, 0, 0, 0)
        self.start = time.perf_counter()
        self.game_port = None
        self.waits, self.waited = [], []
        self.clear()
        if options.view and options.host:
            proto.send_to(self.socket, proto.pack(proto.VIEW, 0, *options.view), (options.host, proto.PORT_SERVICE))

    def clear(self):
        self.count = dict(pictures=0, whole=0, bytes=0, sound=0, gaps=0)
        self.latencies = []

    def send(self, kind, *values):
        if self.session:
            proto.send_to(self.socket, proto.pack(kind, self.session, *values), self.peer)

    def identity(self, kind, address):
        o, rates = self.options, (72, 80, 90, 120, 0, 0, 0, 0)
        proto.send_to(self.socket, proto.pack(kind, 0, o.device, o.name.encode()[:31], *rates, 1, o.depth), address)

    def leave(self, why):
        print(f"PS5 disconnected: {why}", flush=True)
        self.session, self.peer, self.offset, self.samples = 0, None, None, []

    def on_session(self, session, body, address, now):
        state, codec, sound, source, width, height, fps, hz = body
        if self.options.screen and session and source == 0:  # as the app: a goodbye, and no more answers
            self.game_port = address[1]
            proto.send_to(self.socket, proto.pack(proto.BYE, session), address)
            if self.session == session:
                self.leave("it was the game, and the PS5 screen was asked for")
            return
        if state != 1 or not session:
            if not self.session:
                print("the PS5 answered that this headset still has to be allowed on the web page", flush=True)
            return
        self.heard, self.peer = now, address
        if session == self.session:
            return
        self.session, self.samples, self.offset, self.sound_last = session, [], None, 0
        self.frames, self.last_stats = Frames(self.send, self.deliver), (self.total, 0, 0, 0)
        self.connections += 1
        if self.file:  # each session has its own size and codec
            self.file.close()
            self.file = None
        print(f"PS5 connected at {address[0]}: {'H.265' if codec == 2 else 'H.264'} {width}x{height} "
              f"at {fps} fps, sound {'yes' if sound else 'no'}, display {hz or 'free'}", flush=True)

    def deliver(self, data):
        info = proto.FRAME.unpack_from(data)
        if not self.file:
            name = self.options.output + (f"{self.connections}" if self.connections > 1 else "") + (".h265" if info[3] >= 2 else ".h264")
            self.file = open(name, "wb")
            print(f"recording to {name}", flush=True)
        self.file.write(data[proto.FRAME.size:])
        self.total += 1
        self.count["pictures"] += 1
        self.count["whole"] += info[1]
        self.count["bytes"] += len(data)
        if self.offset is not None:
            now = local_us() + self.offset
            self.latencies.append(now - info[8])
            if self.options.hz:
                self.waits.append(-now % (1e6 / self.options.hz))

    def receive(self, data, address, now):
        packet = proto.unpack(data)
        if not packet:
            return
        kind, session, body = packet
        if address[1] == self.game_port:
            return
        from_peer = self.session and address[0] == self.peer[0]
        if kind == proto.HELLO:
            if not self.session or from_peer:
                self.identity(proto.JOIN, address)
        elif kind == proto.SESSION:
            if not self.session or from_peer:
                self.on_session(session, body, address, now)
        elif from_peer and session == self.session:
            self.heard = now
            if kind == proto.VIDEO:
                self.frames.receive(body, now)
            elif kind == proto.SOUND:
                self.count["sound"] += 1
                self.count["gaps"] += bool(self.sound_last) and body[0] != self.sound_last + 1
                self.sound_last = body[0]
            elif kind == proto.RUMBLE:
                self.rumble = body
            elif kind == proto.CLOCK and body[0] <= now <= body[0] + 1_000_000:
                trip = now - body[0]
                self.samples = (self.samples + [(trip, body[1] - body[0] - trip // 2)])[-16:]
                self.trip, self.offset = min(self.samples)
            elif kind == proto.BYE:
                self.leave("the game closed VR")

    def receive_loop(self):
        announced = clocked = reported = asked = 0
        while self.running:
            if self.options.screen and self.options.host and local_us() - asked > 300_000:
                asked = local_us()
                proto.send_to(self.socket, proto.pack(proto.HUB, 0, self.options.device, asked // 1000 & 0x7FFFFFFF,
                                                      0, 1), (self.options.host, proto.PORT_SERVICE))
            data, address = proto.receive_from(self.socket)
            now = local_us()
            if data and random.random() * 100 >= self.options.loss:
                self.receive(data, address, now)
            if self.session and now - self.heard > ALIVE:
                self.leave("no answer")
            if self.session:
                self.frames.check(now)
            if now - announced > (10_000_000 if self.session else 2_000_000):
                announced = now
                for host in filter(None, (self.options.host, "255.255.255.255")):
                    self.identity(proto.ANNOUNCE, (host, proto.PORT_SERVICE))
            if self.session and now - clocked > (50_000 if len(self.samples) < 8 else 500_000):
                clocked = now
                self.send(proto.ASK_CLOCK, now, 0)
            if self.session and now - reported > 500_000:
                reported = now
                self.send_stats()
                self.send(proto.DEVICE, self.options.battery, 0, 0, self.options.tv, self.options.hz or 90, 0)
                if self.options.view:
                    self.send(proto.VIEW, *self.options.view)
                if self.options.hz:
                    self.send_pace()

    def send_pace(self):
        """How long the pictures would wait for a display at --hz, as Decoder::next in the app works it out."""
        waits, self.waits = sorted(self.waits), []
        if len(waits) < 10:
            return
        refresh = 1e6 / self.options.hz
        wait = waits[len(waits) // 2]
        self.waited.append(wait)
        self.send(proto.PACE, int(wait - refresh * (1.25 if wait > refresh * 0.7 else 0.25)))

    def send_stats(self):
        f, last = self.frames, self.last_stats
        self.last_stats = (self.total, f.lost_frames, f.lost_packets, f.packets)
        latency = max(0, int(self.latencies[-1])) if self.latencies else 0
        self.send(proto.STATS, *(a - b for a, b in zip(self.last_stats, last)), latency, 0)

    def send_state(self):
        if not self.session or self.offset is None:
            return
        time_ps5 = local_us() + self.offset + 20_000  # as on the Quest: the pose of the next picture
        t = time_ps5 / 1e6
        still = self.options.still
        # A tap of A (cross) every 3 s gets past the title screen; once there is video it presses nothing else.
        pressed = (1 if t % 3 < 0.2 and not self.total else 0) if still else buttons(t)
        passed = time.perf_counter() - self.start
        for start, button, held in self.options.press:
            pressed |= button if start <= passed < start + held else 0
        where = (0, 0)
        for start, *angles in self.options.aim:
            where = angles if start <= passed else where
        moving = not still or (self.options.head_turns and passed >= self.options.head_turns)
        triggers = [float(pressed >> 7 + hand & 1) for hand in (0, 1)] if still else [0.5 - 0.5 * math.cos(t * 2 + hand) for hand in (0, 1)]
        grips = [0.0, 0.0] if still else [0.5 - 0.5 * math.sin(t * 2 + hand) for hand in (0, 1)]
        touched = pressed & 63 | sum((triggers[h] > 0.05) << 7 + h for h in (0, 1))
        self.sequence += 1
        self.send(proto.STATE, self.sequence, time_ps5, 0, 0.064,
                  *(pose(0, 0, 1.6, 0, 0, 0, 0, 0) if not moving else pose(t, 0, 1.6, 0, 0.1, 1.5, -0.2, 0.6)),
                  *(pose(0, -0.25, 1.1, -0.4, 0, 0, 0, 0) if still else pose(t, -0.25, 1.1, -0.4, 0.15, 2.5, 0.5, 0.8)),
                  *(pointing(*where) if still else pose(t, 0.25, 1.1, -0.4, 0.15, -2.5, 0.5, 0.8)),
                  pressed, touched, *([0.0] * 4 if still else (math.cos(t * 3), math.sin(t * 3), math.sin(t * 3), math.cos(t * 3))),
                  *triggers, *grips)

    def mark(self, second):
        """What the panel sends when the person marks a moment: the PS5 keeps the picture and lists the layers."""
        number = local_us() // 1000 & 0xFFFFFFFF
        for _ in range(3):
            self.send(proto.MARK, number, 0, self.options.battery, 0, 0, *([0] * 10 * 60))
        print(f"marked at {second:.0f} s", flush=True)

    def report(self):
        c, late, f = self.count, sorted(self.latencies), self.frames
        self.clear()
        if not self.session:
            print("looking for the PS5...", flush=True)
            return
        delay = "no delay measured"
        if late:
            delay = f"delay {sum(late) / len(late) / 1000:.1f} ms (worst {late[-1] / 1000:.1f})"
        print(f"{time.perf_counter() - self.start:.0f} s: {c['pictures']} pictures ({c['whole']} whole), "
              f"{c['bytes'] * 8 / 1e6:.1f} Mbit/s, {delay}, round trip {self.trip / 1000:.1f} ms | "
              f"in the session: {f.lost_frames} pictures and {f.lost_packets} of {f.packets} packets lost | "
              f"sound {c['sound']} packets, {c['gaps']} gaps | rumble {self.rumble[0]} {self.rumble[1]}",
              flush=True)

    def run(self):
        thread = threading.Thread(target=self.receive_loop, daemon=True)
        thread.start()
        due = shown = time.perf_counter()
        limit = self.options.seconds
        try:
            while not limit or time.perf_counter() - self.start < limit:
                due = max(due + 1 / 72, time.perf_counter() - 0.1)
                time.sleep(max(0.0, due - time.perf_counter()))
                self.send_state()
                if self.options.mark and time.perf_counter() - self.start >= self.options.mark[0]:
                    self.mark(self.options.mark.pop(0))
                if time.perf_counter() - shown >= 1:
                    shown += 1
                    self.report()
        except KeyboardInterrupt:
            pass
        self.running = False
        thread.join(1)
        self.send(proto.BYE)
        if self.file:
            self.file.close()
        if self.waited:
            print("wait for the display, ms, every half second:", *(f"{w / 1000:.1f}" for w in self.waited))
        print(f"end: {self.total} pictures recorded")
        return 0 if self.total else 1


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", help="address of the PS5, if broadcast does not reach it (127.0.0.1 works)")
    p.add_argument("--output", default="video", help="file name, without the extension")
    p.add_argument("--name", default="Fake headset", help="name shown to the PS5")
    p.add_argument("--device", type=lambda v: int(v, 16), default=0xFA150, help="identification, in hexadecimal")
    p.add_argument("--loss", type=float, default=0, help="%% of received packets thrown away on purpose")
    p.add_argument("--still", action="store_true",
                   help="head and hands still; presses A only until the video arrives (title screen)")
    p.add_argument("--head-turns", type=float, default=0, metavar="S",
                   help="with --still, the head turns from this second on")
    p.add_argument("--press", type=press, action="append", default=[], metavar="S:BUTTON[:HELD]",
                   help=f"holds a button at that second, may be repeated: {', '.join(proto.BUTTONS)}")
    p.add_argument("--aim", type=aim, action="append", default=[], metavar="S:RIGHT:UP",
                   help="with --still, where the right hand points from that second on, in degrees")
    p.add_argument("--tv", type=int, default=0, help="TV: 0 as in config.ini, 1 clean, 2 corners, 3 bar")
    p.add_argument("--screen", action="store_true", help="asks for the PS5 screen even with a game in VR (needs --host)")
    p.add_argument("--view", type=float, nargs=4, metavar=("OUTER", "NOSE", "UP", "DOWN"),
                   help="tangents of what this headset shows of each eye: the PS5 leaves the rest out")
    p.add_argument("--depth", type=int, default=8, choices=(8, 10), help="bits a colour it says it decodes")
    p.add_argument("--hz", type=int, default=0, help="display to keep the pictures in step with; 0 = none")
    p.add_argument("--mark", type=float, action="append", default=[], metavar="S",
                   help="marks the moment at that second, may be repeated, in order")
    p.add_argument("--battery", type=int, default=78, help="battery reported, in percent")
    p.add_argument("--seconds", type=float, default=0, help="stops by itself; 0 = until Ctrl+C")
    return Headset(p.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
