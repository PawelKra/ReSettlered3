#!/usr/bin/env python3
"""Collect and relocate non-system macOS dylibs so binaries are 100% self-contained.

Copies every transitive non-system Mach-O dependency into an output directory,
rewrites LC_ID_DYLIB and LC_LOAD_DYLIB entries to @rpath / @loader_path, strips
Homebrew LC_RPATHs, re-signs all Mach-O binaries ad-hoc, and verifies zero
external (/opt/homebrew, /usr/local, etc.) references remain.
"""
from __future__ import annotations

import argparse
import collections
import json
import os
import shutil
import stat
import subprocess
import sys
from pathlib import Path

SYSTEM_PREFIXES = ("/usr/lib/", "/System/")
FORBIDDEN_PREFIXES = ("/opt/homebrew", "/usr/local", "/opt/local", "/nix")


def run_out(cmd: list[str]) -> str:
    return subprocess.check_output(cmd, text=True, stderr=subprocess.PIPE)


def get_rpaths(path: str) -> list[str]:
    out = run_out(["otool", "-l", path])
    rpaths: list[str] = []
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "cmd LC_RPATH" in line and i + 2 < len(lines):
            raw = lines[i + 2].strip()
            if raw.startswith("path "):
                val = raw[len("path "):].split(" (")[0]
                rpaths.append(val)
    return rpaths


def get_dylib_id(path: str) -> str | None:
    out = run_out(["otool", "-D", path]).splitlines()
    if len(out) >= 2 and out[1].strip():
        return out[1].strip()
    return None


def get_deps(path: str) -> list[str]:
    own_id = get_dylib_id(path)
    out = run_out(["otool", "-L", path]).splitlines()
    deps: list[str] = []
    for line in out[1:]:
        dep = line.strip().split(" (")[0]
        if not dep or dep == own_id:
            continue
        deps.append(dep)
    return deps


def resolve_dep(dep: str, owner_real: str, rpaths: list[str], extra_dirs: list[str]) -> str | None:
    if dep.startswith(SYSTEM_PREFIXES):
        return None
    owner_dir = os.path.dirname(owner_real)
    candidates: list[str] = []
    if dep.startswith("@loader_path/"):
        candidates.append(os.path.normpath(os.path.join(owner_dir, dep[len("@loader_path/"):])))
    elif dep.startswith("@executable_path/"):
        candidates.append(os.path.normpath(os.path.join(owner_dir, dep[len("@executable_path/"):])))
    elif dep.startswith("@rpath/"):
        rel = dep[len("@rpath/"):]
        for rp in rpaths:
            if rp.startswith("@loader_path/"):
                base = os.path.normpath(os.path.join(owner_dir, rp[len("@loader_path/"):]))
            elif rp == "@loader_path":
                base = owner_dir
            else:
                base = rp
            candidates.append(os.path.normpath(os.path.join(base, rel)))
        candidates.append(os.path.join(owner_dir, rel))
        for d in extra_dirs:
            candidates.append(os.path.join(d, rel))
    else:
        candidates.append(dep)

    for cand in candidates:
        if os.path.exists(cand):
            return os.path.realpath(cand)
    return None


def collect_closure(
    roots: list[str],
    extra_dirs: list[str],
) -> tuple[dict[str, str], dict[str, list[tuple[str, str]]], list[str]]:
    """Return (real_to_name, owner_real_to_dep_edges, direct_root_lib_names)."""
    seen: set[str] = set()
    q: collections.deque[str] = collections.deque()
    real_to_name: dict[str, str] = {}
    used_names: dict[str, str] = {}
    edges: dict[str, list[tuple[str, str]]] = {}
    direct_libs: list[str] = []

    root_reals = {os.path.realpath(r) for r in roots}
    for r in roots:
        q.append(os.path.realpath(r))

    while q:
        cur = q.popleft()
        if cur in seen:
            continue
        seen.add(cur)
        rpaths = get_rpaths(cur)
        cur_edges: list[tuple[str, str]] = []
        for dep in get_deps(cur):
            if dep.startswith(SYSTEM_PREFIXES):
                continue
            resolved = resolve_dep(dep, cur, rpaths, extra_dirs)
            if not resolved:
                raise RuntimeError(f"Could not resolve dependency {dep!r} of {cur}")
            name = os.path.basename(resolved)
            if name in used_names and used_names[name] != resolved:
                raise RuntimeError(f"Duplicate dylib basename {name}: {used_names[name]} vs {resolved}")
            used_names[name] = resolved
            real_to_name[resolved] = name
            cur_edges.append((dep, name))
            if cur in root_reals and name not in direct_libs:
                direct_libs.append(name)
            if resolved not in seen:
                q.append(resolved)
        edges[cur] = cur_edges

    return real_to_name, edges, direct_libs


