#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the headset app without Gradle, as a signed dist/Othervisor.apk.

    uv run --no-project python quest/build.py

It uses the Android SDK (ANDROID_HOME) with NDK 28, and a JDK 17 (JAVA_HOME). The OpenXR loader of
Khronos is downloaded from Maven Central into build/openxr the first time, or taken from the unpacked AAR
at OTHERVISOR_OPENXR.

Signing: without OTHERVISOR_KEY, a key of this computer is created in signing/ (never commit it). With
OTHERVISOR_KEY, that keystore is used and its password comes from OTHERVISOR_KEY_PASSWORD, or from the
file next to it with the extension .password. An app signed with another key only replaces the one on the
headset after that one is removed.
"""

import argparse
import hashlib
import io
import json
import os
import secrets
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / "quest"
sys.path.insert(0, str(ROOT / "brand"))
from brand import cpp, icon, languages  # noqa: E402

OPENXR_VERSION = "1.1.65"
OPENXR_URL = ("https://repo1.maven.org/maven2/org/khronos/openxr/openxr_loader_for_android/"
              f"{OPENXR_VERSION}/openxr_loader_for_android-{OPENXR_VERSION}.aar")
OPENXR_SHA256 = "a298c326085b09181c85235fb04d37510939bd30938ed4322c093c09780e8643"
EXE, BAT = (".exe", ".bat") if os.name == "nt" else ("", "")
HOST = {"nt": "windows-x86_64"}.get(os.name, "darwin-x86_64" if sys.platform == "darwin" else "linux-x86_64")
PASSWORD = "OTHERVISOR_KEY_PASSWORD"
VERSION = (ROOT / "quest/VERSION").read_text().strip()
LICENSES = ("NOTICE.md", "LICENSE", "brand/Onest-OFL.txt", "licenses/Apache-2.0.txt",
            "licenses/LLVM-exception.txt")


def android_sdk():
    given = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    if given:
        return Path(given)
    if os.name == "nt":
        return Path(os.environ.get("LOCALAPPDATA", Path.home())) / "Android/Sdk"
    return Path.home() / ("Library/Android/sdk" if sys.platform == "darwin" else "Android/Sdk")


def java_home():
    given = os.environ.get("JAVA_HOME")
    if given:
        return Path(given)
    found = shutil.which("keytool")
    if not found:
        raise SystemExit("no JDK: set JAVA_HOME to a JDK 17")
    return Path(found).resolve().parent.parent


SDK = android_sdk()


def openxr_loader():
    """The folder with the unpacked AAR of the OpenXR loader, downloading it the first time."""
    given = os.environ.get("OTHERVISOR_OPENXR")
    if given:
        return Path(given)
    folder = ROOT / "build/openxr" / OPENXR_VERSION
    if not (folder / "jni/arm64-v8a/libopenxr_loader.so").exists():
        print(f"downloading {OPENXR_URL}")
        with urllib.request.urlopen(OPENXR_URL, timeout=60) as answer:
            data = answer.read()
        if hashlib.sha256(data).hexdigest() != OPENXR_SHA256:
            raise SystemExit("the OpenXR loader that came down is not the expected one; nothing was used")
        with zipfile.ZipFile(io.BytesIO(data)) as aar:
            aar.extractall(folder)
    return folder


def signing_key(jdk):
    """(keystore, environment with its password). Only the local key of this computer is ever created."""
    given = os.environ.get("OTHERVISOR_KEY")
    key = Path(given) if given else ROOT / "signing/local.keystore"
    beside = key.with_suffix(".password")
    password = os.environ.get(PASSWORD)
    if not password and beside.exists():
        password = beside.read_text(encoding="utf-8").strip()
    if not key.exists():
        if given:
            raise SystemExit(f"OTHERVISOR_KEY: there is no keystore at {key}")
        password = secrets.token_urlsafe(24)
        key.parent.mkdir(parents=True, exist_ok=True)
        beside.write_text(password, encoding="utf-8")
        run(jdk / f"bin/keytool{EXE}", "-genkeypair", "-keystore", key, "-storepass:env", PASSWORD,
            "-alias", "othervisor", "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
            "-dname", "CN=Othervisor local build", env={PASSWORD: password})
        print(f"signing key of this computer created at {key}")
    if not password:
        raise SystemExit(f"no password for {key}: set {PASSWORD} or write it in {beside}")
    return key, {PASSWORD: password}


def newest(folder, prefix):
    def version(path):
        return [int(n) for n in path.name.removeprefix("android-").split(".") if n.isdigit()]

    found = sorted((p for p in (SDK / folder).iterdir() if p.name.startswith(prefix)), key=version)
    if not found:
        raise SystemExit(f"{folder} is missing from the Android SDK at {SDK}")
    return found[-1]


def run(*args, env=None):
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True,
                          env={**os.environ, **(env or {})})
    if done.returncode:
        raise SystemExit(f"failed: {Path(str(args[0])).name}\n{(done.stdout + done.stderr)[-6000:]}")
    if done.stderr.strip():
        print(done.stderr.strip())


def texts():
    """The texts of the app, from locales/*.json, as code."""
    lines = [f'{{"{code}", "{key.removeprefix("app.")}", {json.dumps(text, ensure_ascii=False)}}},'
             for code, table in languages().items()
             for key, text in table.items() if key.startswith(("app.", "level.", "test.", "health.", "update.error.", "_name"))]
    return ("static const struct {\n    const char *language, *key, *text;\n} TEXTS[] = {\n    "
            + "\n    ".join(lines) + "\n};\n")


def main():
    argparse.ArgumentParser(description=__doc__,
                            formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    jdk, openxr = java_home(), openxr_loader()
    os.environ["JAVA_HOME"] = str(jdk)  # for apksigner and aapt2
    ndk, tools = newest("ndk", "28."), newest("build-tools", "")
    platform = newest("platforms", "android-")
    clang = ndk / f"toolchains/llvm/prebuilt/{HOST}/bin/clang++{EXE}"
    glue = ndk / "sources/android/native_app_glue"
    loader = openxr / "jni/arm64-v8a/libopenxr_loader.so"
    if not loader.exists():
        raise SystemExit(f"the OpenXR loader is missing from {openxr}")
    out = ROOT / "build/quest"
    shutil.rmtree(out, ignore_errors=True)
    libs = out / "lib/arm64-v8a"
    libs.mkdir(parents=True)
    (out / "texts.hpp").write_text(texts(), encoding="utf-8", newline="\n")
    (out / "colors.hpp").write_text(cpp(), encoding="utf-8", newline="\n")

    flags = ["--target=aarch64-linux-android29", "-O2", "-g", "-fPIC", "-fvisibility=hidden",
             "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
             f'-DOTHERVISOR_VERSION="{VERSION}"', f"-ffile-prefix-map={ROOT}=.", f"-ffile-prefix-map={ndk}=ndk",  # no paths of this computer
             f"-I{out}", f"-I{glue}", f"-I{openxr / 'prefab/modules/headers/include'}"]

    def compile_one(source):
        target = out / (source.stem + ".o")
        language = ["-x", "c"] if source.suffix == ".c" else ["-std=c++20"]
        run(clang, *flags, *language, "-c", source, "-o", target)
        return target

    sources = [*sorted((HERE / "src").glob("*.cpp")), glue / "android_native_app_glue.c"]
    with ThreadPoolExecutor() as pool:
        objects = list(pool.map(compile_one, sources))
    unstripped = out / "libothervisor.so"
    libraries = ("android", "log", "EGL", "GLESv3", "mediandk", "aaudio", "jnigraphics")
    run(clang, flags[0], "-shared", "-static-libstdc++", "-Wl,--no-undefined",
        "-Wl,-soname,libothervisor.so", "-Wl,-z,max-page-size=16384", "-u", "ANativeActivity_onCreate",
        *objects, loader, *(f"-l{name}" for name in libraries), "-o", unstripped)
    run(clang.with_name(f"llvm-strip{EXE}"), unstripped, "-o", libs / "libothervisor.so")
    shutil.copy2(loader, libs)

    classes = out / "classes"
    run(jdk / f"bin/javac{EXE}", "-Xlint:-options", "-source", "8", "-target", "8", "-bootclasspath",
        platform / "android.jar", "-d", classes, HERE / "src/Updater.java")
    run(jdk / f"bin/java{EXE}", "-cp", tools / "lib/d8.jar", "com.android.tools.r8.D8", "--release", "--min-api", "29",
        "--lib", platform / "android.jar", "--output", out, *sorted(classes.rglob("*.class")))

    icon(out / "res/drawable-nodpi/icon.png")
    run(tools / f"aapt2{EXE}", "compile", "--dir", out / "res", "-o", out / "res.zip")
    (out / "assets").mkdir()
    shutil.copy2(ROOT / "brand/Onest.ttf", out / "assets")
    for name in LICENSES:  # they go with the app, which also carries what they cover
        shutil.copy2(ROOT / name, out / "assets")
    package = out / "base.apk"
    major, minor, patch = map(int, VERSION.split("."))
    run(tools / f"aapt2{EXE}", "link", "-I", platform / "android.jar", "-A", out / "assets",
        "--version-code", major * 10000 + minor * 100 + patch, "--version-name", VERSION,
        "--manifest", HERE / "AndroidManifest.xml", "-o", package, out / "res.zip")
    with zipfile.ZipFile(package, "a", zipfile.ZIP_DEFLATED) as apk:
        for lib in sorted(libs.iterdir()):
            apk.write(lib, f"lib/arm64-v8a/{lib.name}")
        apk.write(out / "classes.dex", "classes.dex")
    aligned, final = out / "aligned.apk", ROOT / "dist/Othervisor.apk"
    run(tools / f"zipalign{EXE}", "-f", "-p", "4", package, aligned)
    key, password = signing_key(jdk)
    final.parent.mkdir(exist_ok=True)
    run(tools / f"apksigner{BAT}", "sign", "--v4-signing-enabled", "false", "--ks", key,
        "--ks-pass", f"env:{PASSWORD}", "--out", final, aligned, env=password)
    run(tools / f"apksigner{BAT}", "verify", final)
    print(f"{final}: {final.stat().st_size >> 10} KiB")


if __name__ == "__main__":
    sys.exit(main())
