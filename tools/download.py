# SPDX-License-Identifier: GPL-3.0-or-later
"""Files the builds need from the internet: kept in build/downloads and always checked against a known hash.

A site that is busy (HTTP 429 or 5xx) or does not answer is asked again, waiting longer each time.
"""
import hashlib
import time
import urllib.error
import urllib.request
from pathlib import Path

KEPT = Path(__file__).resolve().parent.parent / "build/downloads"
WAITS = (5, 15, 30, 60)  # seconds before each new try


def get(url):
    request = urllib.request.Request(url, headers={"User-Agent": "othervisor-build"})
    for wait in (*WAITS, None):
        try:
            with urllib.request.urlopen(request, timeout=60) as answer:
                return answer.read()
        except OSError as error:  # HTTPError and URLError are among them
            code = getattr(error, "code", None)
            if wait is None or (code and code != 429 and code < 500):
                raise SystemExit(f"{url}: {error}") from None
            asked = (getattr(error, "headers", None) or {}).get("Retry-After", "")
            wait = max(wait, min(int(asked), 120)) if asked.isdigit() else wait
            print(f"  {error}; again in {wait} s", flush=True)
            time.sleep(wait)


def fetch(url, sha256):
    kept = KEPT / url.rsplit("/", 1)[1]
    if not kept.exists():
        print(f"downloading {url}", flush=True)
        data = get(url)
        kept.parent.mkdir(parents=True, exist_ok=True)
        kept.write_bytes(data)
    data = kept.read_bytes()
    if hashlib.sha256(data).hexdigest() != sha256:
        kept.unlink()
        raise SystemExit(f"{url}: not the expected file; nothing was used")
    return data
