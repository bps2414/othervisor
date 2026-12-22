#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Shows what a decrypted PS5 ELF/PRX imports and exports, by module and library.

usage: prxinfo.py file.elf [--all]
Without --all, only the VR, controller and video output libraries are listed in detail.
"""
import re
import struct
import sys
from pathlib import Path

IDS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"
VR = re.compile(r"Hmd2|VrTracker2|VrSetup|VrService|libScePad$|libSceVideoOut$|Sysmodule")


def short_id(text):
    value = 0
    for char in text:
        value = value * 64 + IDS.index(char)
    return value


class Prx:
    def __init__(self, path):
        d = self.d = Path(path).read_bytes()
        if d[:4] != b"\x7fELF":
            raise SystemExit(f"{path}: not a decrypted ELF")
        phoff = struct.unpack_from("<Q", d, 32)[0]
        entsize, count = struct.unpack_from("<HH", d, 54)
        self.segs = [struct.unpack_from("<IIQQQQQQ", d, phoff + i * entsize) for i in range(count)]
        self.entries = []
        for kind, _, off, _, _, size, _, _ in self.segs:
            if kind == 2:
                for pos in range(off, off + size, 16):
                    tag, value = struct.unpack_from("<QQ", d, pos)
                    if tag == 0:
                        break
                    self.entries.append((tag, value))
        tags = dict(self.entries)
        self.strtab, self.symtab = self.off(tags[5]), self.off(tags[6])
        self.symcount = tags.get(0x6100003F, 0) // 24
        if not self.symcount:
            self.symcount = struct.unpack_from("<I", d, self.off(tags[4]) + 4)[0]
        self.modules, self.libs, self.exports, self.module = {}, {}, {}, None
        for tag, value in self.entries:
            name, ident = self.text(value & 0xFFFFFFFF) if tag >> 24 == 0x61 else "", value >> 48
            version = (value >> 32) & 0xFFFF
            if tag == 0x61000045:
                self.modules[ident] = (name, version)
            elif tag == 0x61000049:
                self.libs[ident] = (name, version)
            elif tag == 0x61000047:
                self.exports[ident] = (name, version)
            elif tag == 0x61000043:
                self.module = (ident, name, version)

    def off(self, va):
        for kind, _, off, vaddr, _, size, _, _ in self.segs:
            if kind in (1, 0x61000010) and vaddr <= va < vaddr + size:
                return off + va - vaddr
        raise ValueError(hex(va))

    def text(self, offset):
        start = self.strtab + offset
        if start >= len(self.d):
            return ""
        return self.d[start:self.d.index(b"\0", start)].decode("latin1")

    def symbols(self):
        for i in range(1, self.symcount):
            name, _, _, shndx, value, _ = struct.unpack_from("<IBBHQQ", self.d, self.symtab + i * 24)
            parts = self.text(name).split("#")
            if len(parts) == 3:
                yield parts[0], short_id(parts[1]), short_id(parts[2]), shndx != 0 or value != 0


def main():
    args = [a for a in sys.argv[1:] if a != "--all"]
    prx = Prx(args[0])
    print("module:", prx.module)
    print("needed:", [prx.text(v) for t, v in prx.entries if t == 1])
    for ident, (name, version) in prx.exports.items():
        print(f"exports  lib={name} id={ident} version=0x{version:x}")
    groups = {}
    for nid, lib, mod, defined in prx.symbols():
        groups.setdefault((defined, lib, mod), []).append(nid)
    for (defined, lib, mod), nids in sorted(groups.items()):
        libname = (prx.exports if defined else prx.libs).get(lib, ("?", 0))
        modname = prx.modules.get(mod, ("(this)", 0))
        print(f"{'defines' if defined else 'imports'}  {libname[0]} v0x{libname[1]:x} from {modname[0]} v0x{modname[1]:x}: {len(nids)}")
        if not defined and ("--all" in sys.argv or VR.search(libname[0])):
            print("         ", " ".join(sorted(nids)))


if __name__ == "__main__":
    main()
