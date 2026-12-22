#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the PS5 service (dist/othervisor.elf), with the page inside.

Runs on Linux/WSL:  python3 ps5/service/build.py [--host OUTPUT FOLDER] [--update-test ADDRESS AUTHORITY]

--host builds for Linux itself, with its files in FOLDER, for the tests.
--update-test builds a service that takes its updates from a computer, for tools/update_test.py. It goes to
build/update-test/, never to dist/.
"""

import argparse
import base64
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from pathlib import Path
from urllib.parse import quote

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# The public keys that may sign update.txt: the main one and the one kept offline, in PEM.
UPDATE_KEYS = Path(os.environ.get("OTHERVISOR_UPDATE_KEYS", HERE / "update_keys.pub"))
LIBRARIES = ROOT / "ps5/libraries"
sys.path.insert(0, str(ROOT / "brand"))
from brand import css, icon, languages, logo  # noqa: E402

SDK = Path(os.environ.get("OTHERVISOR_SDK", Path.home() / "ps5-payload-sdk-0.43"))
VERSION = (ROOT / "VERSION").read_text().strip()
APP_VERSION = (ROOT / "quest/VERSION").read_text().strip()
# What the updates are downloaded with. Both are fetched the first time into build/.
TLS = "mbedtls-3.6.8"
TLS_URL = f"https://github.com/Mbed-TLS/mbedtls/releases/download/{TLS}/{TLS}.tar.bz2"
TLS_SHA256 = "bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b"
AUTHORITIES_URL = "https://curl.se/ca/cacert-2026-12-03.pem"
AUTHORITIES_SHA256 = "e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12"


def fetch(url, sha256):
    kept = ROOT / "build/downloads" / url.rsplit("/", 1)[1]
    if not kept.exists():
        print(f"downloading {url}")
        request = urllib.request.Request(url, headers={"User-Agent": "othervisor-build"})
        with urllib.request.urlopen(request, timeout=60) as answer:
            data = answer.read()
        kept.parent.mkdir(parents=True, exist_ok=True)
        kept.write_bytes(data)
    data = kept.read_bytes()
    if hashlib.sha256(data).hexdigest() != sha256:
        kept.unlink()
        raise SystemExit(f"{url}: not the expected file; nothing was used")
    return data


def tls_objects(compiler, flags, kind):
    """Mbed TLS compiled for the PS5 or for this computer: (include folder, objects)."""
    folder = ROOT / "build" / TLS
    if not (folder / "library/ssl_tls.c").exists():
        with tarfile.open(fileobj=io.BytesIO(fetch(TLS_URL, TLS_SHA256))) as archive:
            archive.extractall(ROOT / "build", filter="data")
    out = folder / kind
    out.mkdir(exist_ok=True)

    def one(source):
        target = out / f"{source.stem}.o"
        if not target.exists():
            partial = target.with_suffix(".tmp")
            subprocess.run([str(part) for part in (compiler, "-Os", "-ffunction-sections", "-fdata-sections", "-w",
                                                   f"-I{folder / 'include'}", f"-I{folder / 'library'}", *flags,
                                                   "-c", source, "-o", partial)], check=True)
            partial.rename(target)
        return target

    sources = [path for path in sorted((folder / "library").glob("*.c")) if path.stem not in ("net_sockets", "timing")]
    with ThreadPoolExecutor() as pool:
        return folder / "include", list(pool.map(one, sources))


def page():
    html = (HERE / "page.html").read_text(encoding="utf-8")
    texts = {code: {k: v for k, v in table.items() if not k.startswith(("app.", "setup."))}
             for code, table in languages().items()}
    font = base64.b64encode((ROOT / "brand/Onest.woff2").read_bytes()).decode()
    data = json.dumps(texts, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")
    for mark, value in (("/*COLORS*/", css()), ("LOGO_URL", quote(logo())),
                        ("<!--LOGO-->", logo(' aria-hidden="true"')), ("/*LANGUAGES*/", data),
                        ("FONT_BASE64", font)):
        if html.count(mark) != 1:
            raise SystemExit(f"page.html: {mark} should appear once")
        html = html.replace(mark, value)
    return html.encode()


def c_array(name, data):
    return (f"static const unsigned char {name}[] = {{"
            + ",".join(str(byte) for byte in data) + "};\n")


def update_keys(path=UPDATE_KEYS):
    """The PEM public keys of a file, the main one first."""
    found = re.findall(r"-----BEGIN PUBLIC KEY-----[A-Za-z0-9+/=\s]+?-----END PUBLIC KEY-----",
                       path.read_text(encoding="ascii")) if path.exists() else []
    if len(found) != 2 or found[0].split() == found[1].split():
        raise SystemExit(f"{path}: two different public keys are needed, the main one and the reserve "
                         "(docs/BUILDING.md, \"Signing the updates\")")
    return [key.replace("\r", "") + "\n" for key in found]


def keys_header(keys):
    """update_keys.h, which update.c includes."""
    return "static const char *const update_keys[] = {\n" + "".join(f"    {json.dumps(key)},\n" for key in keys) + "};\n"


def main():
    parser = argparse.ArgumentParser(description="Build the PS5 service into dist/othervisor.elf.")
    parser.add_argument("--host", nargs=2, metavar=("OUTPUT", "FOLDER"),
                        help="build for this computer instead, keeping its files in FOLDER")
    parser.add_argument("--update-test", nargs=2, metavar=("ADDRESS", "AUTHORITY"),
                        help="take updates from https://ADDRESS, whose certificate AUTHORITY signed; never release it")
    args = parser.parse_args()
    out = ROOT / "build/service"
    out.mkdir(parents=True, exist_ok=True)
    icon(out / "icon0.png")
    (out / "update_keys.h").write_text(keys_header(update_keys()))
    (out / "page.h").write_text(c_array("page_html", page())
                                + c_array("icon_png", (out / "icon0.png").read_bytes()))
    build = datetime.now().strftime("%Y%m%d-%H%M%S")
    sources = [HERE / "service.c", HERE / "screen.c", HERE / "settings.c",
               HERE / "https.c", HERE / "update.c",
               *(LIBRARIES / f"{name}.c" for name in ("common", "stream_net", "stream_config", "stream_sound"))]
    folder = args.host[1] if args.host else "/data/othervisor"
    authorities, test = fetch(AUTHORITIES_URL, AUTHORITIES_SHA256), []
    if args.update_test:
        address, authority = args.update_test
        authorities += b"\n" + Path(authority).read_bytes()
        test = [f'-DUPDATE_LIST="https://{address}/update.txt"', f'-DUPDATE_FILES="https://{address}/v"']
    (out / "authorities.h").write_text(c_array("authorities_pem", authorities + b"\0"))
    include, objects = tls_objects("clang-18", ["-g"], "host") if args.host else \
        tls_objects(SDK / "bin/prospero-clang", [], "ps5")
    flags = ["-O2", "-Wall", "-Wextra", f"-I{out}", f"-I{include}", f'-DOTHERVISOR_BUILD="{build}"',
             f'-DOTHERVISOR_VERSION="{VERSION}"', f'-DOTHERVISOR_APP="{APP_VERSION}"',
             "-ffunction-sections", "-Wl,--gc-sections",
             f'-DSTREAM_STATUS="{folder}/screen.txt"', *test, *sources, *objects]
    if args.host:
        target = Path(args.host[0])
        command = ["clang-18", "-g", "-D_GNU_SOURCE", "-fsanitize=address,undefined", "-DOTHERVISOR_HOST",
                   f'-DFOLDER="{folder}"', f'-DOLD_FOLDER="{folder}-old"', f'-DUSER_FOLDER="{folder}/user"',
                   f'-DSTREAM_FOLDER="{folder}"',
                   *flags, ROOT / "tests/host.c", ROOT / "tests/service_host.c", "-Wno-macro-redefined",
                   "-Wl,--allow-multiple-definition",  # of what screen.c has, tests/host.c is a stand-in
                   "-lpthread", "-o", target]
    else:
        target = ROOT / ("build/update-test" if args.update_test else "dist") / "othervisor.elf"
        target.parent.mkdir(parents=True, exist_ok=True)
        # libSceAppInstUtil hangs while loading, before main, unless libSceIpmi comes first.
        libraries = ["-Wl,--no-as-needed", "-lSceIpmi", "-lSceAppInstUtil", "-lSceUserService",
                     "-lSceSystemService"]
        command = [SDK / "bin/prospero-clang", *flags, "-DGV_AVCAP_KERNEL_FW", "-Wno-unused-function",
                   "-Wno-incompatible-library-redeclaration", LIBRARIES / "stream_os.c",
                   HERE / "controller.c", HERE / "capture/gv_avcap.c", *libraries,
                   "-lkernel_sys", "-lpthread", "-o", target]
    done = subprocess.run([str(part) for part in command], capture_output=True, text=True)
    if done.stderr.strip():
        print(done.stderr.strip())
    if done.returncode:
        raise SystemExit("failed")
    print(f"{target}: {target.stat().st_size >> 10} KiB")


if __name__ == "__main__":
    main()
