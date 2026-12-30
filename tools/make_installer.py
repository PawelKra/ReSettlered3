#!/usr/bin/env python3
"""Package the distributable `Install ReSettlered III.app` GUI wizard and `.dmg`.

Everything bundled inside `Install ReSettlered III.app` is 100% open-source
(GPL-3.0-or-later / MIT / BSD / LGPL-compatible). A strict audit at the end
verifies that ZERO copyrighted game assets or recompiled S3.EXE files and ZERO
external Homebrew paths exist anywhere in the bundle.
"""
from __future__ import annotations

import argparse
import glob
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
sys.path.insert(0, str(SCRIPT_DIR))

import bundle_dylibs  # noqa: E402
import make_app       # noqa: E402

# Build for the host: arm64 on Apple Silicon, x86_64 on Intel Macs.
SWIFT_TARGET = f"{platform.machine()}-apple-macosx14.0"

FORBIDDEN_FILENAMES = (
    "s3.exe",
    "funcs.h",
    "s3gold.ico",
)
FORBIDDEN_PREFIXES = ("goggame-", "code_")
FORBIDDEN_SUFFIXES = (".dat", ".avi", ".ogg", ".map")

INSTALLER_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>Install ReSettlered III</string>
    <key>CFBundleExecutable</key>
    <string>InstallReSettlered3</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>org.resettlered.settlers3.installer</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>Install ReSettlered III</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0</string>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>LSApplicationCategoryType</key>
    <string>public.app-category.utilities</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
</dict>
</plist>
"""

DMG_README = """ReSettlered III — Native Apple Silicon Installer for macOS
=========================================================

How to Install
--------------
1. Double-click "Install ReSettlered III" in this disk image.
   (If macOS Gatekeeper warns that the app is from an unidentified developer,
   right-click "Install ReSettlered III", click "Open", and confirm "Open" —
   or allow it under System Settings -> Privacy & Security.)

2. Drop your GOG offline backup installer (.exe) — or an already-extracted
   Settlers III folder — onto the installer window.
   From GOG.com -> Library -> The Settlers 3: Ultimate Collection ->
   Download Offline Backup Game Installers, download BOTH:
     - setup_the_settlers_3_-_ultimate_collection_1.60_*.exe
     - setup_the_settlers_3_-_ultimate_collection_1.60_*-1.bin
   into the same folder before selecting the .exe.

3. Click "Install ReSettlered III".
   The installer extracts your game files, translates S3.EXE into native
   Apple Silicon code, and installs a ready-to-play "ReSettlered III.app"
   into /Applications — no Homebrew required.
   (If Apple's Command Line Tools are not yet installed, the installer
   provides a one-click button to install them.)

Tips
----
- Press Cmd+, anytime (including in-game) to open the 5-tab Options menu
  (Widescreen, Map Zoom, Audio, Controls, and Settlers United QoL tweaks).
- Saved games, settings.ini, and logs live in:
  ~/Library/Application Support/ReSettlered3/

