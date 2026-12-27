# ReSettlered III

A native macOS (Apple Silicon `arm64`) static recompilation of **The Settlers III: Ultimate Collection (GOG 1.60)**, translating `S3.EXE` statically from x86 to C and running it against a native Win32 / DirectDraw / DirectSound / DirectInput / SDL3 / OGG Vorbis / FFmpeg / FreeType runtime—no Wine, Rosetta, or virtual machine required.

![Widescreen Gameplay](docs/screenshots/gameplay-widescreen.png)

> **Note:** No copyrighted game files or assets are included in this repository. You must supply your own legal copy of *The Settlers III: Ultimate Collection* (GOG 1.60).

## Screenshots

| Main Menu (FreeType Fonts & Native Options Button) | Built-in Options Menu (`Cmd+,` anytime) |
| :---: | :---: |
| ![Main Menu](docs/screenshots/main-menu.png) | ![Options Menu](docs/screenshots/options-menu.png) |

## Features

- **Native Apple Silicon (`arm64`) binary & macOS `.app` bundle** with a full-bleed macOS squircle icon extracted from your game files (`make app`).
- **Widescreen gameplay**: Expands the `1024×768` game mode horizontally to match your display aspect ratio (e.g., `1184×768` on MacBook displays, `1368×768` on 16:9, up to `1920×768`) while keeping the `216×768` sidebar pixel-perfect and menus/cutscenes at their native aspect ratios.
- **Crisp typography**: FreeType bytecode-hinted anti-aliased rendering for menus and dialogs, plus monochrome-hinted 1-bpp rendering for in-game HUD and tutorial text.
- **Built-in Options Menu**: Accessible from the **Options** button on the Main Menu or anytime (including in-game) via `Cmd+,`. Changes apply live and persist automatically to `settings.ini`.
- **Full video & audio support**: Indeo 5 AVI intro and campaign cutscenes (via FFmpeg), mission briefing voiceovers, DirectSound SFX with master volume control, and full OGG Vorbis CD soundtrack (`MUSIC/Track02.ogg`–`Track14.ogg`).
- **Modern macOS ergonomics**: Two-finger trackpad 2D map panning, RMB/middle-click camera drag, optional screen-edge scrolling, `Cmd+F` borderless fullscreen, mute when unfocused, smooth `1×`–`4×` fast-forward, and periodic single-player autosave + `Cmd+S` quicksave.

---

## Installation (macOS Apple Silicon)

### 1. Prerequisites

