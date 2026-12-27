/* The patches and settings a player can configure in settings.ini (or --set key=val). */
#ifndef S4R_PATCHLIST_H
#define S4R_PATCHLIST_H

#include "mod.h"

typedef enum {
    P_WIDESCREEN,
    P_MAP_ZOOM,
    P_TWO_FINGER_PAN,
    P_WASD_PAN,
    P_S4_CONTROLS,
    P_EDGE_SCROLL,
    P_MIDDLE_SCROLL,
    P_SKIP_INTRO,
    P_MUTE_UNFOCUSED,
    P_FAST_FORWARD,
    P_AUTOSAVE,
    P_SHARP_SCALING,
    P_UNBLOCK_WORKERS,
    P_SMART_WORK_AREA,
    P_CONSTRUCTION_QOL,
    P_MINE_PRIORITY,
    P_HOUSE_GATHER,
    P_MARKET_PROD_ONLY,
    P_AUTO_PAUSE,
    P_HUD_BAR,
    P_MENU_BACKDROP,
    P_COUNT
} PatchId;

typedef enum {
    PATCH_COMFORT,
    PATCH_TECH,
} PatchGroup;

typedef struct {
    const char *key;
    int fallback;               /* default value when settings.ini has none */
    PatchGroup group;
    bool at_start;              /* read only at startup */
} PatchDef;

static const PatchDef patch_defs[P_COUNT] = {
    /* expand the 1024x768 game mode horizontally to match the display aspect ratio
     * while keeping the 216x768 sidebar pixel-perfect (patches/widescreen.c) */
    [P_WIDESCREEN] = {"widescreen", 1, PATCH_COMFORT, true},
    /* smooth map zoom (pinch, Cmd+wheel, +/-/0) with fixed crisp sidebar (runtime/video.c, patches/s3_qol.c) */
    [P_MAP_ZOOM] = {"map_zoom", 1, PATCH_COMFORT},
    /* two-finger touchpad swipe pans the map directly (runtime/video.c, patches/s3_qol.c) */
    [P_TWO_FINGER_PAN] = {"two_finger_pan", 1, PATCH_COMFORT},
    /* smooth WASD camera panning, auto-disabled while typing (patches/s3_qol.c) */
    [P_WASD_PAN] = {"wasd_pan", 1, PATCH_COMFORT},
    /* Settlers IV-style controls: double-click select same type, X select soldiers, H home, Space event (patches/s3_qol.c) */
    [P_S4_CONTROLS] = {"s4_controls", 1, PATCH_COMFORT},
    /* mouse at the screen border pans the map; off by default so windowed mode stays tame
     * (patches/s3_qol.c) */
    [P_EDGE_SCROLL] = {"edge_scroll", 0, PATCH_COMFORT},
    /* middle mouse button acts like right-drag for panning (runtime/win32/window.c) */
    [P_MIDDLE_SCROLL] = {"middle_scroll", 1, PATCH_COMFORT},
    /* skip startup AVI cutscenes straight to the main menu (runtime/mci_media.c) */
    [P_SKIP_INTRO] = {"skip_intro", 0, PATCH_COMFORT, true},
    /* silence audio when the window loses focus (runtime/video.c, runtime/audio.c) */
    [P_MUTE_UNFOCUSED] = {"mute_unfocused", 1, PATCH_COMFORT},
    /* smooth 1x/2x/3x/4x speed hotkeys via tick-timer scaling (patches/s3_qol.c) */
    [P_FAST_FORWARD] = {"fast_forward", 1, PATCH_COMFORT},
    /* periodic single-player autosave into autosave_slot + Cmd+S quicksave (patches/s3_qol.c) */
    [P_AUTOSAVE] = {"autosave", 1, PATCH_COMFORT},
    /* crisp pixel-art / sharp bilinear scaling on Retina displays (runtime/video.c, ddraw.c) */
    [P_SHARP_SCALING] = {"sharp_scaling", 1, PATCH_COMFORT},
    /* unblock farmers, foresters, vintners & rice farmers when idle carriers stand on work tiles (patches/s3_modern.c) */
    [P_UNBLOCK_WORKERS] = {"unblock_workers", 1, PATCH_COMFORT},
    /* auto-recenter woodcutters, foresters & waterworks toward closest valid work tiles (patches/s3_modern.c) */
    [P_SMART_WORK_AREA] = {"smart_work_area", 1, PATCH_COMFORT},
    /* construction site digger/builder limits & priority hotkeys (patches/s3_modern.c) */
    [P_CONSTRUCTION_QOL] = {"construction_qol", 1, PATCH_COMFORT},
    /* prioritize hungry / user-marked mines for food delivery (patches/s3_modern.c) */
    [P_MINE_PRIORITY] = {"mine_priority", 1, PATCH_COMFORT},
    /* house idle-settler gathering point hotkey (G on selected house) (patches/s3_modern.c) */
    [P_HOUSE_GATHER] = {"house_gather", 1, PATCH_COMFORT},
    /* markets & landing places pull from production buildings only, not storages (patches/s3_modern.c) */
    [P_MARKET_PROD_ONLY] = {"market_prod_only", 1, PATCH_COMFORT},
    /* automatically pause single-player matches when window loses focus (patches/s3_qol.c) */
    [P_AUTO_PAUSE] = {"auto_pause", 0, PATCH_COMFORT},
    /* compact top-right in-game economy & military status bar (patches/s3_qol.c, runtime/video.c) */
    [P_HUD_BAR] = {"hud_bar", 0, PATCH_COMFORT},
    /* atmospheric stone backdrop & gold frame around 4:3 menus on widescreen displays (runtime/video.c) */
    [P_MENU_BACKDROP] = {"menu_backdrop", 1, PATCH_COMFORT},
};

