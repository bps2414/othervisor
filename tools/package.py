#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts what a release is made of in one folder, with SHA256SUMS.txt. Build first (docs/BUILDING.md).

    uv run --no-project python tools/package.py --version 0.1.0 [--output dist/release]

The folder gets the files one by one, update.txt (what the PS5 reads to update itself, see
ps5/service/update.c) and Othervisor-VERSION.zip, which has the installer and everything it
installs: unzip it anywhere and run  uv run othervisor.py install --host PS5_ADDRESS
"""

import argparse
import hashlib
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILT = ("Othervisor.apk", "othervisor.elf", "libSceHmd2.sprx", "libSceVrTracker2.sprx",
         "libSceVrSetupDialog.sprx", "libOthervisorStream.sprx")
# Go in the zip beside the installer.
TEXTS = ("Install-Windows.bat", "othervisor.py", "installer/ui.py", "installer/page.html", "brand/brand.py",
         "brand/Onest.woff2", "locales/en.json", "locales/pt-BR.json", "locales/es.json", "LICENSE", "NOTICE.md", "README.md", "README.pt-BR.md", "SECURITY.md",
         "docs/INSTALL.md", "docs/INSTALL.pt-BR.md", "docs/USAGE.md", "docs/USAGE.pt-BR.md",
         "docs/TROUBLESHOOTING.md", "docs/TROUBLESHOOTING.pt-BR.md", "docs/SETTINGS.md", "docs/SETTINGS.pt-BR.md",
         "docs/GAMES.md", "docs/GAMES.pt-BR.md", "brand/logo.svg", "brand/Onest-OFL.txt",
         "licenses/Apache-2.0.txt", "licenses/LLVM-exception.txt")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def sums(files):
    return "".join(f"{digest(path)}  {name}\n" for name, path in files)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="goes in the name of the zip")
    parser.add_argument("--output", type=Path, default=ROOT / "dist/release", help="folder of the release")
    args = parser.parse_args()
    version = args.version.removeprefix("v")
    if not re.fullmatch(r"[0-9A-Za-z][0-9A-Za-z._-]*", version):
        parser.error("the version is used in a file name: letters, digits, dot, dash")
    if version != (ROOT / "VERSION").read_text().strip():
        parser.error("not the version in the file VERSION, which is the one built")
    built = [ROOT / "dist" / name for name in BUILT]
    missing = [str(path.relative_to(ROOT)) for path in built if not path.exists()]
    missing += [name for name in TEXTS if not (ROOT / name).exists()]
    if missing:
        raise SystemExit("not there: " + ", ".join(missing))
    args.output.mkdir(parents=True, exist_ok=True)
    for path in built:
        shutil.copy2(path, args.output / path.name)

    archive = args.output / f"Othervisor-{version}.zip"
    inside = [(name, ROOT / name) for name in TEXTS] + [(f"dist/{path.name}", path) for path in built]
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zipped:
        folder = f"Othervisor-{version}"
        for name, path in inside:
            zipped.write(path, f"{folder}/{name}")
        zipped.writestr(f"{folder}/SHA256SUMS.txt", sums(inside))

    (args.output / "update.txt").write_text(
        f"version={version}\n" + "".join(f"{path.name}={digest(path)} {path.stat().st_size}\n" for path in built),
        encoding="utf-8", newline="\n")
    released = [(path.name, path) for path in (args.output / name for name in BUILT)] + [(archive.name, archive)]
    (args.output / "SHA256SUMS.txt").write_text(sums(released), encoding="utf-8", newline="\n")
    print(sums(released), end="")
    print(f"{args.output}: {len(released)} files, update.txt and SHA256SUMS.txt")


if __name__ == "__main__":
    sys.exit(main())