Legal Notice
------------
No copyrighted game files or assets are included in this disk image.
Licensed under GNU GPL v3.0 or later (see LICENSE inside the installer app).
Source: https://github.com/szabadkai/ReSettlered3
"""


def find_swiftc_and_sdk() -> tuple[str, str]:
    """Return a matching (swiftc, MacOSX.sdk) pair from the same Apple toolchain."""
    pairs = [
        (
            "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/swiftc",
            "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk",
        ),
        (
            "/Library/Developer/CommandLineTools/usr/bin/swiftc",
            "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
        ),
    ]
    for sw, sdk in pairs:
        if os.path.isfile(sw) and os.path.isdir(os.path.join(sdk, "usr", "include")):
            return sw, sdk
    try:
        sw = subprocess.check_output(["xcrun", "-f", "swiftc"], text=True, timeout=8).strip()
        sdk = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True, timeout=8).strip()
        if os.path.isfile(sw) and os.path.isdir(os.path.join(sdk, "usr", "include")):
            return sw, sdk
    except Exception:
        pass
    raise RuntimeError("Could not locate a matching swiftc and MacOSX.sdk.")


def build_installer_icon(swiftc: str, sdk: str, out_icns: Path) -> None:
    icon_src = REPO_ROOT / "installer" / "MakeInstallerIcon.swift"
    with tempfile.TemporaryDirectory(prefix="s3r-icon-") as tmp:
        icon_bin = os.path.join(tmp, "make_icon")
        png_1024 = os.path.join(tmp, "icon_1024.png")
        subprocess.run(
            [
                swiftc, "-O",
                "-sdk", sdk,
                "-target", SWIFT_TARGET,
                str(icon_src),
                "-o", icon_bin,
            ],
            check=True,
        )
        subprocess.run([icon_bin, png_1024], check=True)
        make_app.build_icns_from_png(png_1024, str(out_icns))


def audit_bundle(app_dir: Path) -> None:
    """Verify zero copyrighted files and zero external Homebrew/usr/local Mach-O references."""
    for root, _dirs, files in os.walk(app_dir):
        for fname in files:
            low = fname.lower()
            fpath = os.path.join(root, fname)
            if (
                low in FORBIDDEN_FILENAMES
                or low.startswith(FORBIDDEN_PREFIXES)
                or low.endswith(FORBIDDEN_SUFFIXES)
            ):
                raise RuntimeError(f"Legal/cleanliness audit FAILED — forbidden file in installer bundle: {fpath}")
            # Check Mach-O executables and dylibs
            if low.endswith(".dylib") or os.access(fpath, os.X_OK):
                with open(fpath, "rb") as f:
                    magic = f.read(4)
                if magic in (b"\xcf\xfa\xed\xfe", b"\xfe\xed\xfa\xcf", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"):
                    bundle_dylibs.verify_clean(fpath)


def build_installer_app(
    recomp_bin: Path,
    rt_archive: Path,
    lib_probe: Path,
    out_app: Path,
    innoextract_bin: Path | None,
) -> None:
    swiftc, sdk = find_swiftc_and_sdk()
    print(f"Using swiftc: {swiftc}")
    print(f"Using macOS SDK: {sdk}")

    if out_app.exists():
        shutil.rmtree(out_app)
    macos_dir = out_app / "Contents" / "MacOS"
    res_dir = out_app / "Contents" / "Resources"
    tools_dir = res_dir / "tools"
    sdk_dir = res_dir / "sdk"
    inc_rt_dir = sdk_dir / "include" / "runtime"
    inc_common_dir = sdk_dir / "include" / "common"
    cfg_dir = res_dir / "config"
    fw_dir = res_dir / "frameworks"

    for d in (macos_dir, tools_dir, inc_rt_dir, inc_common_dir, cfg_dir, fw_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 1. Compile native SwiftUI GUI binary
    print("Compiling Install ReSettlered III SwiftUI app...")
    gui_src = REPO_ROOT / "installer" / "InstallerApp.swift"
    gui_bin = macos_dir / "InstallReSettlered3"
    subprocess.run(
        [
            swiftc, "-O",
            "-sdk", sdk,
            "-target", SWIFT_TARGET,
            "-parse-as-library",
            str(gui_src),
            "-o", str(gui_bin),
        ],
        check=True,
    )
    os.chmod(gui_bin, 0o755)

    # 2. Info.plist and original procedural installer icon
    (out_app / "Contents" / "Info.plist").write_text(INSTALLER_PLIST, encoding="utf-8")
    print("Rendering original macOS squircle installer icon...")
    build_installer_icon(swiftc, sdk, res_dir / "AppIcon.icns")

    # 3. Copy open-source recompiler, runtime archive, headers, configs, helper scripts
    dst_recomp = tools_dir / "recomp"
    shutil.copy2(recomp_bin, dst_recomp)
    os.chmod(dst_recomp, 0o755)
    bundle_dylibs.codesign_adhoc(str(dst_recomp))

    shutil.copy2(rt_archive, sdk_dir / "libresettlered3_rt.a")
    for hdr in sorted((REPO_ROOT / "runtime").glob("*.h")):
        shutil.copy2(hdr, inc_rt_dir / hdr.name)
    for hdr in sorted((REPO_ROOT / "common").glob("*.h")):
        shutil.copy2(hdr, inc_common_dir / hdr.name)
    for cfg in sorted((REPO_ROOT / "config").glob("*.json")):
        shutil.copy2(cfg, cfg_dir / cfg.name)
    for script_name in ("build_game.py", "make_app.py", "install_maps.py"):
        dst = tools_dir / script_name
        shutil.copy2(REPO_ROOT / "tools" / script_name, dst)
        os.chmod(dst, 0o755)
    for doc_name in ("LICENSE", "CREDITS.md"):
        src_doc = REPO_ROOT / doc_name
        if src_doc.is_file():
            shutil.copy2(src_doc, res_dir / doc_name)

    # 4. Bundle and relocate runtime Frameworks (SDL3, FFmpeg, Vorbis, FreeType)
    print("Bundling and relocating runtime frameworks...")
    bundle_dylibs.bundle_dylibs(
        roots=[str(lib_probe)],
        out_dir=str(fw_dir),
        id_prefix="@rpath",
        manifest_path=str(fw_dir / "link_libs.json"),
    )

    # 5. Bundle and relocate innoextract (so end users do NOT need Homebrew)
    inno_path = str(innoextract_bin) if innoextract_bin else (shutil.which("innoextract") or "")
    if inno_path and os.path.isfile(inno_path):
        print(f"Bundling and relocating innoextract ({inno_path})...")
        inno_libs_dir = res_dir / "innoextract_libs"
        bundle_dylibs.bundle_dylibs(
            roots=[inno_path],
            out_dir=str(inno_libs_dir),
            id_prefix="@loader_path",
            copy_root_to=str(tools_dir / "innoextract"),
            root_dep_prefix="@loader_path/../innoextract_libs",
        )
    else:
        print("Warning: innoextract not found on build host; installer will rely on user's innoextract.", file=sys.stderr)

    # 6. Audit & ad-hoc sign the installer app bundle
    print("Running legal cleanliness and relocation audit...")
    audit_bundle(out_app)
    subprocess.run(
        ["codesign", "--force", "--deep", "--sign", "-", str(out_app)],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    print(f"Built clean, self-contained {out_app}")


def build_dmg(installer_app: Path, out_dmg: Path) -> None:
    if out_dmg.exists():
        out_dmg.unlink()
    out_dmg.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="s3r-dmg-") as stage_str:
        stage = Path(stage_str)
        shutil.copytree(installer_app, stage / installer_app.name, symlinks=True)
        (stage / "Read Me.txt").write_text(DMG_README, encoding="utf-8")

        icns = installer_app / "Contents" / "Resources" / "AppIcon.icns"
        if icns.is_file():
            shutil.copy2(icns, stage / ".VolumeIcon.icns")

        print(f"Creating compressed macOS disk image {out_dmg}...")
        subprocess.run(
            [
                "hdiutil", "create",
                "-volname", "ReSettlered III Installer",
                "-srcfolder", str(stage),
                "-ov",
                "-format", "UDZO",
                "-imagekey", "zlib-level=9",
                str(out_dmg),
            ],
            check=True,
        )

    size_mb = out_dmg.stat().st_size / (1024 * 1024)
    h = hashlib.sha256(out_dmg.read_bytes()).hexdigest()
    print(f"Built {out_dmg} ({size_mb:.1f} MB, SHA-256: {h})")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build Install ReSettlered III.app and optional .dmg")
    ap.add_argument("--recomp", type=Path, help="Path to built recomp binary")
    ap.add_argument("--rt-archive", type=Path, help="Path to built libresettlered3_rt.a")
    ap.add_argument("--lib-probe", type=Path, help="Path to binary linked against runtime libs")
    ap.add_argument("--out-app", type=Path, required=True, help="Output Install ReSettlered III.app path")
    ap.add_argument("--innoextract", type=Path, default=None, help="Optional explicit path to innoextract")
    ap.add_argument("--dmg", type=Path, default=None, help="Optional output .dmg path")
    ap.add_argument("--dmg-only", action="store_true", help="Only package existing --out-app into --dmg")
    args = ap.parse_args()

    if not args.dmg_only:
        if not (args.recomp and args.rt_archive and args.lib_probe):
            ap.error("--recomp, --rt-archive, and --lib-probe are required unless --dmg-only is set")
        build_installer_app(args.recomp, args.rt_archive, args.lib_probe, args.out_app, args.innoextract)
    if args.dmg is not None:
        build_dmg(args.out_app, args.dmg)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
