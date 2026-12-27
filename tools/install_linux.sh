#!/usr/bin/env bash
# ReSettlered III installer for Linux & Steam Deck (x86_64 / arm64).
# Usage:
#   ./tools/install_linux.sh /path/to/setup_the_settlers_3_-_ultimate_collection_1.60_*.exe
#   ./tools/install_linux.sh /path/to/existing_game_data_folder
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTALL_ROOT="${XDG_DATA_HOME:-$HOME/.local/share}/ReSettlered3"
BIN_DIR="$HOME/.local/bin"
APP_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
ICON_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/256x256/apps"

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 <GOG-installer.exe | existing-game-folder>" >&2
    exit 1
fi
SOURCE="$1"

# 1. Verify build tools & pkg-config libraries
missing=()
for cmd in cc make pkg-config; do
    command -v "$cmd" >/dev/null 2>&1 || missing+=("$cmd")
done
for lib in sdl3 vorbisfile libavformat libavcodec libswscale libswresample libavutil freetype2; do
    pkg-config --exists "$lib" 2>/dev/null || missing+=("$lib")
done
if [[ -f "$SOURCE" && "${SOURCE,,}" == *.exe ]]; then
    command -v innoextract >/dev/null 2>&1 || missing+=("innoextract")
fi

if [[ ${#missing[@]} -gt 0 ]]; then
    echo "Missing prerequisites: ${missing[*]}" >&2
    echo "" >&2
    echo "Install them via your package manager, for example:" >&2
    echo "  Ubuntu/Debian: sudo apt install build-essential pkg-config libsdl3-dev libvorbis-dev libavformat-dev libavcodec-dev libswscale-dev libswresample-dev libavutil-dev libfreetype-dev innoextract curl" >&2
    echo "  Fedora:        sudo dnf install gcc make pkgconf-pkg-config SDL3-devel libvorbis-devel ffmpeg-free-devel freetype-devel innoextract curl" >&2
    echo "  Arch/SteamOS:  sudo pacman -S base-devel pkgconf sdl3 libvorbis ffmpeg freetype2 innoextract curl" >&2
    exit 1
fi

# 2. Extract or stage game data
GAME_DEST="$INSTALL_ROOT/game_data"
mkdir -p "$INSTALL_ROOT" "$BIN_DIR" "$APP_DIR" "$ICON_DIR"

if [[ -f "$SOURCE" && "${SOURCE,,}" == *.exe && "$(basename "${SOURCE,,}")" != "s3.exe" ]]; then
    echo "Extracting GOG installer into $GAME_DEST ..."
    rm -rf "$GAME_DEST"
    mkdir -p "$GAME_DEST"
    innoextract --gog --silent -d "$GAME_DEST" "$SOURCE"
    if [[ -d "$GAME_DEST/app" ]]; then
        cp -n "$GAME_DEST"/app/*.DAT "$GAME_DEST/" 2>/dev/null || true
        cp -n "$GAME_DEST"/app/*.dat "$GAME_DEST/" 2>/dev/null || true
    fi
else
    SRC_DIR="$SOURCE"
    [[ -f "$SRC_DIR" ]] && SRC_DIR="$(dirname "$SRC_DIR")"
    echo "Using existing game folder: $SRC_DIR"
    if [[ "$(realpath "$SRC_DIR")" != "$(realpath -m "$GAME_DEST")" ]]; then
        rm -rf "$GAME_DEST"
        cp -a "$SRC_DIR" "$GAME_DEST"
    fi
    if [[ -d "$GAME_DEST/app" ]]; then
        cp -n "$GAME_DEST"/app/*.DAT "$GAME_DEST/" 2>/dev/null || true
        cp -n "$GAME_DEST"/app/*.dat "$GAME_DEST/" 2>/dev/null || true
    fi
fi

# 3. Compile native binary against the player's game_data
echo "Recompiling S3.EXE and building native ReSettlered III binary..."
make -C "$REPO_DIR" GAME="$GAME_DEST" all

# 4. Install executable, launcher wrapper, icon, and .desktop shortcut
install -m 755 "$REPO_DIR/build/resettlered3" "$INSTALL_ROOT/resettlered3-bin"
cat > "$BIN_DIR/resettlered3" <<EOF
#!/usr/bin/env bash
exec "$INSTALL_ROOT/resettlered3-bin" -g "$GAME_DEST" "\$@"
EOF
chmod 755 "$BIN_DIR/resettlered3"

# Extract PNG icon from GOG .ico if present
python3 - "$GAME_DEST" "$ICON_DIR/resettlered3.png" <<'PY' || true
import glob, os, struct, sys
gdir, out_png = sys.argv[1], sys.argv[2]
for ico in sorted(glob.glob(os.path.join(gdir, "goggame-*.ico"))):
    data = open(ico, "rb").read()
    if len(data) < 6: continue
    _, t, n = struct.unpack_from("<HHH", data, 0)
    best = None
    for i in range(n):
        w, h, _, _, _, bpp, sz, off = struct.unpack_from("<BBBBHHII", data, 6 + i * 16)
        blob = data[off:off+sz]
        if blob[:8] == b"\x89PNG\r\n\x1a\n":
            sc = ((w or 256) * (h or 256), bpp)
            if best is None or sc > best[0]:
                best = (sc, blob)
    if best:
        open(out_png, "wb").write(best[1])
        break
PY

cat > "$APP_DIR/resettlered3.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=ReSettlered III
Comment=Native static recompilation of The Settlers III: Ultimate Collection
Exec=$BIN_DIR/resettlered3
Icon=resettlered3
Terminal=false
Categories=Game;StrategyGame;
EOF

echo ""
echo "ReSettlered III installed successfully!"
echo "  Run:      $BIN_DIR/resettlered3"
echo "  Desktop:  $APP_DIR/resettlered3.desktop"
echo "  Steam Deck: Add $BIN_DIR/resettlered3 as a Non-Steam Game in Desktop Mode."
