#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the fake libraries (libSceHmd2, libSceVrTracker2 and libSceVrSetupDialog) and
libOthervisorStream, which is only used when /data/othervisor/config.ini exists.

Runs on Linux/WSL:  python3 ps5/libraries/build.py [--check plugin.elf ...]

The link method (SCE metadata, .hash by full name and fself) comes from ampr_emu, by drakmor
(GPL-3.0-or-later, https://github.com/drakmor/ampr_emu), generalised here for any module with
several exported libraries. make_fself.py, prx.script and crt/ are copies from the same project.
"""

import argparse
import base64
import hashlib
import os
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SOURCES = Path(__file__).resolve().parent
ROOT = SOURCES.parents[1]
LINK = ROOT / "ps5/link"
sys.path[:0] = [str(LINK), str(ROOT / "tools")]
from objects import Objects, Stamp, digest_of, keep_symbols, work_folder  # noqa: E402
from prxinfo import IDS, Prx  # noqa: E402

INSTALLER_MARK = b"Othervisor: %s loaded in %s"  # MARK in othervisor.py
SDK = Path(os.environ.get("OTHERVISOR_SDK",Path.home() / "ps5-payload-sdk-0.43"))
CLANG = SDK / "bin/prospero-clang"
FSELF_VERSION = "0x02000001"
FIRST_LIB_ID = 3

MODULES = {
    "libSceHmd2": {
        "source": "hmd2.c",
        "extra": ["hooks.c", "stream_link.c", "stream_config.c"],
        "defaults": [
            (r"^sceHmd2Reprojection", "vr_default_reprojection"),
            (r"^sceHmd2Gaze", "vr_default_gaze"),
        ],
        # No known name, but they only exist for the picture output.
        "lib_defaults": [(r"Reprojection", "vr_default_reprojection")],
    },
    "libSceVrTracker2": {"source": "vrtracker2.c", "defaults": [], "lib_defaults": []},
    "libSceVrSetupDialog": {"source": "vrsetupdialog.c", "defaults": [], "lib_defaults": []},
    "libOthervisorStream": {
        "source": "stream_main.c",
        "extra": ["stream_gpu.c", "stream_image.c", "stream_net.c", "stream_os.c", "stream_pad.c",
                  "stream_pose.c", "stream_record.c", "stream_sound.c", "stream_tv.c", "stream_venc.c"],
        "shaders": {"stream_nv12.cl": "nv12", "stream_tv.cl": "tv", "stream_lens.cl": "lens"},
        "defaults": [],
        "lib_defaults": [],
        "imports": {
            "libSceResourceArbitrator": {
                "sceResourceArbitratorChangeState", "sceResourceArbitratorClearCallback",
                "sceResourceArbitratorSetCallback",
            },
            "libSceVideoOut": {
                "sceVideoOutIsFlipPending", "sceVideoOutOpen", "sceVideoOutRegisterBuffers2",
                "sceVideoOutSubmitFlip", "sceVideoOutUnregisterBuffers",
            },
            "libSceVenc": {
                "sceVencCreateEncoder", "sceVencDeleteEncoder", "sceVencGetCoded",
                "sceVencGetConfig", "sceVencMapMemory", "sceVencQueryHeader",
                "sceVencQueryMemorySize", "sceVencQueryPreset", "sceVencSetConfig",
                "sceVencSetDecodedFrame", "sceVencStartEncode", "sceVencStopEncode",
                "sceVencUnmapMemory",
            },
        },
    },
}

LIBC_IMPORTS = {"__cxa_finalize", "Need_sceLibcInternal"}
KERNEL_IMPORTS = {
    "getpid", "sceKernelAddUserEventEdge", "sceKernelClose", "sceKernelDebugOutText",
    "sceKernelDeleteUserEvent", "sceKernelDlsym", "sceKernelGetdents", "sceKernelGetEventFilter",
    "sceKernelGetModuleInfo", "sceKernelGetModuleList", "sceKernelGetProcParam", "sceKernelGetProcessTime", "sceKernelMprotect", "sceKernelOpen",
    "sceKernelPread", "sceKernelRead", "sceKernelSendNotificationRequest",
    "sceKernelTriggerUserEvent", "sceKernelUsleep", "sceKernelWrite", "scePthreadCreate",
    "scePthreadGetthreadid", "scePthreadJoin",
    # streaming
    "bind", "close", "connect", "getsockname", "recvfrom", "sendto", "setsockopt", "socket",
    "sceKernelAllocateDirectMemory", "sceKernelCreateSema", "sceKernelGetDirectMemorySize",
    "sceKernelGetFsSandboxRandomWord", "sceKernelGettimeofday", "sceKernelLoadStartModule",
    "sceKernelMapDirectMemory", "sceKernelMtypeprotect", "sceKernelMunmap",
    "sceKernelVirtualQuery", "sceKernelAvailableDirectMemorySize", "sceKernelReleaseDirectMemory",
    "sceKernelSignalSema", "sceKernelWaitSema",
}
CRT_SYMBOLS = {
    "module_start", "module_stop", "__CTOR_LIST__", "__CTOR_END__", "__DTOR_LIST__",
    "__DTOR_END__", "__start__Zpreinit_array", "__stop__Zpreinit_array",
}

CFLAGS = [
    "-std=c11", "-O2", "-fPIC", "-fplt", "-ffreestanding", "-fno-builtin",
    "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
    "-fvisibility=hidden", "-Wall", "-Wextra", "-g",
    f"-ffile-prefix-map={ROOT}=.",  # no paths of this computer
]
OBJECTS = Objects()
SHARED = ("common.c", "trampoline.S")  # in every module


def run(*args):
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f"failed: {' '.join(map(str, args))[:400]}\n{done.stdout}{done.stderr}")
    if done.stderr.strip():
        print(done.stderr.strip())
    return done.stdout


def find_tool(name):
    for folder in (SDK / "bin", Path("/usr/lib/llvm-18/bin"), Path("/usr/bin")):
        for candidate in (folder / name, folder / f"{name}-18"):
            if candidate.exists():
                return candidate
    raise SystemExit(f"{name} not found")


def nid(name):
    salt = bytes.fromhex("518D64A635DED8C1E6B039B1C3E55230")
    value = hashlib.sha1(name.encode() + salt).digest()[:8][::-1]
    return base64.b64encode(value, altchars=b"+-").rstrip(b"=").decode()


def elf_hash(text):
    value = 0
    for byte in text.encode():
        value = ((value << 4) + byte) & 0xFFFFFFFF
        value ^= (value >> 24) & 0xF0
    return value & 0x0FFFFFFF


def load_exports(module):
    """{library: [(nid, name or None)]}, with the main library first."""
    libs = {module: []}
    for line in (LINK / "exports.tsv").read_text().splitlines():
        if not line.startswith(module):
            continue
        lib, ident, name = line.split("\t")
        if name != "-" and nid(name) != ident:
            raise SystemExit(f"NID does not match:{name} {ident}")
        libs.setdefault(lib, []).append((ident, None if name == "-" else name))
    return libs


def pick_impl(config, lib, name, implemented):
    if name in implemented:
        return f"impl_{name}"
    for pattern, target in config["defaults"]:
        if name and re.search(pattern, name):
            return target
    for pattern, target in config["lib_defaults"]:
        if re.search(pattern, lib):
            return target
    return "vr_default_general"


def exports_asm(libs, config, implemented, first_lib):
    text, data, strings = [".text"], ['.section .data,"aw",@progbits', ".balign 8"], {}

    def string(value):
        return strings.setdefault(value, f".Ls{len(strings)}")

    names = []
    for index, (lib, items) in enumerate(libs.items()):
        for ident, name in items:
            symbol = f"{ident}#{IDS[first_lib + index]}#A"
            entry = f".Le{len(names)}"
            names.append(symbol)
            text += [
                f'.globl "{symbol}"', f'.type "{symbol}", @function', ".balign 16",
                f'"{symbol}":', f"    leaq {entry}(%rip), %r11", "    jmp vr_trampoline",
                f'.size "{symbol}", .-"{symbol}"',
            ]
            impl = pick_impl(config, lib, name, implemented)
            is_default = int(impl.startswith("vr_default_"))
            data += [f"{entry}:", f"    .quad {string(name or ident)}, {string(lib)}, {impl}", f"    .long 0, {is_default}"]
    rodata = [".section .rodata"] + [f'{label}: .asciz "{v}"' for v, label in strings.items()]
    tail = ['.section .note.GNU-stack,"",@progbits', ""]
    return "\n".join(text + data + rodata + tail), names


def stub_asm(symbols):
    lines = [".text"]
    for symbol in symbols:
        lines += [f'.globl "{symbol}"', f'.type "{symbol}", @function', f'"{symbol}": ret',
                  f'.size "{symbol}", 1']
    return "\n".join(lines + ['.section .note.GNU-stack,"",@progbits', ""])


def marker_asm(names):
    """Symbols that only exist to get these strings into .dynstr."""
    lines = [".data"]
    for name in names:
        lines += [f'.globl "{name}"', f'.protected "{name}"', f'.type "{name}", @object',
                  f'"{name}": .byte 0', f'.size "{name}", 1']
    return "\n".join(lines + ['.section .note.GNU-stack,"",@progbits', ""])


def shader_header(source, name, out):
    """Compiles the shader and keeps its code and registers in a .h."""
    flags = ("-target", "amdgcn-amd-amdhsa", "-mcpu=gfx1013", "-O3", "-nogpulib",
             "-cl-std=CL2.0", "-mcode-object-version=5")
    run("/usr/lib/llvm-18/bin/clang", *flags, "-c", source, "-o", out / f"{name}.o")
    run(find_tool("ld.lld"), "-shared", out / f"{name}.o", "-o", out / f"{name}.elf")
    data = (out / f"{name}.elf").read_bytes()
    sections = section_table(data)
    at, size = sections[".text"]
    code = data[at:at + size]
    code += struct.pack("<I", 0xBF9F0000) * (-len(code) // 4 % 64 + 64)  # s_code_end
    descriptor, _ = sections[".rodata"]
    scratch = struct.unpack_from("<I", data, descriptor + 4)[0]
    rsrc3, rsrc1, rsrc2, properties = struct.unpack_from("<IIIH", data, descriptor + 0x2C)
    # Only the arguments pointer may come in registers; 1 = private_segment_buffer etc.
    allowed = 1 << 0 | 1 << 3 | 1 << 10
    if scratch or properties & ~allowed or not properties & 1 << 3:
        raise SystemExit(f"{source.name}: unexpected descriptor{scratch} 0x{properties:x}")
    words = struct.unpack(f"<{len(code) // 4}I", code)
    lines = [", ".join(f"0x{w:08x}" for w in words[i:i + 8]) for i in range(0, len(words), 8)]
    (out / f"{source.stem}_code.h").write_text(
        f"#define {name.upper()}_RSRC1 0x{rsrc1:x}u\n#define {name.upper()}_RSRC2 0x{rsrc2:x}u\n"
        f"#define {name.upper()}_RSRC3 0x{rsrc3:x}u\n"
        f"#define {name.upper()}_ARGS_SGPR {4 if properties & 1 else 0}\n"
        f"static const uint32_t {name}_code[] = {{\n    " + ",\n    ".join(lines) + "\n};\n")


def link_script(lib_count, extra_imports):
    text = (LINK / "prx.script").read_text()
    for name, value in (("PT_SCE_MODULEPARAM", "0x61000002"), ("PT_SCE_COMMENT", "0x6fffff00"),
                        ("PT_SCE_LIBVERSION", "0x6fffff01")):
        assert text.count(name) == 1, name
        text = text.replace(name, value)
    entries = [
        (0x61000045, 0x0001010100000000), (0x61000049, 0x0000000100000000), (0x61000019, 9),
        (0x61000045, 0x0002010100000000), (0x61000049, 0x0001000100000000),
        (0x61000019, 0x0001000000000009),
    ]
    for ident in range(FIRST_LIB_ID, FIRST_LIB_ID + extra_imports):
        entries += [(0x61000045, ident << 48 | 0x10100000000), (0x61000049, ident << 48 | 1 << 32),
                    (0x61000019, ident << 48 | 9)]
    entries += [
        (0x61000043, 0x0000010100000000), (0x61000011, 0), (0x61000041, 0),
    ]
    first_lib = FIRST_LIB_ID + extra_imports
    for ident in range(first_lib, first_lib + lib_count):
        entries += [(0x61000047, ident << 48 | 1 << 32), (0x61000017, ident << 48 | 1)]
    lines = [f"        QUAD (0x{t:x}); QUAD (0x{v:x})" for t, v in entries]
    lines += ["        QUAD (0x6100003f); QUAD (SIZEOF (.dynsym))",
              "        QUAD (0x6100003d); QUAD (SIZEOF (.hash))", "        *(.dynamic)"]
    rule = "        *(.dynamic)"
    assert text.count(rule) == 1
    return text.replace(rule, "\n".join(lines))


def section_table(data):
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    entsize, count, names = struct.unpack_from("<HHH", data, 0x3A)
    raw = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * entsize) for i in range(count)]
    base = raw[names][4]
    return {data[base + s[0]:data.index(b"\0", base + s[0])].decode(): (s[4], s[5]) for s in raw}


def finalize(data, module, libs, imported):
    """Fills the names into the metadata, marks the ELF as a PRX and rebuilds .hash."""
    sections = section_table(data)
    stroff, strsize = sections[".dynstr"]
    table = bytes(data[stroff:stroff + strsize])

    def offset(name):
        found = table.find(b"\0" + name.encode() + b"\0")
        if found < 0:
            raise SystemExit(f"{name} is not in .dynstr")
        return found + 1

    names = {
        0x61000045: iter(imported),
        0x61000049: iter(imported),
        0x61000043: iter((module,)),
        0x61000041: iter((module + ".prx",)),
        0x61000047: iter(libs),
    }
    start, size = sections[".dynamic"]
    for pos in range(start, start + size, 16):
        tag, value = struct.unpack_from("<QQ", data, pos)
        if tag in names:
            value = value & 0xFFFFFFFF00000000 | offset(next(names[tag]))
            struct.pack_into("<Q", data, pos + 8, value)
    if any(next(left, None) for left in names.values()):
        raise SystemExit("metadata left unfilled")
    data[7], data[8] = 9, 2
    struct.pack_into("<H", data, 0x10, 0xFE18)

    # The loader looks each export up by the hash of "NID#library#module", not by the hash of the
    # short name lld used.
    lib_names = list(libs)
    symoff, symsize = sections[".dynsym"]
    hashoff, _ = sections[".hash"]
    nbucket, nchain = struct.unpack_from("<II", data, hashoff)
    assert nchain == symsize // 24
    buckets, chains = [0] * nbucket, [0] * nchain
    for index in range(1, nchain):
        name_at, _, _, shndx = struct.unpack_from("<IBBH", data, symoff + index * 24)
        name = table[name_at:table.index(b"\0", name_at)].decode()
        parts = name.split("#")
        if shndx and len(parts) == 3:
            name = f"{parts[0]}#{lib_names[IDS.index(parts[1]) - len(imported) - 1]}#{module}"
        slot = elf_hash(name) % nbucket
        chains[index], buckets[slot] = buckets[slot], index
    struct.pack_into(f"<{nbucket + nchain}I", data, hashoff + 8, *buckets, *chains)


def verify(path, module, libs, first_lib):
    """Reads the finished file back and looks up each export as the loader would."""
    prx = Prx(path)
    assert prx.module[1] == module and [n for n, _ in prx.exports.values()] == list(libs)
    data = prx.d
    hashoff = prx.off(dict(prx.entries)[4])
    nbucket, nchain = struct.unpack_from("<II", data, hashoff)
    for index, (lib, items) in enumerate(libs.items()):
        for ident, _ in items:
            short = f"{ident}#{IDS[first_lib + index]}#A"
            slot = elf_hash(f"{ident}#{lib}#{module}") % nbucket
            at = struct.unpack_from("<I", data, hashoff + 8 + slot * 4)[0]
            while at:
                name, info, _, shndx, value, _ = struct.unpack_from(
                    "<IBBHQQ", data, prx.symtab + at * 24)
                if prx.text(name) == short:
                    break
                at = struct.unpack_from("<I", data, hashoff + 8 + (nbucket + at) * 4)[0]
            if not at or not shndx or info != 0x12:
                raise SystemExit(f"{module}: export {short} does not resolve")
    return prx


def short(path):
    """From the repository root when it is inside, so that another checkout finds the same objects."""
    return path.relative_to(ROOT) if path.is_relative_to(ROOT) else path


def build(module):
    config = MODULES[module]
    libs = load_exports(module)
    source = SOURCES / config["source"]
    implemented = set(re.findall(r"^\S.*\bimpl_(\w+)\(", source.read_text(), re.M))
    known = {name for items in libs.values() for _, name in items}
    if implemented - known:
        raise SystemExit(f"{module}: functions that do not exist:{sorted(implemented - known)}")

    out = work_folder(module)

    def job(path, *extra):
        return CLANG, extra, short(path), out / (path.stem + ".o")

    # {library: (symbol suffix, functions)}; the extra ones use the same number for library and
    # module.
    imported = {"libSceLibcInternal": ("#A#B", LIBC_IMPORTS), "libkernel": ("#B#C", KERNEL_IMPORTS)}
    for lib, functions in config.get("imports", {}).items():
        ident = IDS[len(imported) + 1]
        imported[lib] = (f"#{ident}#{ident}", functions)
    first_lib = len(imported) + 1

    asm, export_names = exports_asm(libs, config, implemented, first_lib)
    (out / "exports.S").write_text(asm)
    markers = [*imported, module + ".prx", *libs]
    (out / "markers.S").write_text(marker_asm(markers))
    extra = [SOURCES / name for name in config.get("extra", [])]
    hooked = [n for path in extra
              for n in re.findall(r"^ +(?:HOOK|OPTIONAL|KNOWN)\((\w+)\)", path.read_text(), re.M)]
    (out / "nids.h").write_text("".join(f'#define NID_{n} "{nid(n)}"\n' for n in hooked))
    with ThreadPoolExecutor() as pool:
        list(pool.map(lambda item: shader_header(SOURCES / item[0], item[1], out), config.get("shaders", {}).items()))
    crt_names = ("crti.S", "crtbeginS.c", "crtendS.c", "crtn.S")
    made = OBJECTS.compile_all([
        *(job(LINK / "crt" / n, *(CFLAGS if n.endswith("c") else [])) for n in crt_names), job(out / "markers.S"),
        job(source, *CFLAGS), *(job(path, *CFLAGS, f"-I{out}") for path in extra),
        *(job(SOURCES / name, *(CFLAGS if name.endswith("c") else [])) for name in SHARED), job(out / "exports.S")])
    crt, marked, objects = dict(zip(crt_names, made)), made[4], made[5:]

    # What the log says was loaded: the same sources always give the same name, and the same file.
    dist = ROOT / "dist"
    final = dist / f"{module}.sprx"
    tools = [LINK / "make_fself.py", LINK / "prx.script", LINK / "prxinfo.py", Path(__file__).resolve()]
    build_id = digest_of(*made, *tools)[:12]
    prx_path, whole = out / f"{module}.prx", out / f"{module}.debug"
    stamp = Stamp(out / "stamp", build_id, final, prx_path, whole) if final.exists() and whole.exists() else None
    done = stamp and stamp.fresh()
    if not done:
        (out / "build_id.c").write_text(f'const char othervisor_build[] = "{build_id}";\n')
        objects.append(OBJECTS.compile(CLANG, CFLAGS, short(out / "build_id.c"), out / "build_id.o"))

        # Imports become NIDs; any symbol outside the list is an error, not a surprise on the console.
        nm, objcopy, lld = find_tool("llvm-nm"), find_tool("llvm-objcopy"), find_tool("ld.lld")
        everything = [*objects, crt["crtbeginS.c"], crt["crtendS.c"]]

        def names(*options):  # each file starts with a line of its own name and a colon
            return {line for line in run(nm, "--quiet", *options, "-j", *everything).split() if line[-1] != ":"}

        undefined, defined = names("-u"), names("-U", "-g")
        offered = set().union(*(functions for _, functions in imported.values()))
        missing = undefined - defined - CRT_SYMBOLS - offered
        if missing:
            raise SystemExit(f"{module}: symbols with no owner:{sorted(missing)}")
        imports = {n: nid(n) + suffix for suffix, functions in imported.values() for n in sorted(functions)
                   if n in undefined or functions is LIBC_IMPORTS}
        renamed = [f"--redefine-sym={a}={b}" for a, b in imports.items()]
        stub_paths = []
        for lib, (suffix, _) in imported.items():
            path = out / f"{lib}.S"
            path.write_text(stub_asm(sorted(s for s in imports.values() if s.endswith(suffix))))
            stub_paths.append(path)

        def stub(path):
            obj = OBJECTS.compile(*job(path))
            run(lld, "-m", "elf_x86_64", "-shared", "--hash-style=sysv", "-soname", f"{path.stem}.prx",
                "-o", path.with_suffix(".so"), obj)
            return path.with_suffix(".so")

        with ThreadPoolExecutor() as pool:
            renames = [pool.submit(run, objcopy, *renamed, obj) for obj in everything]
            stubs = list(pool.map(stub, stub_paths))
            for one in renames:
                one.result()

        (out / "prx.script").write_text(link_script(len(libs), len(imported) - 2))
        visible = "".join(f'    "{n}";\n' for n in [*export_names, *markers])
        (out / "version.map").write_text("{\n  global:\n" + visible + "  local: *;\n};\n")

        def link(target, *options):
            run(lld, "-m", "elf_x86_64", "--shared", "--eh-frame-hdr", "-T", out / "prx.script",
                "--hash-style=sysv", "--build-id=sha1", "-z", "relro", "-z", "max-page-size=0x4000",
                "-z", "common-page-size=0x4000", f"--version-script={out / 'version.map'}", *options,
                "-o", target, crt["crti.S"], crt["crtbeginS.c"], *objects,
                marked, crt["crtendS.c"], crt["crtn.S"], "--no-as-needed", *stubs)

        with ThreadPoolExecutor() as pool:  # the second, with the lines of the source, stays here: it explains crashes
            list(pool.map(lambda args: link(*args), ((prx_path, "--strip-debug"), (whole,))))
        data = bytearray(prx_path.read_bytes())
        finalize(data, module, libs, list(imported))
        prx_path.write_bytes(data)
        if INSTALLER_MARK not in data:
            raise SystemExit(f"{module}: without the text othervisor.py recognizes it by")
    prx = verify(prx_path, module, libs, first_lib)
    if not done:
        dist.mkdir(exist_ok=True)
        run(sys.executable, LINK / "make_fself.py", prx_path, final,
            "--ptype", "fake", "--app-version", FSELF_VERSION, "--fw-version", FSELF_VERSION)
        keep_symbols(module, build_id, whole)
        Stamp(out / "stamp", build_id, final, prx_path, whole).write()
    print(f"{module}.sprx: {len(export_names)} exports in {len(libs)} libraries, "
          f"{len(implemented)} with behaviour of their own, build {build_id}{', nothing changed' if done else ''}")
    return prx


def check(game_path, built):
    """Every VR import of the game must exist in our library, with the same full name."""
    game = Prx(game_path)
    offered = {(ident, prx.exports[lib][0], module) for module, prx in built.items()
               for ident, lib, _, defined in prx.symbols() if defined and lib in prx.exports}
    wanted = {(ident, game.libs[lib][0], game.modules[mod][0])
              for ident, lib, mod, defined in game.symbols()
              if not defined and mod in game.modules and game.modules[mod][0] in built}
    lost = sorted(wanted - offered)
    print(f"{Path(game_path).name}: {len(wanted) - len(lost)}/{len(wanted)} VR imports served")
    if lost:
        raise SystemExit(f"missing: {lost}")


def main():
    parser = argparse.ArgumentParser(description="Build the PS5 libraries into dist/.")
    parser.add_argument("--check", nargs="*", default=[], help="game ELFs to check the VR imports of")
    args = parser.parse_args()
    with ThreadPoolExecutor() as pool:
        built = dict(zip(MODULES, pool.map(build, MODULES)))
    OBJECTS.clean()
    for path in args.check:
        check(path, built)


if __name__ == "__main__":
    main()
