# SPDX-License-Identifier: GPL-3.0-or-later
"""One file per problem, with nothing personal in it, and crashes with the name of the function and the line."""
import json
import os
import re
import shutil
import subprocess
import time
import zipfile
from pathlib import Path

from . import builds, faults
from .base import LOGS, ROOT, Problem, say

ADDRESS = re.compile(r"(?<![\d.])(?!127\.0\.0\.1|0\.0\.0\.0|255\.255\.255\.255)(?:\d{1,3}\.){3}\d{1,3}(?![\d.])")
WORDS = (
    (re.compile(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+"), "<e-mail>"),
    (re.compile(r"\b(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b"), "<hardware address>"),
    (re.compile(r"\b(?:1WMH|1PAS|2G0Y|2G97|230Y|340Y)[A-Z0-9]{8,12}\b"), "<serial>"),
    (re.compile(r"(?i)(\b[A-Z]:[\\/]+Users[\\/]+|(?<!/user)/home/|(?<![A-Z]:)/Users/|/mnt/[a-z]/Users/)[^\\/\s\"']+"), r"\1<user>"),
    (re.compile(r"(?i)(/user/home/)[0-9a-f]{8}"), r"\1<account>"),
    (re.compile(r"(?i)\b(ssid|psn|online_?id|account_?id|user_?name)(\"?\s*[=:]\s*\"?)[^\s\",;]+"), r"\1\2<removed>"),
)


class Cleaner:
    """Takes out what says who or where: the same address always becomes the same mark, so that the log still makes
    sense. names: what the owner called devices, and identities."""

    def __init__(self, names=()):
        self.seen, self.names = {}, sorted({name for name in names if name and len(name) > 2}, key=len, reverse=True)

    def __call__(self, text):
        def mark(found):
            octets = found[0].split(".")
            if any(int(part) > 255 for part in octets):
                return found[0]
            return self.seen.setdefault(found[0], f"<address {len(self.seen) + 1}>")
        for i, name in enumerate(self.names):
            text = re.sub(rf"(?<![A-Za-z0-9]){re.escape(name)}(?![A-Za-z0-9])", f"<name {i + 1}>", text)
        text = ADDRESS.sub(mark, text)
        for pattern, instead in WORDS:
            text = pattern.sub(instead, text)
        return text


COMMON = {"Quest 2", "Quest 3", "Quest 3S", "Quest Pro", "Fake headset", "Test Quest", "PS5", "Quest"}


def names_in(state):
    """What in the state of the service was named by its owner, and the identities."""
    names = [state.get("identity")]
    for group in ("headsets", "paired", "requests"):
        for one in state.get(group) or ():
            names += [one.get("id"), one.get("name")]
    return [name for name in names if name and name not in COMMON]


def write(folder=None, ps5=None, quest=None, note=""):
    """Puts a round, or what the devices have now, in one zip. Its path."""
    from .base import devices
    target = LOGS / f"problem-{time.strftime('%Y%m%d-%H%M%S')}"
    target.mkdir(parents=True)
    state = ps5.state() if ps5 else None
    if folder:
        for path in Path(folder).iterdir():
            if path.suffix in (".log", ".txt", ".json", ".png"):
                shutil.copy2(path, target)
    if ps5 and not folder:
        from .rounds import LOG_NAMES
        for name in LOG_NAMES:
            if text := ps5.log(name):
                (target / f"{name}.log").write_text(text, encoding="utf-8")
    if quest and not folder:
        code, text = quest.adb("logcat", "-d", "-v", "time", "-s", "Othervisor:V", "DEBUG:V", "libc:F")
        if not code:
            (target / "headset.log").write_text(text, encoding="utf-8")
        quest.photo(target / "headset.png")
    known = devices.remembered()
    names = [device["name"] for kind in known.values() for device in kind.values()] + [key for kind in known.values() for key in kind]
    names += [os.environ.get("USERNAME"), os.environ.get("USER"), os.environ.get("COMPUTERNAME")]
    clean = Cleaner([name for name in names + names_in(state or {}) if name not in COMMON])
    if state:
        (target / "state.json").write_text(json.dumps(state, indent=1, ensure_ascii=False), encoding="utf-8")
    facts = {"note": note, "version": (ROOT / "VERSION").read_text().strip(), "commit": builds.git("rev-parse", "--short", "HEAD"),
             "service": (state or {}).get("build"), "headset": quest.facts() if quest else None}
    (target / "about.json").write_text(json.dumps(facts, indent=1, ensure_ascii=False), encoding="utf-8")
    lines = [f"{one['cause']}\n  try: {one['try']}\n  {one['log']}, {one['count']} times: {one['line']}\n" for one in faults.known(target)]
    crashes = [explained for path in target.glob("*.log")
               if (explained := explain(path.read_text(encoding="utf-8", errors="replace")))]
    (target / "found.txt").write_text("\n".join(lines or ["no known fault in the logs\n"]) + "".join(f"\n{one}\n" for one in crashes),
                                      encoding="utf-8")
    archive = target.with_suffix(".zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zipped:
        for path in sorted(target.iterdir()):
            if path.suffix == ".png":
                zipped.write(path, path.name)
            else:
                zipped.writestr(path.name, clean(path.read_text(encoding="utf-8", errors="replace")))
    shutil.rmtree(target)
    say("the photos show what was on the screen: look at them before giving the file to anybody" if any(
        name.endswith(".png") for name in zipfile.ZipFile(archive).namelist()) else "")
    return archive


# ---- crashes ----

# "#02 pc 00000000000a1b2c  /data/app/.../libothervisor.so (offset...)", as Android writes it
ANDROID = re.compile(r"#\d+\s+pc\s+([0-9a-f]+)\s+\S*libothervisor\.so")
# "libSceHmd2.prx+0x1a2b", and the lines of the kernel of the PS5: "/path/libSceHmd2.sprx ... 0x0000000812345678 ... offset"
CONSOLE = re.compile(r"(libSceHmd2|libSceVrTracker2|libSceVrSetupDialog|libOthervisorStream|othervisor)(?:\.s?prx|\.elf)?\s*\+\s*(?:0x)?([0-9a-f]+)", re.I)
MODULE = re.compile(r"(libSceHmd2|libSceVrTracker2|libSceVrSetupDialog|libOthervisorStream)\.s?prx.*?0x([0-9a-f]{8,16})(?:\s*(?:-|,|to)\s*0x([0-9a-f]{8,16}))?", re.I)
FRAME = re.compile(r"(?:^\s*#\s*\d*\s*|\brip:?\s*|\bpc:?\s*)0x([0-9a-f]{8,16})\b", re.I | re.M)
LOADED = re.compile(r"\] (\w+) \d+ms .*=== (?:loaded|service).*build=([0-9a-f]{12})")


def symbolizer():
    found = shutil.which("llvm-symbolizer") or shutil.which("llvm-symbolizer-18")
    if found:
        return [found]
    sdk = os.environ.get("ANDROID_HOME")
    tools = sorted(Path(sdk).glob("ndk/*/toolchains/llvm/prebuilt/*/bin/llvm-symbolizer*")) if sdk else []
    if tools:
        return [str(tools[-1])]
    if Path("/usr/lib/llvm-18/bin/llvm-symbolizer").exists():
        return ["/usr/lib/llvm-18/bin/llvm-symbolizer"]
    raise Problem("llvm-symbolizer was not found: it comes with the Android NDK and with llvm-18")


def symbols(name, build=None):
    """The file with the lines of that build of a part, or the last one kept."""
    found = sorted((ROOT / "build/symbols").glob(f"{build or '*'}-{name}"), key=lambda path: path.stat().st_mtime)
    return found[-1] if found else None


def lines_of(path, addresses):
    """["function at file:line", ...], one for each address, with what was inlined there."""
    done = subprocess.run([*symbolizer(), f"--obj={path}", "--output-style=JSON", *addresses], capture_output=True, text=True, timeout=60)
    out = []
    for one in json.loads(done.stdout or "[]"):
        names = [f"{part.get('FunctionName') or '?'} at {part.get('FileName') or '?'}:{part.get('Line') or '?'}" for part in one.get("Symbol") or ()]
        out.append(", inside ".join(names) or "?")
    return out


def explain(text):
    """The addresses of a crash in a log, as functions and lines. "" when there is none of ours."""
    built = dict(LOADED.findall(text))
    wanted = []  # (name of the symbols, address as text, as the log has it)
    for address in ANDROID.findall(text):
        wanted.append(("libothervisor.so", address, "headset"))
    for name, address in CONSOLE.findall(text):
        wanted.append((name, address, "PS5"))
    modules = [(name, int(start, 16), int(end, 16) if end else int(start, 16) + (4 << 20)) for name, start, end in MODULE.findall(text)]
    for address in FRAME.findall(text):
        for name, start, end in modules:
            if start <= int(address, 16) < end:
                wanted.append((name, f"{int(address, 16) - start:x}", "PS5"))
                break
    out = []
    for name in dict.fromkeys(one[0] for one in wanted):
        path = symbols(name, built.get(name)) or symbols(name)
        addresses = list(dict.fromkeys(one[1] for one in wanted if one[0] == name))[:40]
        if not path:
            out.append(f"{name}: no symbols kept in build/symbols; addresses {', '.join(addresses)}")
            continue
        sure = "" if built.get(name) or name == "libothervisor.so" and len(list((ROOT / 'build/symbols').glob(f'*-{name}'))) == 1 else \
            ", if that is the build that crashed"
        out.append(f"{name} ({path.name.split('-')[0]}{sure}):")
        out += [f"  {address}: {line}" for address, line in zip(addresses, lines_of(path, [f"0x{one.removeprefix('0x')}" for one in addresses]))]
    return "\n".join(out)
