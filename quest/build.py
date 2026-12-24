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

--desktop OUTPUT builds it for this computer instead (Linux or WSL, with clang-18), to open in a window: the same
sources over quest/desktop. tools/bench/pc.py puts the rest around it.
"""

import argparse
import io
import json
import os
import secrets
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / "quest"
sys.path[:0] = [str(ROOT / "brand"), str(ROOT / "tools")]
from brand import cpp, icon, languages  # noqa: E402
from download import fetch  # noqa: E402
from objects import Objects, Stamp, digest_of, keep_symbols, work_folder  # noqa: E402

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
        with zipfile.ZipFile(io.BytesIO(fetch(OPENXR_URL, OPENXR_SHA256))) as aar:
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
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True, errors="replace",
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


def desktop(target):
    """The app for Linux. Of the NDK, only the headers."""
    ndk, openxr, out = newest("ndk", "28."), openxr_loader(), work_folder("quest-desktop")
    out.mkdir(parents=True, exist_ok=True)
    (out / "texts.hpp").write_text(texts(), encoding="utf-8", newline="\n")
    (out / "colors.hpp").write_text(cpp(), encoding="utf-8", newline="\n")
    headers = Stamp(out / "headers", ndk.name)
    if not headers.fresh():
        system = next(ndk.glob("toolchains/llvm/prebuilt/*/sysroot/usr/include"))
        for name in ("EGL", "GLES2", "GLES3", "KHR", "aaudio", "android", "media", "jni.h", "sys/system_properties.h"):
            (out / "include" / name).parent.mkdir(parents=True, exist_ok=True)
            (shutil.copytree if (system / name).is_dir() else shutil.copy2)(
                system / name, out / "include" / name, **({"dirs_exist_ok": True} if (system / name).is_dir() else {}))
        shutil.copy2(ndk / "sources/android/native_app_glue/android_native_app_glue.h", out / "include")
        shutil.copytree(openxr / "prefab/modules/headers/include", out / "include", dirs_exist_ok=True)
        headers.write()
    flags = ["-std=c++20", "-O2", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
             "-Wno-nullability-completeness", "-Wno-availability", f'-DOTHERVISOR_VERSION="{VERSION}"', f"-I{out}",
             "-isystem", str(out / "include"), "-include", "quest/desktop/prefix.hpp"]
    sources = [path for path in sorted((HERE / "src").glob("*.cpp")) if path.name != "android.cpp"]
    objects = Objects()
    made = objects.compile_all([("clang++-18", flags, path.relative_to(ROOT), out / f"{path.parent.name}-{path.stem}.o")
                                for path in [*sources, *sorted((HERE / "desktop").glob("*.cpp"))]])
    libraries = [next((Path(folder) / name for folder in ("/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu", "/usr/lib64", "/usr/lib")
                       if (Path(folder) / name).exists()), None) for name in ("libEGL.so.1", "libGLESv2.so.2")]
    if None in libraries:
        raise SystemExit("libEGL.so.1 and libGLESv2.so.2 are needed: libegl1 and libgles2")
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    run("clang++-18", "-g", "-rdynamic", *made, *libraries, "-lpthread", "-ldl", "-o", target)
    objects.clean()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--desktop", metavar="OUTPUT", help="for this computer, in a window")
    args = parser.parse_args()
    if args.desktop:
        return desktop(args.desktop)
    jdk, openxr = java_home(), openxr_loader()
    os.environ["JAVA_HOME"] = str(jdk)  # for apksigner and aapt2
    ndk, tools = newest("ndk", "28."), newest("build-tools", "")
    platform = newest("platforms", "android-")
    clang = ndk / f"toolchains/llvm/prebuilt/{HOST}/bin/clang++{EXE}"
    glue = ndk / "sources/android/native_app_glue"
    loader = openxr / "jni/arm64-v8a/libopenxr_loader.so"
    if not loader.exists():
        raise SystemExit(f"the OpenXR loader is missing from {openxr}")
    out = work_folder("quest")
    libs = out / "lib/arm64-v8a"
    libs.mkdir(parents=True, exist_ok=True)
    (out / "texts.hpp").write_text(texts(), encoding="utf-8", newline="\n")
    (out / "colors.hpp").write_text(cpp(), encoding="utf-8", newline="\n")

    flags = ["--target=aarch64-linux-android29", "-O2", "-g", "-fPIC", "-fvisibility=hidden",
             "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
             f'-DOTHERVISOR_VERSION="{VERSION}"', f"-ffile-prefix-map={ROOT}=.", f"-ffile-prefix-map={ndk}=ndk",  # no paths of this computer
             f"-I{out}", f"-I{glue}", f"-I{openxr / 'prefab/modules/headers/include'}"]
    sources = [*sorted((HERE / "src").glob("*.cpp")), glue / "android_native_app_glue.c"]
    objects = Objects()
    made = objects.compile_all([
        (clang, [*flags, *(["-x", "c"] if path.suffix == ".c" else ["-std=c++20"])],
         path.relative_to(ROOT) if path.is_relative_to(ROOT) else path, out / f"{path.stem}.o") for path in sources])

    key, password = signing_key(jdk)
    drawn = Stamp(out / "icon.stamp", digest_of(ROOT / "brand/brand.py"), out / "res/drawable-nodpi/icon.png")
    if not drawn.fresh():  # it takes seconds to draw
        icon(out / "res/drawable-nodpi/icon.png")
        drawn.write()
    java, final = HERE / "src/Updater.java", ROOT / "dist/Othervisor.apk"
    # The same sources, signed with the same key, are the same app: no need to put it together again.
    build_id = digest_of(*made, java, loader, out / "res/drawable-nodpi/icon.png", HERE / "AndroidManifest.xml",
                         ROOT / "brand/Onest.ttf", *(ROOT / name for name in LICENSES), key, VERSION,
                         Path(__file__).resolve(), tools.name, platform.name, ndk.name)[:12]
    stamp = Stamp(out / "stamp", build_id, final) if final.exists() else None
    if stamp and stamp.fresh():
        print(f"{final}: build {build_id}, nothing changed")
        return
    unstripped = out / "libothervisor.so"
    libraries = ("android", "log", "EGL", "GLESv3", "mediandk", "aaudio", "jnigraphics")
    run(clang, flags[0], "-shared", "-static-libstdc++", "-Wl,--no-undefined",
        "-Wl,-soname,libothervisor.so", "-Wl,-z,max-page-size=16384", "-u", "ANativeActivity_onCreate",
        *made, loader, *(f"-l{name}" for name in libraries), "-o", unstripped)
    run(clang.with_name(f"llvm-strip{EXE}"), unstripped, "-o", libs / "libothervisor.so")
    shutil.copy2(loader, libs)

    classes, dex = out / "classes", out / "classes.dex"
    translated = Stamp(out / "java", digest_of(java, tools.name, platform.name), dex)
    if not translated.fresh():
        shutil.rmtree(classes, ignore_errors=True)
        run(jdk / f"bin/javac{EXE}", "-Xlint:-options", "-source", "8", "-target", "8", "-bootclasspath",
            platform / "android.jar", "-d", classes, java)
        run(jdk / f"bin/java{EXE}", "-cp", tools / "lib/d8.jar", "com.android.tools.r8.D8", "--release", "--min-api", "29",
            "--lib", platform / "android.jar", "--output", out, *sorted(classes.rglob("*.class")))
        translated.write()

    run(tools / f"aapt2{EXE}", "compile", "--dir", out / "res", "-o", out / "res.zip")
    shutil.rmtree(out / "assets", ignore_errors=True)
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
        apk.write(dex, "classes.dex")
    aligned = out / "aligned.apk"
    run(tools / f"zipalign{EXE}", "-f", "-p", "4", package, aligned)
    final.parent.mkdir(exist_ok=True)
    run(tools / f"apksigner{BAT}", "sign", "--v4-signing-enabled", "false", "--ks", key,
        "--ks-pass", f"env:{PASSWORD}", "--out", final, aligned, env=password)
    run(tools / f"apksigner{BAT}", "verify", final)
    keep_symbols("libothervisor.so", build_id, unstripped)
    Stamp(out / "stamp", build_id, final).write()
    objects.clean()
    print(f"{final}: {final.stat().st_size >> 10} KiB, build {build_id}")


if __name__ == "__main__":
    sys.exit(main())
