# SPDX-License-Identifier: GPL-3.0-or-later
"""Compiles each source once for the same contents.

What decides is what goes in, never the dates: the compiler, its options, the source and every header it read.
So what was built is found again after a checkout, on another branch or on a fresh CI runner. The cache is in
OTHERVISOR_CACHE, else in the home folder on Linux (the drives of Windows are slow from WSL) and in build/cache
elsewhere. Deleting it only costs time.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEEP_DAYS = 30


def cache_folder():
    given = os.environ.get("OTHERVISOR_CACHE")
    if given:
        return Path(given)
    return ROOT / "build/cache" if os.name == "nt" else Path.home() / ".cache/othervisor"


def work_folder(name):
    """Where a build puts what it makes on the way: build/NAME, or the cache when the repository is on a drive
    of Windows seen from WSL, where thousands of small files take minutes."""
    if os.name != "nt" and str(ROOT).startswith("/mnt/"):
        folder = cache_folder() / "work" / hashlib.sha256(str(ROOT).encode()).hexdigest()[:12] / name
    else:
        folder = ROOT / "build" / name
    folder.mkdir(parents=True, exist_ok=True)
    return folder


_hashes, _compilers, _lock = {}, {}, threading.Lock()


def digest(path):
    """SHA-256 of a file, read again only if it changed since this program last read it."""
    path = str(path)
    stat = os.stat(path)
    known = _hashes.get(path)
    if known and known[0] == (stat.st_mtime_ns, stat.st_size):
        return known[1]
    with open(path, "rb") as file:
        value = hashlib.file_digest(file, "sha256").hexdigest() if hasattr(hashlib, "file_digest") else \
            hashlib.sha256(file.read()).hexdigest()
    _hashes[path] = ((stat.st_mtime_ns, stat.st_size), value)
    return value


def digest_of(*parts):
    """One hash of texts, bytes and files (Path)."""
    total = hashlib.sha256()
    for part in parts:
        data = digest(part).encode() if isinstance(part, Path) else part if isinstance(part, bytes) else str(part).encode()
        total.update(len(data).to_bytes(8, "little") + data)
    return total.hexdigest()


def compiler_id(compiler):
    with _lock:
        if compiler not in _compilers:
            found = shutil.which(compiler) or compiler
            told = subprocess.run([compiler, "--version"], capture_output=True, text=True).stdout
            told = "\n".join(line for line in told.splitlines() if not line.startswith("InstalledDir"))
            script = digest(found) if os.path.getsize(found) < 1 << 16 else ""
            _compilers[compiler] = told + script
        return _compilers[compiler]


def put(source, target):
    """Copies in one go, so that nobody ever sees half a file."""
    partial = f"{target}.{os.getpid()}.{threading.get_ident()}.tmp"
    shutil.copyfile(source, partial)
    os.replace(partial, target)


def dependencies(text):
    """The files of a Makefile rule, as clang writes it."""
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    _, _, files = re.split(r"(:)\s", text, maxsplit=1)
    return [name.replace("\\ ", " ").replace("$$", "$") for name in re.findall(r"(?:\\ |[^\s])+", files)]


class Failed(SystemExit):
    pass


class Objects:
    """compile() may be called from several threads."""

    def __init__(self, cwd=ROOT):
        self.folder, self.cwd = cache_folder() / "objects", Path(cwd)
        self.folder.mkdir(parents=True, exist_ok=True)
        self.made = self.found = 0

    def _path(self, key, kind):
        return self.folder / key[:2] / f"{key[2:]}.{kind}"

    def compile(self, compiler, flags, source, target, embeds=()):
        """Leaves the object in target and returns it. embeds: files the source takes in with .incbin, which the
        compiler does not tell about."""
        flags = [str(flag) for flag in flags]
        source, target = str(source), Path(target)
        base = digest_of(compiler_id(str(compiler)), *flags, source, digest(self.cwd / source),
                         *(digest(path) for path in embeds))
        listed = self._path(base, "json")
        try:
            for entry in json.loads(listed.read_text(encoding="utf-8")):
                if all(self._same(name, value) for name, value in entry["files"]):
                    kept = self._path(entry["object"], "o")
                    put(kept, target)
                    now = time.time()
                    os.utime(kept, (now, now))
                    os.utime(listed, (now, now))
                    self.found += 1
                    return target
        except (OSError, ValueError):
            pass
        target.parent.mkdir(parents=True, exist_ok=True)
        partial = target.with_name(f"{target.stem}.{os.getpid()}.{threading.get_ident()}.o")  # two builds may want the same one
        told = partial.with_suffix(".d")
        done = subprocess.run([str(compiler), *flags, "-MD", "-MF", str(told), "-c", source, "-o", str(partial)],
                              capture_output=True, text=True, cwd=self.cwd)
        if done.returncode:
            told.unlink(missing_ok=True)
            raise Failed(f"failed: {source}\n{(done.stdout + done.stderr)[-6000:]}")
        rule = told.read_text(encoding="utf-8")
        told.unlink()
        os.replace(partial, target)
        self.made += 1
        if done.stderr.strip():  # with a warning it is compiled again next time, so that it is seen again
            print(done.stderr.strip())
            return target
        files = [[name, digest(self.cwd / name)] for name in dependencies(rule)]
        name = digest_of(base, json.dumps(files))
        kept = self._path(name, "o")
        kept.parent.mkdir(exist_ok=True)
        listed.parent.mkdir(exist_ok=True)
        put(target, kept)
        with _lock:
            try:
                before = json.loads(listed.read_text(encoding="utf-8"))
            except (OSError, ValueError):
                before = []
            entries = [{"object": name, "files": files}, *(e for e in before if e["object"] != name)][:8]
            partial = listed.with_suffix(f".{os.getpid()}.tmp")
            partial.write_text(json.dumps(entries), encoding="utf-8")
            os.replace(partial, listed)
        return target

    def _same(self, name, value):
        try:
            return digest(self.cwd / name) == value
        except OSError:
            return False

    def compile_all(self, jobs):
        """jobs: the arguments of compile(), one tuple for each. The objects, in the same order."""
        with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
            return [done.result() for done in [pool.submit(self.compile, *job) for job in jobs]]

    def clean(self):
        """Forgets what nobody used for a month; looks at most once a day."""
        mark, now = self.folder / "cleaned", time.time()
        if mark.exists() and now - mark.stat().st_mtime < 86400:
            return
        mark.touch()
        os.utime(mark, (now, now))
        for path in self.folder.glob("*/*"):
            try:
                if now - path.stat().st_mtime > KEEP_DAYS * 86400:
                    path.unlink()
            except OSError:
                pass


def keep_symbols(name, build, *files):
    """Keeps what turns the addresses of a crash into lines, by the build the log names: build/symbols/BUILD-NAME."""
    folder = ROOT / "build/symbols"
    folder.mkdir(parents=True, exist_ok=True)
    for path in files:
        put(path, folder / f"{build}-{name}")
    old = sorted(folder.glob(f"*-{name}"), key=lambda path: path.stat().st_mtime)[:-20]
    for path in old:
        path.unlink(missing_ok=True)


class Stamp:
    """Skips a step whose inputs and results are the ones of the last time."""

    def __init__(self, path, key, *results):
        self.path, self.key, self.results = Path(path), key, results

    def _now(self):
        return digest_of(self.key, *(Path(result) for result in self.results))

    def fresh(self):
        try:
            return self.path.read_text() == self._now()
        except OSError:
            return False

    def write(self):
        self.path.write_text(self._now())
