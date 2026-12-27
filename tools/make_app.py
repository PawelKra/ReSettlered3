#!/usr/bin/env python3
"""Build a native macOS .app bundle for ReSettlered III with the game's icon.

Works with zero Homebrew dependencies: uses macOS built-in `sips` and a
pure-Python PNG codec (with optional `ffmpeg` fast path when available) to
render the full-bleed macOS HIG squircle icon from the player's own game data.
"""
from __future__ import annotations

import argparse
import glob
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


# ---- Pure-Python 8-bit PNG reader/writer (zero external dependencies) ----

def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png_rgba(path: str) -> tuple[int, int, bytes]:
    """Decode an 8-bit non-interlaced PNG (color types 0, 2, 3, 4, 6) to RGBA bytes."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"Not a PNG file: {path}")
    pos = 8
    w = h = bit_depth = color_type = interlace = 0
    idat = bytearray()
    plte = b""
    trns = b""
    while pos + 8 <= len(data):
        length, ctype = struct.unpack_from(">I4s", data, pos)
        chunk = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bit_depth, color_type, _comp, _filt, interlace = struct.unpack(">IIBBBBB", chunk)
        elif ctype == b"PLTE":
            plte = chunk
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    if bit_depth != 8 or interlace != 0:
        raise ValueError(f"Unsupported PNG format (depth={bit_depth}, interlace={interlace})")

    channels_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in channels_map:
        raise ValueError(f"Unsupported PNG color type: {color_type}")
    bpp = channels_map[color_type]
    stride = w * bpp
    raw = zlib.decompress(bytes(idat))

    recon = bytearray(h * stride)
    prev = bytes(stride)
    src_off = 0
    for y in range(h):
        ftype = raw[src_off]
        src_off += 1
        row = bytearray(raw[src_off : src_off + stride])
        src_off += stride
        if ftype == 1:  # Sub
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:  # Up
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:  # Average
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                up = prev[i]
                up_left = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(left, up, up_left)) & 0xFF
        elif ftype != 0:
            raise ValueError(f"Unknown PNG filter type {ftype}")
        recon[y * stride : (y + 1) * stride] = row
        prev = bytes(row)

    if color_type == 6:
        return w, h, bytes(recon)

    rgba = bytearray(w * h * 4)
    if color_type == 2:  # RGB
        for i in range(w * h):
            rgba[i * 4 : i * 4 + 3] = recon[i * 3 : i * 3 + 3]
            rgba[i * 4 + 3] = 255
    elif color_type == 0:  # Gray
        for i in range(w * h):
            v = recon[i]
            rgba[i * 4 : i * 4 + 4] = bytes((v, v, v, 255))
    elif color_type == 4:  # Gray+Alpha
        for i in range(w * h):
            v, a = recon[i * 2], recon[i * 2 + 1]
            rgba[i * 4 : i * 4 + 4] = bytes((v, v, v, a))
    elif color_type == 3:  # Indexed
        for i in range(w * h):
            idx = recon[i]
            r, g, b = plte[idx * 3 : idx * 3 + 3]
            a = trns[idx] if idx < len(trns) else 255
            rgba[i * 4 : i * 4 + 4] = bytes((r, g, b, a))
    return w, h, bytes(rgba)


def write_png_rgba(path: str, w: int, h: int, rgba: bytes) -> None:
    """Write 8-bit RGBA bytes to a standard PNG file."""
    def chunk(ctype: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)

    stride = w * 4
    rows = bytearray()
    for y in range(h):
        rows.append(0)  # Filter None
        rows += rgba[y * stride : (y + 1) * stride]
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(rows), 6)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(out)


def read_bmp_rgba(path: str) -> tuple[int, int, bytes]:
    """Decode an uncompressed 24-bit or 32-bit BMP (as produced by macOS sips) to RGBA bytes."""
    data = open(path, "rb").read()
    if data[:2] != b"BM":
        raise ValueError(f"Not a BMP file: {path}")
    bf_off = struct.unpack_from("<I", data, 10)[0]
    _dib_sz, w, h, _planes, bpp, comp = struct.unpack_from("<IiiHHI", data, 14)
    top_down = h < 0
    h = abs(h)
    if bpp == 32 and comp in (0, 3):
        row_bytes = w * 4
        if top_down:
            bgra = data[bf_off : bf_off + h * row_bytes]
        else:
            bgra = b"".join(
                data[bf_off + (h - 1 - y) * row_bytes : bf_off + (h - y) * row_bytes]
                for y in range(h)
            )
        rgba = bytearray(len(bgra))
        rgba[0::4] = bgra[2::4]
        rgba[1::4] = bgra[1::4]
        rgba[2::4] = bgra[0::4]
        rgba[3::4] = bgra[3::4]
        return w, h, bytes(rgba)
    if bpp == 24 and comp == 0:
        stride = (w * 3 + 3) & ~3
        rgba = bytearray(w * h * 4)
        for y in range(h):
            sy = y if top_down else (h - 1 - y)
            row = data[bf_off + sy * stride : bf_off + sy * stride + w * 3]
            dst = y * w * 4
            rgba[dst : dst + w * 4 : 4] = row[2::3]
            rgba[dst + 1 : dst + w * 4 : 4] = row[1::3]
            rgba[dst + 2 : dst + w * 4 : 4] = row[0::3]
            rgba[dst + 3 : dst + w * 4 : 4] = b"\xff" * w
        return w, h, bytes(rgba)
    raise ValueError(f"Unsupported BMP format (bpp={bpp}, comp={comp})")


def scale_png_to_rgba(src_png: str, dst_size: int, tmp_dir: str, sharpen: bool = False) -> bytes:
    """Scale a PNG to dst_size x dst_size RGBA using ffmpeg if present, else macOS sips BMP."""
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg:
        vf = f"scale={dst_size}:{dst_size}:flags=lanczos"
        if sharpen:
            vf += ",unsharp=3:3:0.4:3:3:0.0"
        return subprocess.check_output([
            ffmpeg, "-v", "error", "-i", src_png,
            "-vf", vf,
            "-f", "rawvideo", "-pix_fmt", "rgba", "-"
        ])
    scaled = os.path.join(tmp_dir, f"sips_{dst_size}.bmp")
    subprocess.run(
        ["sips", "-s", "format", "bmp", "-z", str(dst_size), str(dst_size), src_png, "--out", scaled],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    _, _, rgba = read_bmp_rgba(scaled)
    return rgba


# ---- Windows ICO / PE resource icon extraction ----

def extract_ico_png(ico_path: str, out_png: str) -> bool:
    """Extract the highest-resolution PNG image from a Windows .ico file."""
    with open(ico_path, "rb") as f:
        data = f.read()
    if len(data) < 6:
        return False
    _, ico_type, count = struct.unpack_from("<HHH", data, 0)
    if ico_type != 1 or count == 0:
        return False
    best = None
    for i in range(count):
        off_e = 6 + i * 16
        if off_e + 16 > len(data):
            break
        w, h, _, _, _, bpp, sz, off = struct.unpack_from("<BBBBHHII", data, off_e)
        w = w or 256
        h = h or 256
        blob = data[off : off + sz]
        if blob[:8] == b"\x89PNG\r\n\x1a\n":
            score = (1, w * h, bpp)
            if best is None or score > best[0]:
                best = (score, blob)
    if best is not None:
        with open(out_png, "wb") as f:
            f.write(best[1])
        return True
    r = subprocess.run(["sips", "-s", "format", "png", ico_path, "--out", out_png],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0 and os.path.exists(out_png)


def extract_pe_icon(exe_path: str, out_ico: str) -> bool:
    """Extract the largest RT_ICON from S3.EXE PE resources into a single-entry .ico."""
    with open(exe_path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    rsrc_rva, _ = struct.unpack_from("<II", data, pe + 24 + 96 + 2 * 8)
    secs = [struct.unpack_from("<8sIIII", data, pe + 24 + optsz + i * 40) for i in range(nsec)]

    def rva2off(rva: int) -> int | None:
        for _, vsz, va, rsz, rptr in secs:
            if va <= rva < va + max(vsz, rsz):
                return rptr + (rva - va)
        return None

    rsrc_base = rva2off(rsrc_rva)
    if rsrc_base is None:
        return False
    icons = []

    def walk(dir_off: int, path: tuple[int, ...] = ()) -> None:
        nn, ni = struct.unpack_from("<HH", data, rsrc_base + dir_off + 12)
        for i in range(nn + ni):
            eid, eoff = struct.unpack_from("<II", data, rsrc_base + dir_off + 16 + i * 8)
            if eoff & 0x80000000:
                walk(eoff & 0x7FFFFFFF, path + (eid,))
            elif path and path[0] == 3:
                drva, dsz = struct.unpack_from("<II", data, rsrc_base + eoff)
                doff = rva2off(drva)
                if doff is not None and dsz >= 40:
                    w, h, _, bpp = struct.unpack_from("<iiHH", data, doff + 4)
                    icons.append((w * (h // 2), bpp, w, h // 2, data[doff : doff + dsz]))

    walk(0)
    if not icons:
        return False
    icons.sort(reverse=True)
    _, bpp, w, h, dib = icons[0]
    hdr = struct.pack("<HHHBBBBHHII", 0, 1, 1, w & 0xFF, h & 0xFF, 0, 0, 1, bpp, len(dib), 22)
    with open(out_ico, "wb") as f:
        f.write(hdr + dib)
    return True


def make_macos_squircle_icon(src_png: str, out_png: str) -> None:
    """Turn the circular GOG S3 icon into a full-bleed Apple macOS HIG squircle
    (824x824 continuous superellipse centered on 1024x1024) so macOS Tahoe/Sequoia
    renders it full-size without wrapping it in a shrunk white squircle frame."""
    with tempfile.TemporaryDirectory() as tmp:
        raw = scale_png_to_rgba(src_png, 256, tmp)
        w = h = 256
        cx = cy = 127.5

        def px(x: float, y: float) -> tuple[int, int, int, int]:
            xi = max(0, min(w - 1, int(x)))
            yi = max(0, min(h - 1, int(y)))
            o = (yi * w + xi) * 4
            return raw[o], raw[o + 1], raw[o + 2], raw[o + 3]

        def sample_bilinear(sx: float, sy: float) -> list[float]:
            x0 = max(0, min(w - 2, int(math.floor(sx))))
            y0 = max(0, min(h - 2, int(math.floor(sy))))
            fx = sx - x0
            fy = sy - y0
            p00, p10, p01, p11 = px(x0, y0), px(x0 + 1, y0), px(x0, y0 + 1), px(x0 + 1, y0 + 1)
            return [
                p00[c] * (1 - fx) * (1 - fy) + p10[c] * fx * (1 - fy) +
                p01[c] * (1 - fx) * fy + p11[c] * fx * fy
                for c in range(4)
            ]

        corner_alpha = (px(4, 4)[3] + px(251, 4)[3] + px(4, 251)[3] + px(251, 251)[3]) // 4
        if corner_alpha < 128:
            bg = bytearray(w * h * 4)
            tx0, tw = 194, 32
            ty0, th = 96, 64

            def mirror_coord(v: int, n: int) -> int:
                v = abs(v) % (2 * n)
                return v if v < n else 2 * n - 1 - v

            for y in range(h):
                for x in range(w):
                    r1, g1, b1, _ = px(tx0 + mirror_coord(x + 11, tw), ty0 + mirror_coord(y + 17, th))
                    r2, g2, b2, _ = px(30 + mirror_coord(x + 23, tw), 96 + mirror_coord(y + 39, th))
                    dist = math.hypot(x - cx, y - cy) / 170.0
                    vig = max(0.38, 1.0 - 0.58 * (dist ** 1.7))
                    o = (y * w + x) * 4
                    bg[o]     = max(0, min(255, int(round(0.5 * (r1 + r2) * vig))))
                    bg[o + 1] = max(0, min(255, int(round(0.5 * (g1 + g2) * vig))))
                    bg[o + 2] = max(0, min(255, int(round(0.5 * (b1 + b2) * vig))))
                    bg[o + 3] = 255

            full = bytearray(w * h * 4)
            for y in range(h):
                for x in range(w):
                    sx = cx + (x - cx) * 0.91
                    sy = cy + (y - cy - 3.0) * 0.91
                    r = math.hypot(sx - cx, sy - cy)
                    sr, sg, sb, _ = sample_bilinear(sx, sy)
                    is_warm = (sr > sb + 22) or (sr > 130 and sg > 90 and sr > sb + 10)
                    is_plume = (sy < 60 and sr > sg + 20 and sr > sb + 20)
                    r_lo = 104.0 if is_plume else (99.0 if is_warm else 78.0)
                    r_hi = 110.0 if is_plume else (104.0 if is_warm else 102.0)
                    if r <= r_lo:
                        t = 1.0
                    elif r >= r_hi:
                        t = 0.0
                    else:
                        u = (r - r_lo) / (r_hi - r_lo)
                        t = 1.0 - (3 * u * u - 2 * u * u * u)
                    if r > 97.0 and not is_plume:
                        lum = 0.299 * sr + 0.587 * sg + 0.114 * sb
                        sat = max(sr, sg, sb) - min(sr, sg, sb)
                        if lum > 80 and sat < 38:
                            t = 0.0
                    o = (y * w + x) * 4
                    full[o]     = max(0, min(255, int(round(sr * t + bg[o] * (1.0 - t)))))
                    full[o + 1] = max(0, min(255, int(round(sg * t + bg[o + 1] * (1.0 - t)))))
                    full[o + 2] = max(0, min(255, int(round(sb * t + bg[o + 2] * (1.0 - t)))))
                    full[o + 3] = 255
            src_bytes = bytes(full)
        else:
            src_bytes = raw

        full_256 = os.path.join(tmp, "full_256.png")
        write_png_rgba(full_256, 256, 256, src_bytes)
        fb824 = scale_png_to_rgba(full_256, 824, tmp, sharpen=True)

        s = 1024
        sq = bytearray(s * s * 4)
        pad, sz = 100, 824
        half = sz / 2.0
        cr = 185.4
        flat = half - cr
        cn = 2.55

        def squircle_sdf(px_x: float, px_y: float, cx_sq: float, cy_sq: float) -> float:
            ax = abs(px_x - cx_sq) - flat
            ay = abs(px_y - cy_sq) - flat
            if ax <= 0.0 and ay <= 0.0:
                return max(ax, ay) - cr
            qx = max(ax, 0.0) / cr
            qy = max(ay, 0.0) / cr
            return ((qx ** cn + qy ** cn) ** (1.0 / cn) - 1.0) * cr

        cx_sq = pad + half
        cy_sq = pad + half
        # Fast interior bounds where squircle is guaranteed opaque and bevel-free (edge >= 4)
        inner_lo = pad + int(math.ceil(cr)) + 6
        inner_hi = pad + sz - int(math.ceil(cr)) - 6
        # Drop shadow (skip interior completely covered by opaque foreground)
        for y in range(pad - 24, pad + sz + 38):
            in_y_core = (pad + 4 <= y < pad + sz - 4)
            for x in range(pad - 24, pad + sz + 24):
                if in_y_core and (inner_lo <= x < inner_hi):
                    continue
                dist_out = squircle_sdf(x + 0.5, y + 0.5, cx_sq, cy_sq + 12.0)
                if dist_out < 26.0:
                    sa = 0.28 * math.exp(-max(0.0, dist_out) ** 2 / (2.0 * 9.0 * 9.0))
                    sq[(y * s + x) * 4 + 3] = max(0, min(255, int(round(sa * 255))))

        # Foreground 824x824 squircle with subtle top edge bevel
        for y in range(pad - 2, pad + sz + 2):
            in_y_flat = (pad + 5 <= y < pad + sz - 5)
            if in_y_flat and inner_lo < inner_hi:
                # Copy straight interior row segment in bulk
                x_ranges = (range(pad - 2, inner_lo), range(inner_hi, pad + sz + 2))
                so0 = ((y - pad) * sz + (inner_lo - pad)) * 4
                so1 = ((y - pad) * sz + (inner_hi - pad)) * 4
                do0 = (y * s + inner_lo) * 4
                do1 = (y * s + inner_hi) * 4
                sq[do0:do1] = fb824[so0:so1]
                # Ensure alpha = 255 across the copied interior
                sq[do0 + 3 : do1 : 4] = b"\xff" * (inner_hi - inner_lo)
            else:
                x_ranges = (range(pad - 2, pad + sz + 2),)
            for xr in x_ranges:
                for x in xr:
                    sdf = squircle_sdf(x + 0.5, y + 0.5, cx_sq, cy_sq)
                    edge = -sdf
                    if edge <= -0.75:
                        continue
                    a = 1.0 if edge >= 0.75 else (edge + 0.75) / 1.5
                    so = (max(0, min(sz - 1, y - pad)) * sz + max(0, min(sz - 1, x - pad))) * 4
                    r, g, b = fb824[so], fb824[so + 1], fb824[so + 2]
                    if edge < 4.0:
                        top_factor = max(0.0, 1.0 - (y - pad) / (sz * 0.65))
                        boost = (1.0 - edge / 4.0) * (10.0 + 34.0 * top_factor)
                        r = min(255, int(r + boost))
                        g = min(255, int(g + boost))
                        b = min(255, int(b + boost))
                    do = (y * s + x) * 4
                    bg_a = sq[do + 3] / 255.0
                    out_a = a + bg_a * (1.0 - a)
                    if out_a > 0:
                        sq[do]     = max(0, min(255, int(round((r * a) / out_a))))
                        sq[do + 1] = max(0, min(255, int(round((g * a) / out_a))))
                        sq[do + 2] = max(0, min(255, int(round((b * a) / out_a))))
                        sq[do + 3] = max(0, min(255, int(round(out_a * 255))))

        write_png_rgba(out_png, s, s, bytes(sq))


def build_icns_from_png(base_png: str, out_icns: str) -> None:
    """Pack a 1024x1024 PNG into a multi-size Apple .icns file using sips."""
    icns_types = [
        (b"icp4", 16),
        (b"icp5", 32),
        (b"icp6", 64),
        (b"ic07", 128),
        (b"ic08", 256),
        (b"ic09", 512),
        (b"ic10", 1024),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        chunks = bytearray()
        for tag, sz in icns_types:
            dst = os.path.join(tmp, f"icon_{sz}.png")
            subprocess.run(
                ["sips", "-s", "format", "png", "-z", str(sz), str(sz), base_png, "--out", dst],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
            )
            with open(dst, "rb") as f:
                png = f.read()
            chunks += tag + struct.pack(">I", len(png) + 8) + png
        with open(out_icns, "wb") as f:
            f.write(b"icns" + struct.pack(">I", len(chunks) + 8) + chunks)


def build_icns(game_dir: str, out_icns: str) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        raw_png = os.path.join(tmp, "raw.png")
        base_png = os.path.join(tmp, "base.png")
        found = False
        candidates = sorted(glob.glob(os.path.join(game_dir, "goggame-*.ico")))
        candidates += [os.path.join(game_dir, "S3GOLD.ICO"), os.path.join(game_dir, "s3gold.ico")]
        for ico in candidates:
            if os.path.isfile(ico) and extract_ico_png(ico, raw_png):
                found = True
                break
        if not found:
            exe = os.path.join(game_dir, "S3.EXE")
            if os.path.isfile(exe):
                tmp_ico = os.path.join(tmp, "s3.ico")
                if extract_pe_icon(exe, tmp_ico) and extract_ico_png(tmp_ico, raw_png):
                    found = True
        if not found:
            return False

        make_macos_squircle_icon(raw_png, base_png)
        build_icns_from_png(base_png, out_icns)
        return True


INFO_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>ReSettlered III</string>
    <key>CFBundleExecutable</key>
    <string>ReSettlered3</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>org.resettlered.settlers3</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>ReSettlered III</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0</string>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>LSApplicationCategoryType</key>
    <string>public.app-category.strategy-games</string>
    <key>LSMinimumSystemVersion</key>
    <string>13.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
</dict>
</plist>
"""

