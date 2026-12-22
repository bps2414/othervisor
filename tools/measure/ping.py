#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Round trip to one or more devices every 10 ms with raw system pings, to see what the network does to
the rhythm. Windows only.

    python tools/measure/ping.py --host PS5 --host HEADSET --seconds 30
"""

import argparse
import ctypes
import socket
import struct
import sys
import threading
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", action="append", required=True, help="address to ping, may be repeated")
    parser.add_argument("--seconds", type=float, default=30, help="how long to measure")
    parser.add_argument("--fast", action="store_true", help="three senders per address, 5 ms apart")
    args = parser.parse_args()
    if sys.platform != "win32":
        raise SystemExit("this tool uses the Windows ping functions")
    icmp = ctypes.WinDLL("iphlpapi")
    icmp.IcmpCreateFile.restype = ctypes.c_void_p
    icmp.IcmpSendEcho.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_ushort,
                                  ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]
    gap = 0.005 if args.fast else 0.012
    results = {}

    def run(address, offset):
        handle = icmp.IcmpCreateFile()
        target = struct.unpack("<I", socket.inet_aton(address))[0]
        reply = ctypes.create_string_buffer(256)
        begin = time.perf_counter() + offset
        time.sleep(offset)
        while time.perf_counter() - begin < args.seconds:
            start = time.perf_counter()
            ok = icmp.IcmpSendEcho(handle, target, b"x" * 16, 16, None, reply, 256, 400)
            took = (time.perf_counter() - start) * 1000
            results.setdefault(address, []).append((start, took if ok else 400))
            time.sleep(max(0, gap - took / 1000))

    threads = [threading.Thread(target=run, args=(address, k * 0.001))
               for address in args.host for k in range(3 if args.fast else 1)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    for address, rows in results.items():
        rows.sort()
        times = sorted(took for _, took in rows)
        print(f"{address}: {len(rows)} pings, median {times[len(times) // 2]:.1f}, "
              f"p99 {times[int(len(times) * .99)]:.1f}, worst {times[-1]:.1f} ms")
        high, last = [], -1
        for start, took in rows:
            if took > 8 and start + took / 1000 - last > 0.1:
                high.append((start - rows[0][0], took))
                last = start + took / 1000
        print("   above 8 ms at (s):", " ".join(f"{at:.2f}({took:.0f})" for at, took in high[:40]))


if __name__ == "__main__":
    main()
