#!/usr/bin/env python3
"""Pure-stdlib PE scanner for Settlers III game folders.
Prints SHA-256, headers, sections, entropy, imports, exports, and TLS/resources.
"""
import datetime
import hashlib
import math
import os
import struct
import sys


def entropy(data: bytes) -> float:
    if not data:
        return 0.0
    counts = [0] * 256
    for b in data:
        counts[b] += 1
    n = len(data)
    return -sum((c / n) * math.log2(c / n) for c in counts if c)


def read_cstr(buf: bytes, off: int) -> str:
    if off < 0 or off >= len(buf):
        return ""
    end = buf.find(b"\x00", off)
    if end < 0:
        end = len(buf)
    return buf[off:end].decode("ascii", errors="replace")


def rva_to_off(sections, rva: int) -> int:
    for va, vsz, raw_off, raw_sz, _, _ in sections:
        span = max(vsz, raw_sz)
        if va <= rva < va + span:
            off = raw_off + (rva - va)
            return off if rva - va < raw_sz else -1
    return -1


def scan_pe(path: str, root: str) -> None:
    data = open(path, "rb").read()
    rel = os.path.relpath(path, root).replace(os.sep, "/")
    sha = hashlib.sha256(data).hexdigest()
    print("=" * 72)
    print(f"{rel}  size={len(data)}  sha256={sha}")
    if len(data) < 0x40 or data[:2] != b"MZ":
        print("  not MZ")
        return
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\x00\x00":
        print("  not PE")
        return

    machine, nsec, timedate, _, _, opt_sz, chars = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x10B:
        print(f"  non-PE32 magic={magic:#x}")
        return

    lmaj, lmin = struct.unpack_from("<BB", data, opt_off + 2)
    entry_rva = struct.unpack_from("<I", data, opt_off + 16)[0]
    image_base = struct.unpack_from("<I", data, opt_off + 28)[0]
    size_of_image = struct.unpack_from("<I", data, opt_off + 56)[0]
    subsys, dllchars = struct.unpack_from("<HH", data, opt_off + 68)
    ndirs = struct.unpack_from("<I", data, opt_off + 92)[0]
    dirs = []
    for i in range(min(ndirs, 16)):
        rva, sz = struct.unpack_from("<II", data, opt_off + 96 + 8 * i)
        dirs.append((rva, sz))

    ts = datetime.datetime.fromtimestamp(timedate, datetime.timezone.utc)
    has_reloc = len(dirs) > 5 and dirs[5][0] != 0 and dirs[5][1] != 0
    print(
        f"  machine={machine:#x} chars={chars:#x} time={ts:%Y-%m-%d %H:%M} "
        f"linker={lmaj}.{lmin} base={image_base:#010x} size={size_of_image:#x} "
        f"entry={image_base + entry_rva:#010x} subsys={subsys} reloc={'yes' if has_reloc else 'no'}"
    )

    sec_off = opt_off + opt_sz
    sections = []
    for i in range(nsec):
        off = sec_off + 40 * i
        name = data[off:off + 8].rstrip(b"\x00").decode("ascii", errors="replace")
        vsz, va, raw_sz, raw_off = struct.unpack_from("<IIII", data, off + 8)
        sch = struct.unpack_from("<I", data, off + 36)[0]
        raw = data[raw_off:raw_off + raw_sz]
        ent = entropy(raw)
        sections.append((va, vsz, raw_off, raw_sz, sch, name))
        print(f"  sec {name:8s} va={image_base + va:#010x} vsz={vsz:#09x} raw={raw_sz:#09x} ch={sch:#010x} ent={ent:.2f}")

    # Imports
    if len(dirs) > 1 and dirs[1][0]:
        ioff = rva_to_off(sections, dirs[1][0])
        while ioff >= 0 and ioff + 20 <= len(data):
            orig_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, ioff)
            if not name_rva and not first_thunk:
                break
            dll = read_cstr(data, rva_to_off(sections, name_rva))
            thunk_rva = orig_thunk if orig_thunk else first_thunk
            toff = rva_to_off(sections, thunk_rva)
            names = []
            while toff >= 0 and toff + 4 <= len(data):
                val = struct.unpack_from("<I", data, toff)[0]
                if val == 0:
                    break
                if val & 0x80000000:
                    names.append(f"#{val & 0xFFFF}")
                else:
                    noff = rva_to_off(sections, val)
                    names.append(read_cstr(data, noff + 2) if noff >= 0 else f"rva:{val:#x}")
                toff += 4
            print(f"  import {dll} ({len(names)}): {' '.join(names)}")
            ioff += 20

    # Exports
    if len(dirs) > 0 and dirs[0][0]:
        eoff = rva_to_off(sections, dirs[0][0])
        if eoff >= 0 and eoff + 40 <= len(data):
            _, _, _, _, ord_base, nfuncs, nnames, funcs_rva, names_rva, ords_rva = struct.unpack_from("<IIIIIIIIII", data, eoff)
            noff = rva_to_off(sections, names_rva)
            ex = []
            if noff >= 0:
                for i in range(min(nnames, 80)):
                    nrva = struct.unpack_from("<I", data, noff + 4 * i)[0]
                    ex.append(read_cstr(data, rva_to_off(sections, nrva)))
            tail = " ..." if nnames > 80 else ""
            print(f"  exports funcs={nfuncs} names={nnames}: {' '.join(ex)}{tail}")

    dir_names = ["EXPORT", "IMPORT", "RESOURCE", "EXCEPTION", "SECURITY", "BASERELOC", "DEBUG",
                 "ARCH", "GLOBALPTR", "TLS", "LOAD_CONFIG", "BOUND_IMPORT", "IAT", "DELAY_IMPORT", "COM"]
    present = [dir_names[i] for i, (rva, sz) in enumerate(dirs[:len(dir_names)]) if rva and sz]
    print(f"  dirs: {' '.join(present)}")


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit("usage: pescan.py GAME_DIR")
    root = sys.argv[1]
    found = []
    for d, _, names in os.walk(root):
        for n in names:
            low = n.lower()
            if low.endswith((".exe", ".dll", ".asi", ".flt", ".m3d")) and "unins" not in low:
                found.append(os.path.join(d, n))
    for p in sorted(found):
        scan_pe(p, root)


if __name__ == "__main__":
    main()
