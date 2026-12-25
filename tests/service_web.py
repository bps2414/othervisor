#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The web page of the service while a client takes its time: the headsets that announce themselves are
still heard, and the client has an end.

    python3 tests/service_web.py SERVICE FOLDER     (built with ps5/service/build.py --host; see run.py)
"""

import json
import os
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

WEB, RADIO = 9780, 9778
ANSWER_MS = 4000
failures = 0


def check(name, good, detail=""):
    global failures
    if not good:
        failures += 1
        print(f"  FAILED: {name} {detail}")


def raw_request(payload, limit=2.0):
    """Sends raw bytes over TCP and returns the raw response, or None on socket error."""
    try:
        with socket.create_connection(("127.0.0.1", WEB), timeout=limit) as client:
            client.sendall(payload)
            answer = b""
            while part := client.recv(65536):
                answer += part
            return answer
    except OSError:
        return None


def status_of(answer):
    if not answer or not answer.startswith(b"HTTP/1.1 "):
        return 0
    try:
        return int(answer.split(b" ", 2)[1])
    except (IndexError, ValueError):
        return 0


def request(path, limit):
    """The status line and body of a GET, or None if it did not come within the limit."""
    return raw_request(f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n".encode(), limit)


def find(limit=1.0):
    """What the service tells a computer that looks for it: (identity, port of the page, version)."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as radio:
        radio.settimeout(limit)
        radio.sendto(struct.pack("<IBBHI", 0x31525641, 2, 48, 12, 0), ("127.0.0.1", RADIO))
        try:
            data = radio.recv(200)
        except OSError:
            return None
    if len(data) != 54 or data[5] != 8:
        return None
    identity, web, version = struct.unpack_from("<QH16s", data, 12)
    return identity, web, version.rstrip(b"\0").decode()


def announce(device):
    packet = struct.pack("<IBBHIQ32s8HB3x", 0x31525641, 2, 39, 72, 0, device, b"test", *[72] * 8, 1)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as radio:
        radio.sendto(packet, ("127.0.0.1", RADIO))


def heard(folder, device, limit):
    end = time.monotonic() + limit
    while time.monotonic() < end:
        try:
            if f" {device:x} " in (folder / "headsets.txt").read_text():
                return True
        except FileNotFoundError:
            pass
        time.sleep(0.02)
    return False


