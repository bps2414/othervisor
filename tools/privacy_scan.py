#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fails if files carry things that must not be published: addresses of a private network, paths and user
names of a computer, e-mail addresses, serial numbers, keys, tokens and binaries that are not ours.

    uv run --no-project python tools/privacy_scan.py                  the files tracked by git
    uv run --no-project python tools/privacy_scan.py dist build.apk   these files and folders

It reads inside zip files (the APK) and the text kept in binaries (.elf, .sprx, .so).

Words that only you can know (your name, your Wi-Fi, a serial number) go in a file with one regular
expression per line, given in OTHERVISOR_PRIVACY_WORDS or with --words. Never commit that file.
"""

import argparse
import io
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Addresses used as examples and by the tests; everything else in a private range is reported.
EXAMPLE_ADDRESSES = re.compile(r"(192\.168\.0\.\d+|10\.0\.0\.\d+|10\.77\.0\.\d+)$")
OCTET = r"(?:25[0-5]|2[0-4]\d|1?\d?\d)"
PRIVATE_ADDRESS = re.compile(
    rf"(?<![\d.])(?:10\.{OCTET}|192\.168|172\.(?:1[6-9]|2\d|3[01]))\.{OCTET}\.{OCTET}(?![\d.])")

RULES = (
    ("path of a computer", re.compile(r"(?<![A-Za-z])[A-Za-z]:[\\/](?:Users|[A-Z][a-z]+[\\/]Dev)[\\/]")),
    ("path of a computer", re.compile(r"/mnt/[a-z]/(?:Users|[A-Za-z]+/Dev)/")),
    ("home folder", re.compile(r"/(?:home|Users)/(?!runner\b|user\b|you\b)[A-Za-z0-9_.-]{2,}/")),
    ("e-mail address", re.compile(r"[A-Za-z0-9._%+-]+@(?!users\.noreply\.github\.com|example\.(?:com|org))"
                                  r"[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.(?:com|net|org|io|dev|br)\b")),
    ("private key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----\s+[A-Za-z0-9+/=]{16}")),
    ("access token", re.compile(r"\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,}|"
                                r"AKIA[0-9A-Z]{16}|sk-[A-Za-z0-9_-]{32,})\b")),
    ("headset serial number", re.compile(r"\b(?:1WMH|1PAS|2G0Y|2G97|230Y)[A-Z0-9]{8,12}\b")),
    ("hardware address", re.compile(r"\b(?!00:00:00|FF:FF:FF)(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b")),
)
# Never in the repository, whatever they contain.
FORBIDDEN_NAMES = re.compile(r"\.(keystore|jks|p12|pfx|pem|key|password|idsig|sprx|prx|elf|self|bin|pkg|pup|"
                             r"apk|so|exfat|ffpkg|h264|h265|log)$|(^|/)\.env(\.|$)", re.I)
# Magic numbers of executables, to catch one under another name.
EXECUTABLES = (b"\x7fELF", b"\x4f\x15\x3d\x1d", b"\x54\x14\xf5\xee", b"MZ")
# Inside binaries only the patterns that cannot come from compressed or machine code are useful.
BINARY_RULES = {"path of a computer", "home folder", "private key", "access token"}
ARCHIVES = (".apk", ".zip", ".aar", ".jar")
# Third-party files where an address or a path is part of the upstream text.
ALLOWED = {
    # (file, rule): why
    ("libopenxr_loader.so", "home folder"): "build paths of the Khronos loader, as published",
}


def printable(data):
    """The runs of text kept in a binary, ASCII and UTF-16."""
    yield from (found.decode("ascii") for found in re.findall(rb"[\x20-\x7e\t]{6,}", data))
    yield from (found.decode("utf-16-le") for found in re.findall(rb"(?:[\x20-\x7e]\x00){6,}", data))


def scan_data(name, data, words, found):
    if name.lower().endswith(ARCHIVES) and data[:2] == b"PK":
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            for member in archive.namelist():
                if not member.endswith("/"):
                    scan_data(f"{name}!{member}", archive.read(member), words, found)
        return
    binary = b"\0" in data[:65536]
    texts = list(printable(data)) if binary else data.decode("utf-8", "replace").split("\n")
    base = name.rsplit("!", 1)[-1].rsplit("/", 1)[-1]
    for number, text in enumerate(texts, 1):
        hits = [(kind, match.group()) for kind, rule in RULES
                if (not binary or kind in BINARY_RULES) and (match := rule.search(text))]
        hits += [("private network address", match.group()) for match in PRIVATE_ADDRESS.finditer(text)
                 if not EXAMPLE_ADDRESSES.match(match.group())]
        hits += [("word of yours", match.group()) for rule in words if (match := rule.search(text))]
        for kind, what in hits:
            if (base, kind) not in ALLOWED:
                found.append(f"{name}{'' if binary else f':{number}'}: {kind}: {what}")


def tracked():
    done = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, capture_output=True, check=True)
    return [ROOT / name for name in done.stdout.decode().split("\0") if name]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="*", type=Path, help="files or folders; none = what git tracks")
    parser.add_argument("--words", type=Path, default=os.environ.get("OTHERVISOR_PRIVACY_WORDS"),
                        help="file with your own words, one regular expression per line")
    args = parser.parse_args()
    words = []
    if args.words:
        lines = Path(args.words).read_text(encoding="utf-8").splitlines()
        words = [re.compile(line, re.I) for line in lines if line.strip() and not line.startswith("#")]
    files = []
    for path in args.paths:
        if not path.exists():
            raise SystemExit(f"{path}: does not exist")
        files += sorted(p for p in path.rglob("*") if p.is_file() and ".git" not in p.parts) \
            if path.is_dir() else [path]
    repository = not args.paths
    found = []
    for path in files or tracked():
        name = path.resolve().relative_to(ROOT).as_posix() if path.resolve().is_relative_to(ROOT) else path.name
        if not path.exists():
            continue  # deleted and not yet committed
        data = path.read_bytes()
        if repository and FORBIDDEN_NAMES.search(name):
            found.append(f"{name}: a file of this kind does not go in the repository")
        if repository and data.startswith(EXECUTABLES):
            found.append(f"{name}: an executable does not go in the repository")
        scan_data(name, data, words, found)
    for line in found:
        print(line)
    print(f"privacy: {len(files or tracked())} files, {len(found)} findings")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
