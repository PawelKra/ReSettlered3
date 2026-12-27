#!/usr/bin/env python3
"""Headless build & install engine invoked by Install ReSettlered III.app.

Turns a player's legal copy of The Settlers III: Ultimate Collection (GOG 1.60
offline installer .exe + -1.bin, OR an already-extracted game folder) into a
fully self-contained native Apple Silicon `ReSettlered III.app`.

Progress lines on stdout follow:
    @@PROGRESS <fraction 0..1>|<stage>|<human status message>
so the native SwiftUI installer wizard can drive its progress bar cleanly.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import glob
import hashlib
import json
import os
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

EXPECTED_SHA256_FALLBACK = "00a925cfdcfc3349b5d0f3b8a4c312f01b813e363b4464f6f3d6de17804d950b"

_cancel_event = threading.Event()
_active_procs_lock = threading.Lock()
_active_procs: set[subprocess.Popen] = set()


def _on_signal(signum: int, _frame: object) -> None:
    _cancel_event.set()
    with _active_procs_lock:
        for p in list(_active_procs):
            try:
                p.terminate()
            except OSError:
                pass


def emit_progress(frac: float, stage: str, msg: str) -> None:
    frac = max(0.0, min(1.0, frac))
    print(f"@@PROGRESS {frac:.4f}|{stage}|{msg}", flush=True)


def log(msg: str) -> None:
    print(msg, flush=True)


def run_logged(cmd: list[str], cwd: str | None = None, env: dict[str, str] | None = None) -> int:
    if _cancel_event.is_set():
        raise InterruptedError("Installation cancelled by user.")
    proc = subprocess.Popen(
        cmd,
        cwd=cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )
    with _active_procs_lock:
        _active_procs.add(proc)
    try:
        assert proc.stdout is not None
        for line in proc.stdout:
            line = line.rstrip("\r\n")
            if line:
                print(line, flush=True)
        return proc.wait()
    finally:
        with _active_procs_lock:
            _active_procs.discard(proc)


def find_sdk_path() -> str | None:
    candidates: list[str] = []
    try:
        r = subprocess.run(
            ["xcrun", "--show-sdk-path"],
            capture_output=True, text=True, timeout=8
        )
        if r.returncode == 0 and r.stdout.strip():
            candidates.append(r.stdout.strip())
    except Exception:
        pass
    candidates += [
        "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
        "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk",
    ]
    for pattern in (
        "/Library/Developer/CommandLineTools/SDKs/MacOSX*.sdk",
        "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX*.sdk",
    ):
        candidates += sorted(glob.glob(pattern), reverse=True)
    for c in candidates:
        if os.path.isdir(os.path.join(c, "usr", "include")):
            return c
    return None


def find_clang() -> str | None:
    candidates = [
        "/Library/Developer/CommandLineTools/usr/bin/clang",
        "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/clang",
        "/usr/bin/clang",
    ]
    for c in candidates:
        if not os.path.isfile(c):
            continue
        try:
            # Running real clang --version exits 0 quickly; the uninstalled /usr/bin/clang stub exits non-zero.
            r = subprocess.run([c, "--version"], capture_output=True, text=True, timeout=8)
            if r.returncode == 0 and "clang" in (r.stdout + r.stderr).lower():
                return c
        except Exception:
            pass
    return None


def find_innoextract(resources_dir: str) -> str | None:
    candidates = [
        os.path.join(resources_dir, "tools", "innoextract"),
        shutil.which("innoextract") or "",
        "/opt/homebrew/bin/innoextract",
        "/usr/local/bin/innoextract",
    ]
    for c in candidates:
        if not c or not os.path.isfile(c):
            continue
        try:
            r = subprocess.run([c, "--version"], capture_output=True, text=True, timeout=8)
            if r.returncode == 0:
                return c
        except Exception:
            pass
    return None


def find_case_insensitive(directory: str, filename: str) -> str | None:
    target = filename.lower()
    try:
        for entry in os.listdir(directory):
            if entry.lower() == target:
                return os.path.join(directory, entry)
    except OSError:
        pass
    return None


def load_s3_version_spec(resources_dir: str) -> dict:
    cfg = os.path.join(resources_dir, "config", "s3-gog-1.60.json")
    try:
        return json.loads(Path(cfg).read_text(encoding="utf-8"))
    except Exception:
        return {"sha256": EXPECTED_SHA256_FALLBACK}


def pe_matches_160(exe_path: str, spec: dict) -> bool:
    cpe = spec.get("compatible_pe")
    if not isinstance(cpe, dict):
        return False
    try:
        with open(exe_path, "rb") as f:
            head = f.read(4096)
        if len(head) < 0x100 or head[:2] != b"MZ":
            return False
        pe_off = struct.unpack_from("<I", head, 0x3C)[0]
        if pe_off + 0x60 > len(head) or head[pe_off : pe_off + 4] != b"PE\x00\x00":
            return False
        opt_off = pe_off + 24
        entry_rva = struct.unpack_from("<I", head, opt_off + 16)[0]
        image_base = struct.unpack_from("<I", head, opt_off + 28)[0]
        size_of_image = struct.unpack_from("<I", head, opt_off + 56)[0]
        return (
            image_base == int(str(cpe["image_base"]), 0)
            and entry_rva == int(str(cpe["entry_rva"]), 0)
            and size_of_image == int(str(cpe["size_of_image"]), 0)
        )
    except Exception:
        return False


def verify_s3_exe(exe_path: str, resources_dir: str) -> tuple[bool, str, str]:
    """Return (ok, label, sha256)."""
    spec = load_s3_version_spec(resources_dir)
    got = sha256_file(exe_path)
    primary = str(spec.get("sha256") or EXPECTED_SHA256_FALLBACK).lower()
    if got == primary:
        return True, "GOG 1.60", got
    for alt in spec.get("sha256_alt") or []:
        if got == str(alt).lower():
            return True, "1.60 Gold/Multi", got
    if pe_matches_160(exe_path, spec):
        return True, "1.60 compatible", got
    return False, primary, got


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().lower()


def inspect_source(source_path: str, resources_dir: str) -> dict:
    """Validate user-selected GOG .exe installer or existing game folder."""
    p = os.path.abspath(source_path)
    if not os.path.exists(p):
        return {"ok": False, "kind": "missing", "summary": "", "error": "Selected file or folder does not exist."}

    # If user picked S3.EXE directly, treat its parent folder as game_data
    if os.path.isfile(p) and os.path.basename(p).lower() == "s3.exe":
        p = os.path.dirname(p)

    if os.path.isdir(p):
        s3 = find_case_insensitive(p, "S3.EXE")
        if not s3 and os.path.isdir(os.path.join(p, "app")):
            s3 = find_case_insensitive(os.path.join(p, "app"), "S3.EXE")
        if not s3:
            return {
                "ok": False,
                "kind": "folder",
                "summary": os.path.basename(p),
                "error": "No S3.EXE found in that folder. Pick your extracted Settlers III folder or GOG setup .exe.",
            }
        ok_s3, label_s3, got = verify_s3_exe(s3, resources_dir)
        if not ok_s3:
            return {
                "ok": False,
                "kind": "folder",
                "summary": os.path.basename(p),
                "error": (
                    "Found S3.EXE, but it is not a supported Settlers III 1.60 binary "
                    f"(SHA-256 mismatch: {got[:12]}… != {label_s3[:12]}…)."
                ),
            }
        return {
            "ok": True,
            "kind": "folder",
            "summary": f"{os.path.basename(p)} (S3.EXE verified — {label_s3})",
            "error": "",
        }

    # Otherwise check if it's a GOG Inno Setup installer .exe
    lower = os.path.basename(p).lower()
    if lower.endswith(".exe"):
        parent = os.path.dirname(p)
        stem = os.path.splitext(os.path.basename(p))[0]
        bin_direct = os.path.join(parent, f"{stem}-1.bin")
        bins = [bin_direct] if os.path.isfile(bin_direct) else sorted(glob.glob(os.path.join(parent, "*-1.bin")))
        if "patch" in lower and not bins:
            return {
                "ok": False,
                "kind": "exe",
                "summary": os.path.basename(p),
                "error": "That looks like a patch file rather than the full offline installer. Pick setup_the_settlers_3_-_ultimate_collection_1.60_*.exe.",
            }
        if not bins:
            return {
                "ok": False,
                "kind": "exe",
                "summary": os.path.basename(p),
                "error": (
                    f"Missing matching *-1.bin archive in {parent}. "
                    "Download BOTH the .exe and -1.bin files from GOG Offline Backup Game Installers into the same folder."
                ),
            }
        bin_mb = os.path.getsize(bins[0]) / (1024 * 1024)
        return {
            "ok": True,
            "kind": "exe",
            "summary": f"{os.path.basename(p)} (+ {os.path.basename(bins[0])}, {bin_mb:.0f} MB)",
            "error": "",
        }

    return {
        "ok": False,
        "kind": "unknown",
        "summary": os.path.basename(p),
        "error": "Please select the GOG offline installer (.exe) or an extracted Settlers III folder containing S3.EXE.",
    }


def normalize_extracted_game_dir(raw_dir: str) -> str:
    """Ensure S3.EXE and app/*.DAT sit at the root of the game directory."""
    game_dir = raw_dir
    if not find_case_insensitive(game_dir, "S3.EXE"):
        app_sub = find_case_insensitive(game_dir, "app")
        if app_sub and os.path.isdir(app_sub) and find_case_insensitive(app_sub, "S3.EXE"):
            game_dir = app_sub

    # Copy app/*.DAT into game_dir root if present (matches README step 3)
    app_dir = find_case_insensitive(game_dir, "app")
    if app_dir and os.path.isdir(app_dir):
        copied = 0
        for entry in os.listdir(app_dir):
            if entry.lower().endswith(".dat"):
                src = os.path.join(app_dir, entry)
                dst = os.path.join(game_dir, entry)
                if os.path.isfile(src) and not os.path.exists(dst):
                    shutil.copy2(src, dst)
                    copied += 1
        if copied:
            log(f"Copied {copied} .DAT file(s) from app/ into game folder root.")
    return game_dir


def copy_app_to_dest(staged_app: str, dest_app: str) -> None:
    """Atomically install staged_app to dest_app, prompting for admin rights only if needed."""
    dest_app = os.path.abspath(dest_app)
    dest_parent = os.path.dirname(dest_app)
    os.makedirs(dest_parent, exist_ok=True) if os.access(os.path.dirname(dest_parent) or "/", os.W_OK) else None

    if os.path.isdir(dest_parent) and os.access(dest_parent, os.W_OK):
        backup = None
        if os.path.exists(dest_app):
            backup = f"{dest_app}.old-{os.getpid()}"
            if os.path.exists(backup):
                shutil.rmtree(backup)
            os.rename(dest_app, backup)
        try:
            shutil.move(staged_app, dest_app)
            if backup and os.path.exists(backup):
                shutil.rmtree(backup, ignore_errors=True)
        except Exception:
            if backup and os.path.exists(backup) and not os.path.exists(dest_app):
                os.rename(backup, dest_app)
            raise
        return

    # Need macOS admin authorization (standard native Touch ID / password dialog)
    log(f"Requesting administrator permission to install into {dest_parent}...")
    sh_cmd = (
        f"rm -rf {shlex.quote(dest_app)} && "
        f"cp -R {shlex.quote(staged_app)} {shlex.quote(dest_app)} && "
        f"xattr -dr com.apple.quarantine {shlex.quote(dest_app)} 2>/dev/null || true"
    )
    applescript = f'do shell script "{sh_cmd.replace(chr(92), chr(92)*2).replace(chr(34), chr(92)+chr(34))}" with administrator privileges'
    r = subprocess.run(["/usr/bin/osascript", "-e", applescript], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"Could not install into {dest_app}: {r.stderr.strip() or 'cancelled by user'}")


def install_game(args: argparse.Namespace) -> int:
    resources = os.path.abspath(args.resources)
    dest_app = os.path.abspath(args.dest)

    emit_progress(0.01, "check", "Checking compiler and tools...")
    clang = find_clang()
    if not clang:
        raise RuntimeError(
            "Apple C compiler (clang) not found. Click 'Install Command Line Tools' first, then try again."
        )
    sdk = find_sdk_path()
    if not sdk:
        raise RuntimeError(
            "macOS SDK headers not found. Please install Xcode Command Line Tools (`xcode-select --install`)."
        )
    log(f"Compiler: {clang}")
    log(f"macOS SDK: {sdk}")

    recomp_bin = os.path.join(resources, "tools", "recomp")
    make_app_py = os.path.join(resources, "tools", "make_app.py")
    install_maps_py = os.path.join(resources, "tools", "install_maps.py")
    rt_archive = os.path.join(resources, "sdk", "libresettlered3_rt.a")
    inc_runtime = os.path.join(resources, "sdk", "include", "runtime")
    inc_common = os.path.join(resources, "sdk", "include", "common")
    config_dir = os.path.join(resources, "config")
    frameworks_dir = os.path.join(resources, "frameworks")
    manifest_path = os.path.join(frameworks_dir, "link_libs.json")

    for req in (recomp_bin, make_app_py, rt_archive, config_dir, manifest_path):
        if not os.path.exists(req):
            raise RuntimeError(f"Installer bundle is incomplete (missing {req}).")

    src_info = inspect_source(args.source, resources)
    if not src_info["ok"]:
        raise RuntimeError(src_info["error"])

    with tempfile.TemporaryDirectory(prefix="resettlered3-build-") as work:
        log(f"Working directory: {work}")

        # ---- Stage 1: Extract or stage game data ----
        if src_info["kind"] == "exe":
            inno = find_innoextract(resources)
            if not inno:
                raise RuntimeError(
                    "innoextract could not run on this macOS version. Install it via Homebrew (`brew install innoextract`) or pick an already-extracted game folder."
                )
            emit_progress(0.05, "extract", "Extracting GOG Settlers III installer (this takes ~10–20s)...")
            raw_game = os.path.join(work, "game_data")
            os.makedirs(raw_game, exist_ok=True)
            log(f"Running {inno} --gog -d {raw_game} {args.source}")
            rc = run_logged([inno, "--gog", "--silent", "-d", raw_game, os.path.abspath(args.source)])
            if rc != 0:
                raise RuntimeError(f"innoextract failed (exit code {rc}). Check that both the .exe and -1.bin files are intact.")
            game_dir = normalize_extracted_game_dir(raw_game)
        else:
            emit_progress(0.05, "extract", "Verifying existing Settlers III game folder...")
            src_dir = os.path.abspath(args.source)
            if os.path.isfile(src_dir):
                src_dir = os.path.dirname(src_dir)
            if args.bundle_game_data:
                game_dir = os.path.join(work, "game_data")
                shutil.copytree(src_dir, game_dir)
                game_dir = normalize_extracted_game_dir(game_dir)
            else:
                game_dir = src_dir
                if not find_case_insensitive(game_dir, "S3.EXE") and os.path.isdir(os.path.join(game_dir, "app")):
                    game_dir = os.path.join(game_dir, "app")

        emit_progress(0.18, "extract", "Verifying S3.EXE (Settlers III 1.60)...")
        s3_exe = find_case_insensitive(game_dir, "S3.EXE")
        if not s3_exe:
            raise RuntimeError("S3.EXE was not found after extraction.")
        ok_s3, label_s3, got_sha = verify_s3_exe(s3_exe, resources)
        log(f"S3.EXE SHA-256: {got_sha} ({label_s3 if ok_s3 else 'unsupported'})")
        if not ok_s3:
            raise RuntimeError(
                f"Unsupported S3.EXE version!\nExpected Settlers III 1.60 Ultimate Collection / Gold ({label_s3[:16]}…), "
                f"but found {got_sha[:16]}…."
            )

        # ---- Stage 2: Recompile S3.EXE -> C ----
        emit_progress(0.22, "recomp", "Translating S3.EXE x86 code to native C...")
        gen_dir = os.path.join(work, "gen")
        os.makedirs(gen_dir, exist_ok=True)
        rc = run_logged([recomp_bin, game_dir, gen_dir, config_dir])
        if rc != 0:
            raise RuntimeError(f"Static recompiler failed (exit code {rc}).")

        gen_srcs = sorted(glob.glob(os.path.join(gen_dir, "*.c"))) + sorted(
            glob.glob(os.path.join(gen_dir, "hot", "code_*.c"))
        )
        if not gen_srcs:
            raise RuntimeError("Recompiler produced no generated C files.")
        log(f"Generated {len(gen_srcs)} C translation units.")

        # ---- Stage 3: Parallel compile gen/*.c -> .o ----
        obj_dir = os.path.join(work, "obj")
        os.makedirs(obj_dir, exist_ok=True)
        jobs = max(1, os.cpu_count() or 4)
        total = len(gen_srcs)
        emit_progress(0.30, "compile", f"Compiling native Apple Silicon code (0/{total}) using {jobs} cores...")

        common_cflags = [
            clang,
            "-O1",
            "-isysroot", sdk,
            "-std=gnu11",
            "-fno-strict-aliasing",
            "-fwrapv",
            "-w",
            f"-I{inc_runtime}",
            f"-I{inc_common}",
            f"-I{gen_dir}",
        ]

        def compile_one(src: str) -> str:
            if _cancel_event.is_set():
                raise InterruptedError("Installation cancelled by user.")
            rel = os.path.relpath(src, gen_dir).replace(os.sep, "_")
            obj = os.path.join(obj_dir, rel + ".o")
            proc = subprocess.Popen(
                common_cflags + ["-c", src, "-o", obj],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                errors="replace",
            )
            with _active_procs_lock:
                _active_procs.add(proc)
            try:
                out, _ = proc.communicate()
                if proc.returncode != 0:
                    raise RuntimeError(f"Failed compiling {os.path.basename(src)}:\n{out}")
                return obj
            finally:
                with _active_procs_lock:
                    _active_procs.discard(proc)

        objs: list[str] = []
        done = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
            futs = [ex.submit(compile_one, s) for s in gen_srcs]
            for fut in concurrent.futures.as_completed(futs):
                objs.append(fut.result())
                done += 1
                if done == total or done % 3 == 0:
                    frac = 0.30 + 0.52 * (done / total)
                    emit_progress(frac, "compile", f"Compiling native Apple Silicon code ({done}/{total})...")
        objs.sort()

        # ---- Stage 4: Link native arm64 executable ----
        emit_progress(0.83, "link", "Linking native ReSettlered III binary...")
        manifest = json.loads(Path(manifest_path).read_text(encoding="utf-8"))
        direct_lib_paths = [os.path.join(frameworks_dir, lib) for lib in manifest["direct_libs"]]
        for lp in direct_lib_paths:
            if not os.path.isfile(lp):
                raise RuntimeError(f"Missing bundled runtime library: {lp}")

        rsp_path = os.path.join(work, "objs.rsp")
        Path(rsp_path).write_text("\n".join(objs) + "\n", encoding="utf-8")

        out_bin = os.path.join(work, "resettlered3")
        link_cmd = [
            clang,
            "-isysroot", sdk,
            "-o", out_bin,
            f"@{rsp_path}",
            f"-Wl,-force_load,{rt_archive}",
            *direct_lib_paths,
            "-Wl,-rpath,@executable_path/../Frameworks",
            "-lm",
            "-lpthread",
        ]
        rc = run_logged(link_cmd)
        if rc != 0:
            raise RuntimeError(f"Linking failed (exit code {rc}).")

        # Verify zero Homebrew paths leaked into binary
        otool_out = subprocess.check_output(["otool", "-L", out_bin], text=True)
        for line in otool_out.splitlines()[1:]:
            dep = line.strip().split(" (")[0]
            if dep.startswith(("/opt/homebrew", "/usr/local", "/opt/local")):
                raise RuntimeError(f"Linked binary unexpectedly references external library: {dep}")
        log("Verified linked binary uses only bundled Frameworks and system libraries.")

        # ---- Stage 5: Package .app bundle & install ----
        emit_progress(0.89, "package", "Creating ReSettlered III.app with squircle icon...")
        staged_app = os.path.join(work, "ReSettlered III.app")
        make_cmd = [
            sys.executable,
            make_app_py,
            out_bin,
            game_dir,
            staged_app,
            "--frameworks", frameworks_dir,
        ]
        if args.bundle_game_data:
            make_cmd.append("--bundle-game-data")
        rc = run_logged(make_cmd)
        if rc != 0:
            raise RuntimeError(f"App packaging failed (exit code {rc}).")

        if not args.bundle_game_data:
            pref_dir = os.path.expanduser("~/Library/Application Support/ReSettlered3")
            os.makedirs(pref_dir, exist_ok=True)
            if src_info["kind"] == "exe":
                ext_game = os.path.join(pref_dir, "game_data")
                emit_progress(0.92, "package", f"Installing game data into {ext_game}...")
                if os.path.exists(ext_game):
                    shutil.rmtree(ext_game)
                shutil.copytree(game_dir, ext_game)
                Path(os.path.join(pref_dir, "game_dir.txt")).write_text(ext_game + "\n", encoding="utf-8")
            else:
                Path(os.path.join(pref_dir, "game_dir.txt")).write_text(game_dir + "\n", encoding="utf-8")

        emit_progress(0.94, "package", f"Installing to {dest_app}...")
        copy_app_to_dest(staged_app, dest_app)

        # ---- Stage 6: Optional Settlers United community starter maps ----
        if args.install_maps and os.path.isfile(install_maps_py):
            emit_progress(0.96, "maps", "Downloading Settlers United starter community maps...")
            maps_dest = os.path.expanduser("~/Library/Application Support/ReSettlered3/Map/User")
            rc = run_logged([sys.executable, install_maps_py, "--dest", maps_dest, "--limit", "12"])
            if rc != 0:
                log("Warning: Could not download optional community maps (offline or GitHub unreachable). Skipping.")

        emit_progress(1.0, "done", f"ReSettlered III installed successfully at {dest_app}")
        return 0


def main() -> int:
    signal.signal(signal.SIGTERM, _on_signal)
    signal.signal(signal.SIGINT, _on_signal)

    ap = argparse.ArgumentParser(description="Build and install ReSettlered III.app from a player's GOG copy.")
    ap.add_argument("--resources", required=True, help="Path to Installer app Contents/Resources directory")
    ap.add_argument("--source", default="", help="Path to GOG offline installer .exe or extracted game folder")
    ap.add_argument("--dest", default="/Applications/ReSettlered III.app", help="Destination .app path")
    ap.add_argument("--bundle-game-data", action="store_true", help="Bundle game data inside ReSettlered III.app")
    ap.add_argument("--install-maps", action="store_true", help="Install 12 starter community maps")
    ap.add_argument("--check-only", action="store_true", help="Print environment/source check JSON and exit")
    args = ap.parse_args()

    if args.check_only:
        clang = find_clang()
        sdk = find_sdk_path()
        inno = find_innoextract(os.path.abspath(args.resources))
        result = {
            "clang_ok": bool(clang and sdk),
            "clang_path": clang or "",
            "sdk_path": sdk or "",
            "innoextract_ok": bool(inno),
            "innoextract_path": inno or "",
        }
        if args.source:
            result["source"] = inspect_source(args.source, os.path.abspath(args.resources))
        print(json.dumps(result))
        return 0

    if not args.source:
        print("Error: --source is required.", file=sys.stderr)
        return 1

    try:
        return install_game(args)
    except InterruptedError as exc:
        log(f"Cancelled: {exc}")
        return 130
    except Exception as exc:
        log(f"ERROR: {exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