def slow_download(state):
    with socket.socket() as client:
        client.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
        client.connect(("127.0.0.1", WEB))
        client.sendall(b"GET /api/app HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
        while not state["stop"]:
            part = client.recv(32768)
            if not part:
                break
            state["got"] += len(part)
            time.sleep(0.5)


def main():
    service, folder = sys.argv[1], Path(sys.argv[2])
    (folder / "update").mkdir(parents=True, exist_ok=True)
    (folder / "update/app.txt").write_text("0.0.1")
    apk = folder / "update/Othervisor.apk"
    if not apk.exists() or apk.stat().st_size != (32 << 20):
        with open(apk, "wb") as f:
            f.write(b"A" * (32 << 20))
            f.flush()
            os.fsync(f.fileno())
    log = open(folder / "service.out", "wb")
    running = subprocess.Popen([service], env=os.environ | {"OTHERVISOR_ANSWER_MS": str(ANSWER_MS),
                               "ASAN_OPTIONS": "detect_leaks=0"}, stdout=log, stderr=log)
    state = {"got": 0, "stop": False}
    try:
        for _ in range(100):
            if request("/api/summary", 1):
                break
            time.sleep(0.1)
        else:
            check("the service answers", False)
            return 1
        found = find()
        check("answers a computer that looks for it", found and found[0] and found[1] == WEB and found[2], found)
        check("always with the same identity", found == find() and found
              and (folder / "identity.txt").read_text().strip() == f"{found[0]:x}")
        state_now = json.loads(request("/api/state", 3).partition(b"\r\n\r\n")[2])
        check("the state tells the same identity and the free space",
              found and state_now["identity"] == f"{found[0]:x}" and state_now["free_mb"] > 0, state_now.get("identity"))
        download = threading.Thread(target=slow_download, args=(state,), daemon=True)
        started = time.monotonic()
        download.start()
        time.sleep(1)
        check("the slow client is downloading", state["got"] > 0 and download.is_alive(), state["got"])
        for device in (0xA1, 0xA2, 0xA3):
            announce(device)
            check(f"announcement {device:x} heard while it downloads", heard(folder, device, 1.0))
            time.sleep(0.3)
        answer = request("/api/state", ANSWER_MS / 1000 + 3)
        waited = time.monotonic() - started
        check("the page is served once the slow client's time is over", bool(answer) and b"200 OK" in answer,
              f"after {waited:.1f} s")

        # One that connects and says nothing is dropped, and is heard around too.
        with socket.create_connection(("127.0.0.1", WEB)):
            time.sleep(0.2)
            announce(0xB1)
            check("announcement heard with a silent client", heard(folder, 0xB1, 1.0))

        # Abrupt TCP reset right after connecting does not hang or break accept().
        for _ in range(5):
            s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            s.connect(("127.0.0.1", WEB))
            s.close()
        check("service responds after abrupt TCP RSTs", status_of(request("/api/summary", 2)) == 200)

        # The visitor mode: the TV clean, sound for everyone, and the guide of the controllers once, for the app.
        def post(path):
            return raw_request(f"POST {path} HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: 0\r\n\r\n".encode(), 2.0)

        def lines(path):
            return request(path, 2).partition(b"\r\n\r\n")[2].decode().splitlines()

        check("visitor mode accepted", status_of(post("/api/visit")) == 200)
        config = (folder / "config.ini").read_text().split()
        check("the visitor mode is in config.ini", {"tv=1", "tv_info=0", "audio=both"} <= set(config), config)
        check("a page that looks does not take the guide", "guide=1" in lines("/api/summary") and "guide=1" in lines("/api/summary"))
        check("neither does another site", "guide=1" in lines("/api/summary?app=1") and "guide=1" in lines("/api/summary"))

        def as_app():
            asked = raw_request(b"GET /api/summary?app=1 HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\n\r\n", 2.0)
            return asked.partition(b"\r\n\r\n")[2].decode().splitlines()

        check("the app takes the guide once", "guide=1" in as_app() and "guide=0" in as_app())
        check("asked by the app itself, there is no guide to take",
              status_of(post("/api/visit?app=1")) == 200 and "guide=0" in lines("/api/summary"))
        check("the summary tells where the sound goes", "audio=both" in lines("/api/summary"))

        # Malformed and hostile HTTP requests.
        bad_http = [
            ("embedded NUL in header", b"GET / HTTP/1.1\r\nHost: 127.0.0.1\x00evil\r\n\r\n", 400),
            ("overlong path", b"GET /" + b"a" * 300 + b" HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", 414),
            ("missing HTTP version", b"GET /\r\nHost: 127.0.0.1\r\n\r\n", 400),
            ("negative content-length", b"POST /api/test HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: -5\r\n\r\n", 400),
            ("garbage content-length", b"POST /api/test HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: 4abc\r\n\r\nabcd", 400),
            ("conflicting duplicate content-length", b"POST /api/test HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: 2\r\nContent-Length: 4\r\n\r\nabcd", 400),
            ("transfer-encoding rejected", b"POST /api/test HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 400),
            ("oversized content-length", b"POST /api/config HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: 100000\r\n\r\n", 413),
            ("oversized config body", b"POST /api/config HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\nContent-Length: 20000\r\n\r\n" + b";" * 20000, 413),
            ("foreign Host header", b"GET /api/state HTTP/1.1\r\nHost: evil.example\r\n\r\n", 403),
            ("localhost evil port", b"GET /api/state HTTP/1.1\r\nHost: localhost:evil\r\n\r\n", 403),
            ("POST without X-Othervisor", b"POST /api/test HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", 403),
            ("invalid hex id", b"POST /api/allow?id=xyz HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\n\r\n", 400),
            ("zero hex id", b"POST /api/allow?id=0 HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\n\r\n", 400),
            ("path traversal profile", b"GET /api/profile?title=../../etc/passwd HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", 400),
        ]
        for label, payload, expected in bad_http:
            got_code = status_of(raw_request(payload, 2.0))
            check(label, got_code == expected, f"got {got_code}, expected {expected}")

        # Pipelined bytes after Content-Length must not leak into body handlers.
        pipelined = (b"POST /api/result HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\n"
                     b"Content-Length: 4\r\n\r\nGOODEXTRA_LEAKED")
        check("pipelined POST accepted", status_of(raw_request(pipelined, 2.0)) == 200)
        st_after = json.loads(request("/api/state", 2).partition(b"\r\n\r\n")[2])
        check("pipelined bytes did not leak into body", st_after["test"]["text"] == "GOOD",
              repr(st_after["test"]["text"]))

        # Malformed UDP packets on port 9778 must not crash or jam the service.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as radio:
            for pkt in (
                b"",
                b"AVR",
                struct.pack("<IBBHI", 0xDEADBEEF, 2, 48, 12, 0),
                struct.pack("<IBBHI", 0x31525641, 99, 48, 12, 0),
                struct.pack("<IBBHI", 0x31525641, 2, 39, 999, 0),
                struct.pack("<IBBHI4f", 0x31525641, 2, 45, 28, 0, float("nan"), float("inf"), -1.0, 9.0),
                struct.pack("<IBBHIQ32s8HB3x", 0x31525641, 2, 39, 72, 0, 0, b"zero", *[72] * 8, 1),
                struct.pack("<IBBHIQIII", 0x31525641, 2, 47, 32, 0, 0x9999, 1, 999999, 5000),
            ):
                radio.sendto(pkt, ("127.0.0.1", RADIO))
        check("service still answers find after malformed UDP", bool(find(1.5)))
        check("service still serves state after malformed UDP", status_of(request("/api/state", 2)) == 200)
    finally:
        state["stop"] = True
        try:
            with socket.create_connection(("127.0.0.1", WEB), timeout=10) as client:
                client.sendall(b"POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Othervisor: 1\r\n\r\n")
                client.recv(100)
            running.wait(timeout=10)
        except (OSError, subprocess.TimeoutExpired):
            running.kill()
    check("the service left cleanly", running.returncode == 0, running.returncode)
    if failures:
        print((folder / "service.out").read_text(errors="replace")[-3000:])
    print(f"service_web: {failures} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
