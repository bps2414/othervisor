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
import io
import json
import os
import re
import subprocess
import sys
import tarfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import quote

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# The public keys that may sign update.txt: the main one and the one kept offline, in PEM.
UPDATE_KEYS = Path(os.environ.get("OTHERVISOR_UPDATE_KEYS", HERE / "update_keys.pub"))
LIBRARIES = ROOT / "ps5/libraries"
sys.path[:0] = [str(ROOT / "brand"), str(ROOT / "tools")]
from brand import css, icon, languages, logo  # noqa: E402
from download import fetch  # noqa: E402
from objects import Objects, Stamp, digest_of, keep_symbols, work_folder  # noqa: E402

SDK = Path(os.environ.get("OTHERVISOR_SDK", Path.home() / "ps5-payload-sdk-0.43"))
VERSION = (ROOT / "VERSION").read_text().strip()
APP_VERSION = (ROOT / "quest/VERSION").read_text().strip()
# What the updates are downloaded with. Both are fetched the first time into build/.
TLS = "mbedtls-3.6.8"
TLS_URL = f"https://github.com/Mbed-TLS/mbedtls/releases/download/{TLS}/{TLS}.tar.bz2"
TLS_SHA256 = "bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b"
AUTHORITIES_URL = "https://curl.se/ca/cacert-2026-12-03.pem"
AUTHORITIES_SHA256 = "e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12"


OBJECTS = Objects()


def tls_objects(compiler, flags, kind):
    """Mbed TLS compiled for the PS5 or for this computer: (include folder, objects)."""
    build = work_folder("tls")
    folder = build / TLS
    if not (folder / "library/ssl_tls.c").exists():
        with tarfile.open(fileobj=io.BytesIO(fetch(TLS_URL, TLS_SHA256))) as archive:
            archive.extractall(build, filter="data")
    out = folder / kind
    out.mkdir(exist_ok=True)
    # The sources are always the same, so what is there was made from them.
    sources = [path for path in sorted((folder / "library").glob("*.c")) if path.stem not in ("net_sockets", "timing")]
    objects = [out / f"{source.stem}.o" for source in sources]
    options = ["-Os", "-ffunction-sections", "-fdata-sections", "-w", f"-I{folder / 'include'}",
               f"-I{folder / 'library'}", f"-ffile-prefix-map={build}=.", *flags]  # no paths of this computer
    stamp = Stamp(out / "stamp", digest_of(TLS_SHA256, compiler, *options))
    if not stamp.fresh() or not all(path.exists() for path in objects):
        OBJECTS.compile_all([(compiler, options, *pair) for pair in zip(sources, objects)])
        stamp.write()
    return folder / "include", objects