def chmod_writable(path: str) -> None:
    st = os.stat(path)
    os.chmod(path, st.st_mode | stat.S_IWUSR | stat.S_IRUSR | stat.S_IXUSR)


def codesign_adhoc(path: str) -> None:
    subprocess.run(
        ["codesign", "--force", "--sign", "-", path],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def strip_external_rpaths(path: str) -> None:
    for rp in get_rpaths(path):
        if rp.startswith(FORBIDDEN_PREFIXES):
            subprocess.run(
                ["install_name_tool", "-delete_rpath", rp, path],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )


def verify_clean(path: str) -> None:
    for dep in get_deps(path):
        if dep.startswith(FORBIDDEN_PREFIXES):
            raise RuntimeError(f"Verification failed: {path} still references {dep}")
    for rp in get_rpaths(path):
        if rp.startswith(FORBIDDEN_PREFIXES):
            raise RuntimeError(f"Verification failed: {path} still has LC_RPATH {rp}")


def bundle_dylibs(
    roots: list[str],
    out_dir: str,
    id_prefix: str = "@rpath",
    copy_root_to: str | None = None,
    root_dep_prefix: str = "@rpath",
    manifest_path: str | None = None,
) -> list[str]:
    extra_dirs = ["/opt/homebrew/lib", "/usr/local/lib"]
    real_to_name, edges, direct_libs = collect_closure(roots, extra_dirs)

    os.makedirs(out_dir, exist_ok=True)
    for real_path, name in sorted(real_to_name.items(), key=lambda kv: kv[1]):
        dst = os.path.join(out_dir, name)
        shutil.copy2(real_path, dst)
        chmod_writable(dst)

        cmd = ["install_name_tool", "-id", f"{id_prefix}/{name}"]
        seen_changes: set[str] = set()
        for orig_dep, dep_name in edges.get(real_path, []):
            if orig_dep in seen_changes:
                continue
            seen_changes.add(orig_dep)
            target = f"@loader_path/{dep_name}"
            if orig_dep != target:
                cmd += ["-change", orig_dep, target]
        cmd.append(dst)
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        strip_external_rpaths(dst)
        codesign_adhoc(dst)
        verify_clean(dst)

    if copy_root_to is not None:
        if len(roots) != 1:
            raise ValueError("--copy-root-to requires exactly one root binary")
        root_real = os.path.realpath(roots[0])
        os.makedirs(os.path.dirname(os.path.abspath(copy_root_to)), exist_ok=True)
        shutil.copy2(root_real, copy_root_to)
        chmod_writable(copy_root_to)
        cmd = ["install_name_tool"]
        seen_changes = set()
        for orig_dep, dep_name in edges.get(root_real, []):
            if orig_dep in seen_changes:
                continue
            seen_changes.add(orig_dep)
            target = f"{root_dep_prefix}/{dep_name}"
            if orig_dep != target:
                cmd += ["-change", orig_dep, target]
        if len(cmd) > 1:
            cmd.append(copy_root_to)
            subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        strip_external_rpaths(copy_root_to)
        codesign_adhoc(copy_root_to)
        verify_clean(copy_root_to)

    if manifest_path is not None:
        os.makedirs(os.path.dirname(os.path.abspath(manifest_path)), exist_ok=True)
        payload = {
            "direct_libs": direct_libs,
            "all_libs": sorted(real_to_name.values()),
        }
        Path(manifest_path).write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    return direct_libs


def main() -> int:
    ap = argparse.ArgumentParser(description="Bundle and relocate macOS dylibs for standalone apps.")
    ap.add_argument("roots", nargs="+", help="Root Mach-O binary(ies) to inspect")
    ap.add_argument("--out-dir", required=True, help="Output directory for relocated dylibs")
    ap.add_argument("--id-prefix", default="@rpath", help="Install-name prefix for dylibs (default: @rpath)")
    ap.add_argument("--copy-root-to", help="Also copy and relocate the single root binary to this path")
    ap.add_argument("--root-dep-prefix", default="@rpath",
                    help="Dependency prefix for relocated root binary (e.g. @loader_path/../innoextract_libs)")
    ap.add_argument("--manifest", help="Write JSON manifest of direct_libs and all_libs to this path")
    args = ap.parse_args()

    direct = bundle_dylibs(
        roots=args.roots,
        out_dir=args.out_dir,
        id_prefix=args.id_prefix,
        copy_root_to=args.copy_root_to,
        root_dep_prefix=args.root_dep_prefix,
        manifest_path=args.manifest,
    )
    print(f"Bundled {len(os.listdir(args.out_dir))} dylib(s) into {args.out_dir} (direct: {len(direct)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
