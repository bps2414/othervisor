#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the PS5 service (dist/othervisor.elf), with the page inside.

Runs on Linux/WSL:  python3 ps5/service/build.py [--host OUTPUT FOLDER]

--host builds for Linux itself, with its files in FOLDER, for the tests.
"""

import argparse
import base64
import json
import os
import subprocess
import sys
from datetime import datetime
from pathlib import Path
from urllib.parse import quote

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LIBRARIES = ROOT / "ps5/libraries"
sys.path.insert(0, str(ROOT / "brand"))
from brand import css, icon, languages, logo  # noqa: E402

SDK = Path(os.environ.get("OTHERVISOR_SDK", Path.home() / "ps5-payload-sdk-0.43"))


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


def main():
    parser = argparse.ArgumentParser(description="Build the PS5 service into dist/othervisor.elf.")
    parser.add_argument("--host", nargs=2, metavar=("OUTPUT", "FOLDER"),
                        help="build for this computer instead, keeping its files in FOLDER")
    args = parser.parse_args()
    out = ROOT / "build/service"
    out.mkdir(parents=True, exist_ok=True)
    icon(out / "icon0.png")
    (out / "page.h").write_text(c_array("page_html", page())
                                + c_array("icon_png", (out / "icon0.png").read_bytes()))
    build = datetime.now().strftime("%Y%m%d-%H%M%S")
    sources = [HERE / "service.c", HERE / "screen.c", HERE / "settings.c",
               *(LIBRARIES / f"{name}.c" for name in ("common", "stream_net", "stream_config", "stream_sound"))]
    folder = args.host[1] if args.host else "/data/othervisor"
    flags = ["-O2", "-Wall", "-Wextra", f"-I{out}", f'-DOTHERVISOR_BUILD="{build}"',
             f'-DSTREAM_STATUS="{folder}/screen.txt"', *sources]
    if args.host:
        target = Path(args.host[0])
        command = ["clang-18", "-g", "-D_GNU_SOURCE", "-fsanitize=address,undefined", "-DOTHERVISOR_HOST",
                   f'-DFOLDER="{folder}"', f'-DOLD_FOLDER="{folder}-old"', f'-DUSER_FOLDER="{folder}/user"',
                   f'-DSTREAM_FOLDER="{folder}"',
                   *flags, ROOT / "tests/host.c", ROOT / "tests/service_host.c", "-Wno-macro-redefined",
                   "-Wl,--allow-multiple-definition",  # of what screen.c has, tests/host.c is a stand-in
                   "-lpthread", "-o", target]
    else:
        target = ROOT / "dist/othervisor.elf"
        target.parent.mkdir(exist_ok=True)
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