def page():
    html = (HERE / "page.html").read_text(encoding="utf-8")
    texts = {code: {k: v for k, v in table.items() if not k.startswith(("app.", "setup.", "bench.", "readme.", "site."))}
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


def embed(out, files):
    """embedded.S and embedded.h: each file as NAME and NAME_size, without a compiler reading it number by number."""
    lines, header = [".section .rodata"], []
    for name, data in files.items():
        (out / name).write_bytes(data)
        lines += [f".globl {name}, {name}_size", ".balign 16", f'{name}: .incbin "{out / name}"', f"{name}_end:",
                  ".balign 4", f"{name}_size: .long {name}_end - {name}"]
        header += [f"extern const unsigned char {name}[];", f"extern const unsigned {name}_size;"]
    (out / "embedded.S").write_text("\n".join([*lines, '.section .note.GNU-stack,"",@progbits', ""]))
    (out / "embedded.h").write_text("\n".join(["#pragma once", *header, ""]))
    return out / "embedded.S", [out / name for name in files]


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
    out = work_folder("service-host" if args.host else "service-update-test" if args.update_test else "service")
    drawn = Stamp(out / "icon0.stamp", digest_of(ROOT / "brand/brand.py"), out / "icon0.png")
    if not drawn.fresh():  # it takes seconds to draw
        icon(out / "icon0.png")
        drawn.write()
    (out / "update_keys.h").write_text(keys_header(update_keys()))
    folder = args.host[1] if args.host else "/data/othervisor"
    authorities, test = fetch(AUTHORITIES_URL, AUTHORITIES_SHA256), []
    if args.update_test:
        address, authority = args.update_test
        authorities += b"\n" + Path(authority).read_bytes()
        test = [f'-DUPDATE_LIST="https://{address}/update.txt"', f'-DUPDATE_FILES="https://{address}/v"']
    embedded, embeds = embed(out, {"page_html": page(), "icon_png": (out / "icon0.png").read_bytes(),
                                   "authorities_pem": authorities + b"\0"})
    compiler = "clang-18" if args.host else SDK / "bin/prospero-clang"
    include, objects = tls_objects(compiler, ["-g"] if args.host else [], "host" if args.host else "ps5")
    sources = [HERE / "service.c", HERE / "screen.c", HERE / "settings.c",
               HERE / "https.c", HERE / "update.c",
               *(LIBRARIES / f"{name}.c" for name in ("common", "stream_net", "stream_config", "stream_sound"))]
    flags = ["-O2", "-g", "-Wall", "-Wextra", f"-I{out}", f"-I{include}",
             f'-DOTHERVISOR_VERSION="{VERSION}"', f'-DOTHERVISOR_APP="{APP_VERSION}"',
             "-ffunction-sections", f'-DSTREAM_STATUS="{folder}/screen.txt"', *test]
    links = ["-Wl,--gc-sections"]
    if args.host:
        flags += ["-D_GNU_SOURCE", "-fsanitize=address,undefined", "-DOTHERVISOR_HOST",
                  f'-DFOLDER="{folder}"', f'-DOLD_FOLDER="{folder}-old"', f'-DUSER_FOLDER="{folder}/user"',
                  f'-DSTREAM_FOLDER="{folder}"', "-Wno-macro-redefined"]
        sources += [ROOT / "tests/host.c", ROOT / "tests/service_host.c"]
        links += ["-fsanitize=address,undefined",
                  "-Wl,--allow-multiple-definition",  # of what screen.c has, tests/host.c is a stand-in
                  "-lpthread"]
        target = Path(args.host[0])
    else:
        flags += [f"-ffile-prefix-map={ROOT}=.", f"-ffile-prefix-map={out}=out",  # no paths of this computer
                  "-DGV_AVCAP_KERNEL_FW", "-Wno-unused-function", "-Wno-incompatible-library-redeclaration"]
        sources += [LIBRARIES / "stream_os.c", HERE / "controller.c", HERE / "capture/gv_avcap.c"]
        # libSceAppInstUtil hangs while loading, before main, unless libSceIpmi comes first.
        links += ["-Wl,--no-as-needed", "-lSceIpmi", "-lSceAppInstUtil", "-lSceUserService", "-lSceSystemService",
                  "-lkernel_sys", "-lpthread"]
        target = ROOT / ("build/update-test" if args.update_test else "dist") / "othervisor.elf"
    target.parent.mkdir(parents=True, exist_ok=True)
    made = OBJECTS.compile_all([(compiler, flags, path.relative_to(ROOT), out / f"{path.stem}.o") for path in sources]
                               + [(compiler, [], embedded, out / "embedded.o", embeds)])
    # What the log says was started: the same sources always give the same name, and the same file.
    build_id = digest_of(*made, *objects, *links, Path(__file__).resolve())[:12]
    stamp = Stamp(out / "stamp", build_id, target) if target.exists() else None
    if stamp and stamp.fresh():
        print(f"{target}: build {build_id}, nothing changed")
        return
    (out / "build_id.c").write_text(f'const char othervisor_build[] = "{build_id}";\n')
    made.append(OBJECTS.compile(compiler, [], out / "build_id.c", out / "build_id.o"))
    whole = out / "othervisor.debug"  # with the lines of the source: it stays here and explains crashes

    def link(result, *options):
        done = subprocess.run([str(part) for part in (compiler, *made, *objects, *links, *options, "-o", result)],
                              capture_output=True, text=True)
        if done.returncode:
            raise SystemExit(f"failed\n{done.stderr}")
        if done.stderr.strip():
            print(done.stderr.strip())

    if args.host:
        link(target)
    else:
        with ThreadPoolExecutor() as pool:
            list(pool.map(lambda options: link(*options), ((whole,), (target, "-Wl,--strip-debug"))))
        if not args.update_test:
            keep_symbols("othervisor", build_id, whole)
    Stamp(out / "stamp", build_id, target).write()
    print(f"{target}: {target.stat().st_size >> 10} KiB, build {build_id}")
    OBJECTS.clean()


if __name__ == "__main__":
    main()
