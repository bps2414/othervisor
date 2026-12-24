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


def request(path, limit):
    """The status line and body of a GET, or None if it did not come within the limit."""
    try:
        with socket.create_connection(("127.0.0.1", WEB), timeout=limit) as client:
            client.sendall(f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n".encode())
            answer = b""
            while part := client.recv(65536):
                answer += part
            return answer
    except OSError:
        return None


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
    (folder / "update/Othervisor.apk").write_bytes(b"A" * (32 << 20))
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