Install Xcode Command Line Tools (if not already installed) and the required libraries via [Homebrew](https://brew.sh):

```sh
xcode-select --install
brew install sdl3 libvorbis ffmpeg freetype innoextract
```

You also need the **GOG offline backup installer** for *The Settlers III: Ultimate Collection* (version `1.60`):
- `setup_the_settlers_3_-_ultimate_collection_1.60_*.exe`
- `setup_the_settlers_3_-_ultimate_collection_1.60_*-1.bin`

### 2. Clone the Repository

```sh
git clone https://github.com/szabadkai/ReSettlered3.git
cd ReSettlered3
```

### 3. Extract Your Game Data

Extract the GOG offline installer into `game_data/` inside the repository and copy the `.DAT` files from `app/` into `game_data/`:

```sh
innoextract --gog -d game_data /path/to/setup_the_settlers_3_-_ultimate_collection_1.60_*.exe
cp game_data/app/*.DAT game_data/
```

Verify that `game_data/S3.EXE` is present (GOG 1.60 SHA-256: `00a925cfdcfc3349b5d0f3b8a4c312f01b813e363b4464f6f3d6de17804d950b`).

### 4. Build the Native macOS App

The first build runs the static x86-to-C recompiler on `game_data/S3.EXE`, compiles the generated C code and native runtime, and packages `build/ReSettlered III.app`:

```sh
make app
```

Launch the app:

```sh
open "build/ReSettlered III.app"
```

*(You can also run the CLI binary directly with `./build/resettlered3 -g game_data`.)*

If you move `ReSettlered III.app` to `/Applications`, either place your `game_data/` folder inside `ReSettlered III.app/Contents/Resources/game_data`, or simply launch the app and pick your `game_data/` folder when prompted by the native macOS folder picker.

User data (saved games, `settings.ini`, and `resettlered3.log`) is stored in:
```text
~/Library/Application Support/ReSettlered3/
```
(Override with `--user-dir DIR`.)

---

## Controls & Shortcuts

- **Options Menu**: Click **Options** on the Main Menu or press `Cmd+,` anytime (including in-game)
- **Map Panning**:
  - Two-finger trackpad swipe (smooth 2D scrolling matching macOS Natural Scrolling)
  - Right-mouse drag or middle-mouse drag
  - Arrow keys
  - Optional screen-edge scrolling (toggle in **Options → Controls**)
- **Window & macOS Shortcuts**:
  - `Cmd+F` or `Alt+Enter`: toggle borderless fullscreen
  - `Cmd+M`: minimize window
  - `Cmd+Q`: clean quit
  - Audio automatically mutes when the window loses focus (`mute_unfocused=1`)
- **Game Speed (Single-Player)**:
  - `]` / `[`: increase / decrease smooth simulation speed (`1×` / `2×` / `3×` / `4×`)
  - `\`: reset speed to `1×`
- **Saving**:
  - Automatic periodic single-player autosave into Slot 8 every 5 game minutes (`autosave=1`)
  - `Cmd+S`: immediate quicksave to the configured autosave slot
  - `Cmd+Shift+A`: cycle autosave interval live (`Off` / `2 min` / `5 min` / `10 min` / `15 min`)
- **Audio**:
  - `Cmd+-` / `Cmd+=`: decrease / increase music volume in 10% steps
  - `Cmd+Shift+M`: mute / unmute music
  - Independent SFX, Music, and Cutscene volume sliders in **Options → Audio**
- **Resolution (In-Game)**:
  - `F1` / `F2` / `F3`: switch between `640×480`, `800×600`, and widescreen (`W×768`)

## Configuration (`settings.ini` or `--set KEY=VALUE`)

All options below can be configured from the in-game **Options** menu (`Cmd+,`), edited in `~/Library/Application Support/ReSettlered3/settings.ini`, or overridden on the command line with `--set KEY=VALUE`:

| Setting | Default | Description |
| --- | --- | --- |
| `display_mode` | `2` | `0` = Fullscreen, `1` = Borderless, `2` = Windowed |
| `widescreen` | `1` | Expand Mode 3 (`1024×768`) horizontally to match display aspect ratio |
| `display_width` | `0` | Custom widescreen width (`1024`–`1920`, `0` = auto from display) |
| `display_height` | `0` | Custom height (`768` recommended, `0` = `768`) |
| `sharp_scaling` | `1` | Crisp pixel-art upscaling on Retina displays |
| `vsync` | `1` | Sync presentation to display refresh |
| `show_fps` | `0` | Show frame rate / frame time overlay in top-left corner |
| `sfx_volume` | `100` | Master volume for DirectSound SFX & voices (`0`–`100`) |
| `music_volume` | `45` | CD-audio OGG soundtrack volume (`0`–`100`) |
| `cutscene_volume` | `100` | Cutscene & mission briefing voiceover volume (`0`–`100`) |
| `mute_unfocused` | `1` | Mute audio while the window is in the background |
| `two_finger_pan` | `1` | Enable two-finger trackpad map panning |
| `pan_speed` | `100` | Two-finger pan sensitivity in percent (`25`–`300`) |
| `middle_scroll` | `1` | Middle mouse button acts like right-drag for panning |
| `edge_scroll` | `0` | Enable screen-edge mouse scrolling (works alongside RMB drag) |
| `autosave` | `1` | Enable periodic single-player autosaving |
| `autosave_minutes` | `5` | Game minutes between autosaves (`1`–`60`) |
| `autosave_slot` | `8` | Save slot (`1`–`8`) used for autosave & `Cmd+S` quicksave |
| `fast_forward` | `1` | Enable `1×`–`4×` smooth speed hotkeys (`[` / `]` / `\`) |
| `skip_intro` | `0` | Skip startup AVI cutscenes straight to the Main Menu |

### Diagnostic CLI Flags

- `--fps`: log frame rate every 5 seconds.
- `--headless --screenshot out.bmp --exit-after 5000`: headless smoke test.
- `--wav out.wav`: record audio output to a WAV file.
- `-v` / `-v -v`: verbose / trace logging.

## What Works & Known Limitations

- **Working**: Full Indeo 5 AVI intro & campaign cutscenes, mission briefing voiceovers, Main Menu & built-in Options UI, Tutorial, Base/Mission CD/Amazon Campaigns, Single Player Scenarios & Custom Maps, widescreen `W×768` + `640×480` / `800×600`, trackpad & RMB-drag panning, smooth `1×`–`4×` fast-forward, periodic autosave & quicksave, DirectSound SFX, OGG Vorbis soundtrack, and persistent saves/campaign progress.
- **Limitations**: DirectPlay multiplayer (LAN / Internet) is not implemented (`CLASS_E_CLASSNOTAVAILABLE`).

## License & Credits

Licensed under **GNU General Public License v3.0 or later (GPL-3.0-or-later)** — see [LICENSE](LICENSE) and [CREDITS.md](CREDITS.md).

- The x86-to-C static recompiler (`recomp/`), PE loader (`common/`), and Win32/DirectX/SDL3 runtime (`runtime/`) are adapted from [ReSettlered IV](https://github.com/fthomys/ReSettlered4) (`GPL-3.0-or-later`).
- *The Settlers III* (*Die Siedler III*) was developed by Blue Byte and is published by Ubisoft. This project is an independent open-source engine reimplementation and is not affiliated with or endorsed by Ubisoft or Blue Byte.