LAUNCHER_SH = """#!/bin/zsh
set -euo pipefail

MACOS_DIR="${0:A:h}"
CONTENTS_DIR="${MACOS_DIR:h}"
APP_DIR="${CONTENTS_DIR:h}"
APP_PARENT="${APP_DIR:h}"
PREF_DIR="$HOME/Library/Application Support/ReSettlered3"
SAVED_FILE="$PREF_DIR/game_dir.txt"

has_s3() {
    [[ -n "${1:-}" && ( -f "$1/S3.EXE" || -f "$1/s3.exe" ) ]]
}

GAME_DIR=""
if has_s3 "${RESETTLERED3_GAME_DIR:-}"; then
    GAME_DIR="$RESETTLERED3_GAME_DIR"
elif has_s3 "$CONTENTS_DIR/Resources/game_data"; then
    GAME_DIR="$CONTENTS_DIR/Resources/game_data"
elif has_s3 "$APP_PARENT/game_data"; then
    GAME_DIR="$APP_PARENT/game_data"
elif has_s3 "${APP_PARENT:h}/game_data"; then
    GAME_DIR="${APP_PARENT:h}/game_data"
elif [[ -f "$SAVED_FILE" ]]; then
    CANDIDATE="$(cat "$SAVED_FILE" 2>/dev/null || true)"
    if has_s3 "$CANDIDATE"; then
        GAME_DIR="$CANDIDATE"
    fi
elif has_s3 "$PREF_DIR/game_data"; then
    GAME_DIR="$PREF_DIR/game_data"
fi

if ! has_s3 "$GAME_DIR"; then
    CHOSEN="$(/usr/bin/osascript -e 'try
        POSIX path of (choose folder with prompt "Select your Settlers III game folder (containing S3.EXE):")
    end try' 2>/dev/null || true)"
    CHOSEN="${CHOSEN%/}"
    if has_s3 "$CHOSEN"; then
        mkdir -p "$PREF_DIR"
        print -r -- "$CHOSEN" > "$SAVED_FILE"
        GAME_DIR="$CHOSEN"
    else
        /usr/bin/osascript -e 'display alert "Settlers III game data not found" message "Please select a folder containing S3.EXE from The Settlers III: Ultimate Collection." as critical' >/dev/null 2>&1 || true
        exit 1
    fi
fi

exec "$MACOS_DIR/resettlered3-bin" -g "$GAME_DIR" "$@"
"""


