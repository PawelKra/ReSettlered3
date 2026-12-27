#!/usr/bin/env python3
"""Build a native macOS .app bundle for ReSettlered III with the game's icon."""
import glob
import math
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile


def extract_ico_png(ico_path, out_png):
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
    # Fall back to sips converting the .ico directly
    r = subprocess.run(["sips", "-s", "format", "png", ico_path, "--out", out_png],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0 and os.path.exists(out_png)


def extract_pe_icon(exe_path, out_ico):
    """Extract the largest RT_ICON from S3.EXE PE resources into a single-entry .ico."""
    with open(exe_path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    rsrc_rva, _ = struct.unpack_from("<II", data, pe + 24 + 96 + 2 * 8)
    secs = [struct.unpack_from("<8sIIII", data, pe + 24 + optsz + i * 40) for i in range(nsec)]

    def rva2off(rva):
        for _, vsz, va, rsz, rptr in secs:
            if va <= rva < va + max(vsz, rsz):
                return rptr + (rva - va)
        return None

    rsrc_base = rva2off(rsrc_rva)
    if rsrc_base is None:
        return False
    icons = []

    def walk(dir_off, path=()):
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


def make_macos_squircle_icon(src_png, out_png):
    """Turn the circular GOG S3 icon into a full-bleed Apple macOS HIG squircle
    (824x824 continuous superellipse centered on 1024x1024) so macOS Tahoe/Sequoia
    renders it full-size without wrapping it in a shrunk white squircle frame."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        shutil.copy2(src_png, out_png)
        return
    # Normalize source to 256x256 RGBA
    raw = subprocess.check_output([
        ffmpeg, "-v", "error", "-i", src_png,
        "-vf", "scale=256:256:flags=lanczos",
        "-f", "rawvideo", "-pix_fmt", "rgba", "-"
    ])
    w = h = 256
    cx = cy = 127.5

    def px(x, y):
        x = max(0, min(w - 1, int(x)))
        y = max(0, min(h - 1, int(y)))
        o = (y * w + x) * 4
        return raw[o], raw[o + 1], raw[o + 2], raw[o + 3]

    def sample_bilinear(sx, sy):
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

    # Check if source has transparent corners (like GOG's circular coin icon); if so,
    # extend the dark blue marbled stone background seamlessly across the whole canvas
    # and remove the outer white circular ring.
    corner_alpha = (px(4, 4)[3] + px(251, 4)[3] + px(4, 251)[3] + px(251, 251)[3]) // 4
    if corner_alpha < 128:
        bg = bytearray(w * h * 4)
        tx0, tw = 194, 32
        ty0, th = 96, 64

        def mirror_coord(v, n):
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

    fb824 = subprocess.check_output([
        ffmpeg, "-v", "error",
        "-f", "rawvideo", "-pix_fmt", "rgba", "-s", "256x256", "-i", "-",
        "-vf", "scale=824:824:flags=lanczos,unsharp=3:3:0.4:3:3:0.0",
        "-f", "rawvideo", "-pix_fmt", "rgba", "-"
    ], input=src_bytes)

    s = 1024
    sq = bytearray(s * s * 4)
    pad, sz = 100, 824
    half = sz / 2.0
    # Apple's exact macOS HIG continuous-corner squircle on 1024x1024:
    # 824x824 centered at (100, 100), flat sides with corner radius ~185.4px (continuous n=2.55)
    cr = 185.4
    flat = half - cr
    cn = 2.55

    def squircle_sdf(px_x, px_y, cx_sq, cy_sq):
        ax = abs(px_x - cx_sq) - flat
        ay = abs(px_y - cy_sq) - flat
        if ax <= 0.0 and ay <= 0.0:
            return max(ax, ay) - cr
        qx = max(ax, 0.0) / cr
        qy = max(ay, 0.0) / cr
        return ((qx ** cn + qy ** cn) ** (1.0 / cn) - 1.0) * cr

    # Soft macOS drop shadow
    cx_sq = pad + half
    cy_sq = pad + half
    for y in range(pad - 24, pad + sz + 38):
        for x in range(pad - 24, pad + sz + 24):
            dist_out = squircle_sdf(x + 0.5, y + 0.5, cx_sq, cy_sq + 12.0)
            if dist_out < 26.0:
                sa = 0.28 * math.exp(-max(0.0, dist_out) ** 2 / (2.0 * 9.0 * 9.0))
                sq[(y * s + x) * 4 + 3] = max(0, min(255, int(round(sa * 255))))

    # Foreground 824x824 squircle with subtle top edge bevel
    for y in range(pad - 2, pad + sz + 2):
        for x in range(pad - 2, pad + sz + 2):
            sdf = squircle_sdf(x + 0.5, y + 0.5, cx_sq, cy_sq)
            edge = -sdf  # positive inside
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

    subprocess.run([
        ffmpeg, "-y", "-v", "error",
        "-f", "rawvideo", "-pix_fmt", "rgba", "-s", "1024x1024", "-i", "-",
        out_png
    ], input=bytes(sq), check=True)


def build_icns(game_dir, out_icns):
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

        # Standard Apple ICNS container with embedded RGBA PNG chunks (supported since OS X 10.7+)
        icns_types = [
            (b"icp4", 16),
            (b"icp5", 32),
            (b"icp6", 64),
            (b"ic07", 128),
            (b"ic08", 256),
            (b"ic09", 512),
            (b"ic10", 1024),
        ]
        chunks = bytearray()
        for tag, sz in icns_types:
            dst = os.path.join(tmp, f"icon_{sz}.png")
            subprocess.run(["sips", "-s", "format", "png", "-z", str(sz), str(sz), base_png, "--out", dst],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            with open(dst, "rb") as f:
                png = f.read()
            chunks += tag + struct.pack(">I", len(png) + 8) + png
        with open(out_icns, "wb") as f:
            f.write(b"icns" + struct.pack(">I", len(chunks) + 8) + chunks)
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


def main():
    if len(sys.argv) != 4:
        print(f"usage: {sys.argv[0]} <binary> <game_dir> <out.app>", file=sys.stderr)
        sys.exit(1)
    bin_path, game_dir, out_app = sys.argv[1], sys.argv[2], sys.argv[3]
    if not os.path.isfile(bin_path):
        print(f"binary not found: {bin_path}", file=sys.stderr)
        sys.exit(1)

    if os.path.exists(out_app):
        shutil.rmtree(out_app)
    macos_dir = os.path.join(out_app, "Contents", "MacOS")
    res_dir = os.path.join(out_app, "Contents", "Resources")
    os.makedirs(macos_dir, exist_ok=True)
    os.makedirs(res_dir, exist_ok=True)

    dst_bin = os.path.join(macos_dir, "resettlered3-bin")
    shutil.copy2(bin_path, dst_bin)
    os.chmod(dst_bin, 0o755)

    launcher = os.path.join(macos_dir, "ReSettlered3")
    with open(launcher, "w") as f:
        f.write(LAUNCHER_SH)
    os.chmod(launcher, 0o755)

    with open(os.path.join(out_app, "Contents", "Info.plist"), "w") as f:
        f.write(INFO_PLIST)

    icns = os.path.join(res_dir, "AppIcon.icns")
    if build_icns(game_dir, icns):
        print(f"Built {out_app} with extracted icon ({icns})")
    else:
        print(f"Built {out_app} (no icon found in {game_dir})")

    subprocess.run(["codesign", "--force", "--deep", "--sign", "-", out_app],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


if __name__ == "__main__":
    main()