/* Display resolution and window mode (0 = automatic widescreen width x 768) */
#define SET_DISPLAY_WIDTH "display_width"
#define SET_DISPLAY_HEIGHT "display_height"
#define SET_DISPLAY_MODE "display_mode"
enum { DISPLAY_FULLSCREEN, DISPLAY_BORDERLESS, DISPLAY_WINDOW };

/* Two-finger touchpad pan sensitivity in percent (25..400, default 100) */
#define SET_PAN_SPEED "pan_speed"
/* DirectSound SFX master volume in percent (0..100, default 100) */
#define SET_SFX_VOLUME "sfx_volume"
/* CD-audio OGG music volume in percent (0..100, default 45) */
#define SET_MUSIC_VOLUME "music_volume"
/* AVI cutscene & mission briefing voiceover volume in percent (0..100, default 100) */
#define SET_CUTSCENE_VOLUME "cutscene_volume"
/* Single-player autosave interval in game minutes (1..60, default 5) */
#define SET_AUTOSAVE_MINUTES "autosave_minutes"
/* Save slot (1..8, default 8) used for autosave / quicksave */
#define SET_AUTOSAVE_SLOT "autosave_slot"
/* Default max diggers/builders per construction site (0 = unlimited, 1..8) */
#define SET_MAX_DIGGERS "max_diggers"
#define SET_MAX_BUILDERS "max_builders"
/* DirectPlay LAN/Internet TCP+UDP port (1024..65535, default 47624) */
#define SET_MP_PORT "mp_port"
/* Scaling filter mode: 0=Sharp Pixel, 1=Smooth, 2=Crisp 2x (EPX), 3=Nearest */
#define SET_SCALE_FILTER "scale_filter"
enum { SCALE_SHARP_PIXEL, SCALE_SMOOTH, SCALE_CRISP_EPX, SCALE_NEAREST };
/* Game language ID (0=Auto-detect from game_data, 9=EN, 7=DE, 12=FR, 10=ES, 16=IT, 21=PL) */
#define SET_LANGUAGE "language"

/* Graphics driver option (retained for compatibility with gpu.c) */
#define SET_GPU_DRIVER "gpu_driver"
enum { GPU_DRIVER_AUTO, GPU_DRIVER_VULKAN };

/* Frame rate / frame time overlay in top-left corner (video.c) */
#define SET_SHOW_FPS "show_fps"
/* Wait for display refresh (vsync); on by default (video.c) */
#define SET_VSYNC "vsync"
#define SET_DISCORD "discord"

static inline int patch_get(PatchId p) { return settings_get(patch_defs[p].key, patch_defs[p].fallback); }
static inline bool patch_on(PatchId p) { return patch_get(p) != 0; }

#endif