def main() -> int:
    ap = argparse.ArgumentParser(description="Build a native macOS .app bundle for ReSettlered III.")
    ap.add_argument("binary", help="Path to compiled resettlered3 arm64 binary")
    ap.add_argument("game_dir", help="Path to Settlers III game_data directory")
    ap.add_argument("out_app", help="Output .app bundle path")
    ap.add_argument("--frameworks", help="Directory of relocated runtime .dylib files to bundle into Contents/Frameworks")
    ap.add_argument("--bundle-game-data", action="store_true",
                    help="Copy game_dir into Contents/Resources/game_data for a fully self-contained .app")
    ap.add_argument("--skip-codesign", action="store_true", help="Skip ad-hoc codesign")
    args = ap.parse_args()

    if not os.path.isfile(args.binary):
        print(f"binary not found: {args.binary}", file=sys.stderr)
        return 1

    if os.path.exists(args.out_app):
        shutil.rmtree(args.out_app)
    macos_dir = os.path.join(args.out_app, "Contents", "MacOS")
    res_dir = os.path.join(args.out_app, "Contents", "Resources")
    os.makedirs(macos_dir, exist_ok=True)
    os.makedirs(res_dir, exist_ok=True)

    dst_bin = os.path.join(macos_dir, "resettlered3-bin")
    shutil.copy2(args.binary, dst_bin)
    os.chmod(dst_bin, 0o755)

    launcher = os.path.join(macos_dir, "ReSettlered3")
    with open(launcher, "w", encoding="utf-8") as f:
        f.write(LAUNCHER_SH)
    os.chmod(launcher, 0o755)

    with open(os.path.join(args.out_app, "Contents", "Info.plist"), "w", encoding="utf-8") as f:
        f.write(INFO_PLIST)

    if args.frameworks and os.path.isdir(args.frameworks):
        fw_dst = os.path.join(args.out_app, "Contents", "Frameworks")
        os.makedirs(fw_dst, exist_ok=True)
        count = 0
        for entry in sorted(os.listdir(args.frameworks)):
            if entry.endswith(".dylib"):
                shutil.copy2(os.path.join(args.frameworks, entry), os.path.join(fw_dst, entry))
                count += 1
        print(f"Bundled {count} runtime frameworks into {fw_dst}")

    if args.bundle_game_data:
        gd_dst = os.path.join(res_dir, "game_data")
        shutil.copytree(args.game_dir, gd_dst)
        print(f"Bundled game data into {gd_dst}")

    icns = os.path.join(res_dir, "AppIcon.icns")
    if build_icns(args.game_dir, icns):
        print(f"Built {args.out_app} with extracted icon ({icns})")
    else:
        print(f"Built {args.out_app} (no icon found in {args.game_dir})")

    if not args.skip_codesign:
        subprocess.run(["codesign", "--force", "--deep", "--sign", "-", args.out_app],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
