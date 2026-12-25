#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The tests on the PC, all at once (Linux or WSL, with clang 18; on Windows it calls WSL by itself):

    python3 tests/run.py [--changed] [--long] [TEST...]

Builds the real sources of the PS5 and of the headset for this computer, with the address and undefined-behaviour
sanitizers, and runs each test in a folder and, where it can, in a network of its own.

--changed skips what already passed exactly as it is now: the same program and the same files.
--long    before a version: 200 thousand random packets with a new seed instead of 20 thousand with the same one,
          and the network three times.
SANITIZE=thread looks for data races instead.
"""
import argparse
import os
import random
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "ps5/service")]
sys.dont_write_bytecode = True

if os.name == "nt":
    env = os.environ | {"WSLENV": ":".join(filter(None, (os.environ.get("WSLENV"), "SANITIZE")))}
    sys.exit(subprocess.run(["wsl", "python3", "tests/run.py", *sys.argv[1:]], cwd=ROOT, env=env).returncode)

from objects import Failed, Objects, cache_folder, digest_of, work_folder  # noqa: E402

THREAD = os.environ.get("SANITIZE") == "thread"
CHECKS = ["-g", "-O1", "-fsanitize=thread"] if THREAD else \
    ["-g", "-O1", "-fsanitize=address,undefined,float-cast-overflow", "-fno-sanitize=alignment", "-fno-sanitize-recover=all"]
FLAGS = [*CHECKS, "-mavx2", "-Wall", "-Wextra", "-Ips5/libraries", "-Iprotocol", "-DOTHERVISOR_HOST",
         '-DSTREAM_FOLDER="data"']  # in the folder where each test runs
KERNEL = ["-Wno-incompatible-library-redeclaration"]
WORK = work_folder("tests-thread" if THREAD else "tests")
LOOSE = ["-no-pie", "-Wl,--unresolved-symbols=ignore-all"]  # for sources that name what the test never calls

# Objects: name -> (source, options of its own)
PS5 = "ps5/libraries/"
OBJECTS = {
    "net": (PS5 + "stream_net.c", ["-Dsendto=host_sendto"]),
    **{name: (f"{PS5}stream_{name}.c", []) for name in ("pose", "pad", "sound", "config", "image")},
    "common": (PS5 + "common.c", []),
    "host": ("tests/host.c", KERNEL),
    "client": ("quest/src/client.cpp", []),
    # stream_cycle.c includes stream_main.c, which has its own of what host.c stands in for
    "host_cycle": ("tests/host.c", [*KERNEL, "-Dvenc_size=host_venc_size", "-Dstream_status=host_status",
                                    "-Dstream_fps=host_fps", "-Dnet_may_call=host_may_call", "-Dstream_mark=host_mark"]),
    # the real stream_os.c in place of what host.c imitates
    "host_memory": ("tests/host.c", [*KERNEL, "-Dos_read_file=host_read_file", "-Dos_write_file=host_write_file",
                                     "-Dos_unix_time=host_unix_time", "-Dos_thread=host_thread"]),
    # the clock of the test itself, which jumps over each pause
    "host_clock": ("tests/host.c", [*KERNEL, "-DsceKernelUsleep=host_usleep", "-DsceKernelGetProcessTime=host_time"]),
    # NaN in the buttons is already checked by buttons.c; in packets it would hide the rest
    "pad_loose": (PS5 + "stream_pad.c", ["-fno-sanitize=float-cast-overflow"]),
    "t_pose": ("tests/pose.c", []), "t_buttons": ("tests/buttons.c", []), "t_handoff": ("tests/handoff.c", []),
    "t_cycle": ("tests/stream_cycle.c", KERNEL), "t_hooks": ("tests/hooks.c", [*KERNEL, "-fno-pie", f"-I{WORK}/nids"]),
    "t_hmd2": ("tests/hmd2.c", []), "t_config": ("tests/config.c", [*KERNEL, "-fno-pie"]),
    "t_sound": ("tests/sound.c", [*KERNEL, "-fno-pie"]), "t_memory": ("tests/memory.c", KERNEL),
    "t_encoder": ("tests/encoder.c", ["-Dvenc_size=own_venc_size"]), "t_bitrate": ("tests/bitrate.c", ["-Dsendto=host_sendto"]),
    "t_packets_ps5": ("tests/packets_ps5.c", KERNEL), "t_packets_headset": ("tests/packets_headset.cpp", []),
    "t_net_drop": ("tests/net_drop.c", KERNEL),
    "t_network": ("tests/network.cpp", []), "t_simulators": ("tests/simulators.cpp", []),
    "t_jitter": ("tests/jitter.cpp", []), "t_tv": ("tests/tv.c", []), "t_image": ("tests/image.c", []),
    "t_lens": ("tests/lens.c", []), "t_menu": ("tests/menu.cpp", []), "t_over": ("tests/over.c", []),
    "t_numbers": ("tests/numbers.cpp", []),
    "t_waiting": ("tests/waiting.cpp", []),
    "t_polish": ("tests/polish.cpp", ["-std=c++20"]),
}


class Test:
    """program: its objects. run: what to call, else the program itself. files: what else decides the result.
    cost: threads it keeps busy. network: uses the ports of the protocol, or fixed ones."""

    def __init__(self, *objects, link=(), run=None, files=(), cost=1, network=False, prepare=None):
        self.objects, self.link, self.run, self.files = objects, list(link), run, files
        self.cost, self.network, self.prepare = cost, network, prepare


def python(*args):
    return lambda program, own: [sys.executable, *(str(ROOT / a) if str(a).endswith(".py") else a for a in args)]


def simulator(which):
    return lambda program, own: [sys.executable, str(ROOT / "tests/simulators.py"), str(program), ".", which,
                                 *(["network"] if own else [])]


def network(part):
    return lambda program, own: ["bash", "-c", 'for i in $(seq "${TIMES:-1}"); do "$0" "$1" || exit 1; done', str(program), part]


NETWORK = ("t_network", "net", "pose", "pad", "sound", "config", "common", "host", "client")
INSTALLER = ("othervisor.py", "installer/devices.py", "tests/installer.py")
SIMULATORS = ("tests/simulators.py", "tools/simulators/fake_ps5.py", "tools/simulators/fake_headset.py")
SIMULATED = ("t_simulators", "net", "pose", "pad", "sound", "config", "common", "host", "client")


def make_nids():
    import importlib.util
    import re
    spec = importlib.util.spec_from_file_location("libraries", ROOT / PS5 / "build.py")
    libraries = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(libraries)
    names = re.findall(r"^ +(?:HOOK|OPTIONAL|KNOWN)\((\w+)\)", (ROOT / PS5 / "hooks.c").read_text(), re.M)
    (WORK / "nids").mkdir(exist_ok=True)
    (WORK / "nids/nids.h").write_text("".join(f'#define NID_{n} "{libraries.nid(n)}"\n' for n in names))


def make_service():
    """The service for this computer, with its files in WORK/web."""
    done = subprocess.run([sys.executable, "ps5/service/build.py", "--host", str(WORK / "service"), str(WORK / "web")],
                          cwd=ROOT, capture_output=True, text=True)
    if done.returncode:
        raise Failed(done.stdout + done.stderr)
    return WORK / "service"


_tls_lock = threading.Lock()


def make_service_fuzz():
    """Minimal embedded.h plus Mbed TLS for service_fuzz.c (settings.c + https.c)."""
    import build
    fuzz = WORK / "fuzz"
    fuzz.mkdir(exist_ok=True)
    (fuzz / "embedded.h").write_text(
        'static const unsigned char authorities_pem[] = "";\n'
        'static const unsigned authorities_pem_size = 1;\n'
    )
    with _tls_lock:
        include, objects = build.tls_objects("clang-18", ["-g"], "host")
    OBJECTS["t_service_fuzz"] = ("tests/service_fuzz.c", [*KERNEL, f"-I{include}", f"-I{fuzz}", "-D_GNU_SOURCE"])
    TESTS["service_fuzz"].link = objects


def make_update():
    """update.c with keys of this computer, only for this test, and Mbed TLS as the service uses it."""
    import build
    keys = WORK / "keys"
    keys.mkdir(exist_ok=True)
    for name in ("main", "reserve", "other"):
        if not (keys / f"{name}.pub").exists():
            for args in (("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", keys / f"{name}.pem"),
                         ("ec", "-in", keys / f"{name}.pem", "-pubout", "-out", keys / f"{name}.pub")):
                subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True)
    (keys / "both.pub").write_text((keys / "main.pub").read_text() + (keys / "reserve.pub").read_text())
    (keys / "update_keys.h").write_text(build.keys_header(build.update_keys(keys / "both.pub")))
    with _tls_lock:
        include, objects = build.tls_objects("clang-18", ["-g"], "host")
    OBJECTS["t_update"] = ("tests/update.c", [*KERNEL, f"-I{include}", f"-I{keys}", "-D_GNU_SOURCE",
                                              '-DOTHERVISOR_VERSION="0.2.2"', '-DOTHERVISOR_APP="0.2.1"'])
    TESTS["update"].link = objects


TESTS = {
    "pose": Test("t_pose", "pose", "config", "common", "host"),
    "buttons": Test("t_buttons", "pose", "pad", "config", "common", "host"),
    "handoff": Test("t_handoff", "pose", "pad", "config", "common", "host", cost=4),
    "cycle": Test("t_cycle", "config", "common", "host_cycle"),
    "hooks": Test("t_hooks", "common", "host", link=LOOSE, prepare=make_nids),
    "hmd2": Test("t_hmd2", "common", "host"),
    "config": Test("t_config", "config", "common", "host", link=LOOSE),
    "sound": Test("t_sound", "config", "common", "host", link=LOOSE),
    "memory": Test("t_memory", "common", "host_memory"),
    "encoder": Test("t_encoder", "config", "common", "host_clock"),
    "bitrate": Test("t_bitrate", "pose", "pad", "config", "common", "host"),
    "packets_ps5": Test("t_packets_ps5", "pose", "pad_loose", "config", "common", "host"),
    "packets_headset": Test("t_packets_headset"),
    "net_drop": Test("t_net_drop", "pose", "pad", "config", "common", "host", cost=2),
    "service_fuzz": Test("t_service_fuzz", "config", "common", "host", prepare=make_service_fuzz),
    "network_video": Test(*NETWORK, run=network("video"), network=True, cost=2),
    "network_rest": Test(*NETWORK, run=network("rest"), network=True, cost=2),
    "simulators_app": Test(*SIMULATED, run=simulator("app"), files=SIMULATORS, network=True, cost=2),
    "simulators_ps5": Test(*SIMULATED, run=simulator("ps5"), files=SIMULATORS, network=True, cost=2),
    "simulators_alone": Test(*SIMULATED, run=simulator("alone"), files=SIMULATORS, network=True),
    "jitter": Test("t_jitter"),
    "tv": Test("t_tv", "image", "config", "common", "host"),
    "image": Test("t_image", "image", "common", "host"),
    "lens": Test("t_lens"),
    "menu": Test("t_menu"),
    "numbers": Test("t_numbers"),
    "waiting": Test("t_waiting"),
    "polish": Test("t_polish"),
    "over": Test("t_over", "image", "common", "host"),
    "web": Test(run=lambda program, own: [sys.executable, str(ROOT / "tests/service_web.py"), str(WORK / "service"),
                                          str(WORK / "web")], files=("tests/service_web.py",), network=True, prepare=make_service),
    "update": Test("t_update", "common", "host", run=lambda program, own: [str(program), str(WORK / "keys")],
                   files=("tools/package.py", "ps5/service/update_keys.pub"), network=True, prepare=make_update),
    "installer": Test(run=python("tests/installer.py"), files=(*INSTALLER, "ps5/libraries/common.c", "ps5/libraries/build.py")),
    "installer_ui": Test(run=python("tests/installer_ui.py"), files=(
        *INSTALLER, "tests/installer_ui.py", "installer/ui.py", "installer/page.html", "brand/brand.py",
        "locales/en.json", "locales/pt-BR.json", "locales/es.json")),
    "translations": Test(run=python("tests/translations.py"),
                         files=("tests/translations.py", "locales/en.json", "locales/pt-BR.json", "locales/es.json")),
}
GROUPS = {"network": ("network_video", "network_rest"), "packets": ("packets_ps5", "packets_headset"),
          "simulators": ("simulators_app", "simulators_ps5", "simulators_alone")}
GROUPS["timed"] = (*GROUPS["network"], *GROUPS["simulators"])  # what CI gives a machine of its own
GROUPS["others"] = tuple(name for name in TESTS if name not in GROUPS["timed"])
OWN_NETWORK = """ip link set lo up && ip link add d0 type dummy && ip addr add 10.77.0.1/24 brd + dev d0 &&
ip link set d0 up && ip route add default dev d0 && exec "$@" """


def own_network():
    """Whether each test can have its own network: the ports are free and the broadcast stays inside."""
    return subprocess.run(["unshare", "-rn", "bash", "-c", OWN_NETWORK, "-", "true"], capture_output=True).returncode == 0


def build(names):
    """The program of each test, compiled and linked; what fails to build ends everything."""
    objects = Objects()
    with ThreadPoolExecutor() as pool:
        list(pool.map(lambda name: TESTS[name].prepare and TESTS[name].prepare(), names))
    wanted = list(dict.fromkeys(name for test in names for name in TESTS[test].objects))

    def job(name):
        source, options = OBJECTS[name]
        plus = source.endswith(".cpp")
        return ("clang++-18" if plus else "clang-18",
                [*FLAGS, *(["-std=c++17", "-Wno-keyword-macro"] if plus else []), *options], source, WORK / f"{name}.o")

    made = dict(zip(wanted, objects.compile_all([job(name) for name in wanted])))

    def link(name):
        test = TESTS[name]
        if not test.objects:
            return WORK / "service" if name == "web" else None
        parts = [str(made[one]) for one in test.objects]
        key = digest_of(*(made[one] for one in test.objects), *map(str, test.link), *CHECKS)
        program = WORK / f"{test.objects[0][2:]}-{key[:16]}"
        if not program.exists():
            for old in WORK.glob(f"{test.objects[0][2:]}-" + "?" * 16):
                old.unlink(missing_ok=True)
            partial = program.with_suffix(f".{name}")
            done = subprocess.run(["clang++-18", *CHECKS, *parts, *map(str, test.link), "-lpthread", "-lm", "-o", str(partial)],
                                  capture_output=True, text=True, cwd=ROOT)
            if done.returncode:
                raise Failed(f"{name} does not link\n{done.stderr[-4000:]}")
            partial.rename(program)
        return program

    with ThreadPoolExecutor() as pool:
        same = {TESTS[name].objects or name: name for name in names}  # several tests may share a program
        linked = dict(zip(same, pool.map(link, same.values())))
        programs = {name: linked[TESTS[name].objects or name] for name in names}
    objects.clean()
    return programs


class Threads:
    """So many at once and no more: what measures time must not wait for a processor."""

    def __init__(self, count):
        self.left, self.total, self.changed = count, count, threading.Condition()

    def take(self, cost):
        cost = min(cost, self.total)
        with self.changed:
            self.changed.wait_for(lambda: self.left >= cost)
            self.left -= cost
        return cost

    def give(self, cost):
        with self.changed:
            self.left += cost
            self.changed.notify_all()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tests", nargs="*", metavar="TEST", help=f"all by default: {' '.join(TESTS)}; or a group: {' '.join(GROUPS)}")
    parser.add_argument("--changed", action="store_true", help="skip what already passed as it is now")
    parser.add_argument("--long", action="store_true", help="more and different random input, before a version")
    parser.add_argument("--timeout", type=float, default=120, help="seconds a test may take")
    args = parser.parse_args()
    names = [one for name in args.tests or TESTS for one in GROUPS.get(name, (name,))]
    for name in names:
        if name not in TESTS:
            parser.error(f"unknown test: {name} (there are: {' '.join(TESTS)})")

    started = time.monotonic()
    lock = open(WORK / "lock", "w")  # one round at a time in this folder
    import fcntl
    fcntl.flock(lock, fcntl.LOCK_EX)
    try:
        programs = build(names)
    except Failed as error:
        print(error)
        return 1
    built = time.monotonic() - started

    own = own_network()
    seed = random.randrange(1, 1 << 30) if args.long else 0
    env = os.environ | {"PYTHONDONTWRITEBYTECODE": "1", "OTHERVISOR_ROOT": str(ROOT)}
    if args.long:
        env |= {"OTHERVISOR_RANDOM": str(seed), "TIMES": "3"}
        print(f"random seed {seed}")
    passed = cache_folder() / "passed"
    passed.mkdir(parents=True, exist_ok=True)
    threads, alone, results = Threads(max(4, os.cpu_count() or 4)), threading.Lock(), {}

    def key(name):
        test = TESTS[name]
        program = programs[name]
        return passed / digest_of(name, THREAD, args.long, own, *([program] if program else []), Path(__file__).resolve(),
                                  *(ROOT / file for file in test.files))

    def one(name):
        test, mark = TESTS[name], key(name)
        if args.changed and mark.exists():
            results[name] = (True, 0, "passed before, nothing changed")
            return
        folder = WORK / "run" / name
        cost = threads.take(test.cost)
        shared = test.network and not own
        if shared:
            alone.acquire()
        begun = time.monotonic()
        try:
            shutil.rmtree(folder, ignore_errors=True)
            (folder / "data").mkdir(parents=True)
            command = test.run(programs[name], own) if test.run else [str(programs[name])]
            if test.network and own:
                command = ["unshare", "-rn", "bash", "-c", OWN_NETWORK, "-", *command]
            done = subprocess.run(command, cwd=folder, env=env, capture_output=True, text=True, errors="replace",
                                  timeout=args.timeout, stdin=subprocess.DEVNULL)
            good, text = done.returncode == 0, done.stdout + done.stderr
            if not good:
                text += f"\nended with {done.returncode}"
        except subprocess.TimeoutExpired as late:
            good, text = False, f"{(late.stdout or b'').decode(errors='replace')}\nstopped after {args.timeout:.0f} s"
        finally:
            if shared:
                alone.release()
            threads.give(cost)
        took = time.monotonic() - begun
        results[name] = (good, took, text)
        if good:
            mark.touch()
            print(f"ok     {name:17}{took:5.1f} s", flush=True)
        else:
            print(f"FAILED {name:17}{took:5.1f} s\n" + "\n".join("    " + line for line in text.strip().splitlines()[-60:]), flush=True)

    # the ones that take a processor for themselves first, and the longest among them
    order = sorted(names, key=lambda name: (-TESTS[name].cost, not TESTS[name].network))
    with ThreadPoolExecutor(len(order)) as pool:
        list(pool.map(one, order))
    failed = [name for name in names if not results[name][0]]
    skipped = sum(took == 0 for _, took, _ in results.values())
    print(f"{len(names) - len(failed)} of {len(names)} passed"
          + (f", {skipped} of them before" if skipped else "")
          + f"; built in {built:.1f} s, all in {time.monotonic() - started:.1f} s"
          + ("" if own else "; no network of our own: one network test at a time, broadcast not tested"))
    if failed:
        print("FAILED: " + " ".join(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
