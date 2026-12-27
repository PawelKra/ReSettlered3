/* ReSettlered III Options overlay: Settlers III stone-and-gold UI rendered at 2x
 * HiDPI with our FreeType Liberation Sans renderer. Accessible from the Main Menu
 * "Options" button or anytime (including in-game) via Cmd+, */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "patchlist.h"
#include "rt.h"

#define PANEL_W 620
#define PANEL_H 516
#define UI_SCALE 2
#define TEX_W (PANEL_W * UI_SCALE)
#define TEX_H (PANEL_H * UI_SCALE)

enum { TAB_DISPLAY, TAB_AUDIO, TAB_CONTROLS, TAB_GAMEPLAY, TAB_MODERN, TAB_COUNT };
static const char *const tab_names[TAB_COUNT] = {"Display", "Audio", "Controls", "Gameplay", "Modern"};

typedef enum { ITEM_BOOL, ITEM_SLIDER, ITEM_CHOICE } ItemKind;

typedef struct {
    int tab;
    ItemKind kind;
    const char *label;
    const char *desc;
    const char *key;
    int fallback;
    int min_v, max_v, step;
    const char *suffix;
    const char *const *choices;
    const int *choice_vals;
    int nchoices;
    int id;
} OptItem;

enum {
    ID_DISPLAY_MODE,
    ID_WIDESCREEN,
    ID_MAP_ZOOM,
    ID_SHARP_SCALING,
    ID_VSYNC,
    ID_SHOW_FPS,
    ID_SFX_VOL,
    ID_MUSIC_VOL,
    ID_CUTSCENE_VOL,
    ID_MUTE_UNFOCUSED,
    ID_TWO_FINGER_PAN,
    ID_PAN_SPEED,
    ID_WASD_PAN,
    ID_S4_CONTROLS,
    ID_MIDDLE_SCROLL,
    ID_EDGE_SCROLL,
    ID_AUTOSAVE,
    ID_AUTOSAVE_MIN,
    ID_AUTOSAVE_SLOT,
    ID_FAST_FORWARD,
    ID_SITE_CAP,
    ID_SKIP_INTRO,
    ID_UNBLOCK_WORKERS,
    ID_SMART_WORK_AREA,
    ID_CONSTRUCTION_QOL,
    ID_MINE_PRIORITY,
    ID_HOUSE_GATHER,
    ID_MARKET_PROD_ONLY,
};

static const char *const disp_mode_labels[] = {"Windowed", "Borderless", "Fullscreen"};
static const int disp_mode_vals[] = {DISPLAY_WINDOW, DISPLAY_BORDERLESS, DISPLAY_FULLSCREEN};

static const char *const autosave_min_labels[] = {"2 min", "5 min", "10 min", "15 min", "30 min"};
static const int autosave_min_vals[] = {2, 5, 10, 15, 30};

static const char *const slot_labels[] = {"Slot 1", "Slot 2", "Slot 3", "Slot 4",
                                          "Slot 5", "Slot 6", "Slot 7", "Slot 8"};
static const int slot_vals[] = {1, 2, 3, 4, 5, 6, 7, 8};

static const char *const cap_labels[] = {"Unlimited", "Max 1", "Max 2", "Max 3", "Max 4", "Max 6", "Max 8"};
static const int cap_vals[] = {0, 1, 2, 3, 4, 6, 8};

static const OptItem items[] = {
    /* Display */
    {TAB_DISPLAY, ITEM_CHOICE, "Display Mode", "Windowed, borderless desktop, or fullscreen",
     SET_DISPLAY_MODE, DISPLAY_WINDOW, 0, 0, 1, "", disp_mode_labels, disp_mode_vals, 3, ID_DISPLAY_MODE},
    {TAB_DISPLAY, ITEM_BOOL, "Widescreen Gameplay", "Expand 1024x768 map view to match display aspect",
     "widescreen", 1, 0, 1, 1, "", NULL, NULL, 0, ID_WIDESCREEN},
    {TAB_DISPLAY, ITEM_BOOL, "Map Zoom", "Pinch, Cmd+wheel, or = / - / Cmd+0 with fixed sidebar",
     "map_zoom", 1, 0, 1, 1, "", NULL, NULL, 0, ID_MAP_ZOOM},
    {TAB_DISPLAY, ITEM_BOOL, "Sharp Pixel Scaling", "Crisp pixel-art upscaling on Retina displays",
     "sharp_scaling", 1, 0, 1, 1, "", NULL, NULL, 0, ID_SHARP_SCALING},
    {TAB_DISPLAY, ITEM_BOOL, "VSync", "Synchronize frame presentation with display refresh",
     SET_VSYNC, 1, 0, 1, 1, "", NULL, NULL, 0, ID_VSYNC},
    {TAB_DISPLAY, ITEM_BOOL, "Show FPS Overlay", "Display frame rate and timing in top-left corner",
     SET_SHOW_FPS, 0, 0, 1, 1, "", NULL, NULL, 0, ID_SHOW_FPS},

    /* Audio */
    {TAB_AUDIO, ITEM_SLIDER, "Sound Effects Volume", "Master volume for sound effects and voices",
     SET_SFX_VOLUME, 100, 0, 100, 5, "%", NULL, NULL, 0, ID_SFX_VOL},
    {TAB_AUDIO, ITEM_SLIDER, "Music Volume", "Background soundtrack volume (Cmd+- / Cmd+=)",
     SET_MUSIC_VOLUME, 45, 0, 100, 5, "%", NULL, NULL, 0, ID_MUSIC_VOL},
    {TAB_AUDIO, ITEM_SLIDER, "Cutscene Volume", "Intro video and mission briefing audio volume",
     SET_CUTSCENE_VOLUME, 100, 0, 100, 5, "%", NULL, NULL, 0, ID_CUTSCENE_VOL},
    {TAB_AUDIO, ITEM_BOOL, "Mute When Unfocused", "Silence game audio while another app is active",
     "mute_unfocused", 1, 0, 1, 1, "", NULL, NULL, 0, ID_MUTE_UNFOCUSED},

    /* Controls */
    {TAB_CONTROLS, ITEM_BOOL, "Two-Finger Touchpad Pan", "Swipe with two fingers on trackpad to scroll map",
     "two_finger_pan", 1, 0, 1, 1, "", NULL, NULL, 0, ID_TWO_FINGER_PAN},
    {TAB_CONTROLS, ITEM_SLIDER, "Camera Pan Speed", "Sensitivity of touchpad and WASD camera panning",
     SET_PAN_SPEED, 100, 25, 300, 25, "%", NULL, NULL, 0, ID_PAN_SPEED},
    {TAB_CONTROLS, ITEM_BOOL, "WASD Camera Panning", "Pan map with W/A/S/D (auto-disabled while typing)",
     "wasd_pan", 1, 0, 1, 1, "", NULL, NULL, 0, ID_WASD_PAN},
    {TAB_CONTROLS, ITEM_BOOL, "Settlers IV Controls", "Double-click same type, X soldiers, H home, Space event",
     "s4_controls", 1, 0, 1, 1, "", NULL, NULL, 0, ID_S4_CONTROLS},
    {TAB_CONTROLS, ITEM_BOOL, "Middle-Click Camera Pan", "Drag with middle mouse button to move camera",
     "middle_scroll", 1, 0, 1, 1, "", NULL, NULL, 0, ID_MIDDLE_SCROLL},
    {TAB_CONTROLS, ITEM_BOOL, "Screen-Edge Scrolling", "Scroll map when cursor touches the screen edge",
     "edge_scroll", 0, 0, 1, 1, "", NULL, NULL, 0, ID_EDGE_SCROLL},

    /* Gameplay */
    {TAB_GAMEPLAY, ITEM_BOOL, "Autosave", "Automatically save single-player games periodically",
     "autosave", 1, 0, 1, 1, "", NULL, NULL, 0, ID_AUTOSAVE},
    {TAB_GAMEPLAY, ITEM_CHOICE, "Autosave Interval", "Game minutes between autosaves (Cmd+Shift+A)",
     SET_AUTOSAVE_MINUTES, 5, 0, 0, 1, "", autosave_min_labels, autosave_min_vals, 5, ID_AUTOSAVE_MIN},
    {TAB_GAMEPLAY, ITEM_CHOICE, "Autosave / Quicksave Slot", "Save slot used for autosaves and Cmd+S",
     SET_AUTOSAVE_SLOT, 8, 0, 0, 1, "", slot_labels, slot_vals, 8, ID_AUTOSAVE_SLOT},
    {TAB_GAMEPLAY, ITEM_BOOL, "Fast-Forward Hotkeys", "Use [ / ] / \\ keys for smooth 1x to 4x speed",
     "fast_forward", 1, 0, 1, 1, "", NULL, NULL, 0, ID_FAST_FORWARD},
    {TAB_GAMEPLAY, ITEM_CHOICE, "Default Site Worker Cap", "Global digger/builder cap per site (Shift+1..8 overrides)",
     SET_MAX_DIGGERS, 0, 0, 0, 1, "", cap_labels, cap_vals, 7, ID_SITE_CAP},
    {TAB_GAMEPLAY, ITEM_BOOL, "Skip Intro Videos", "Jump straight to the Main Menu on launch",
     "skip_intro", 0, 0, 1, 1, "", NULL, NULL, 0, ID_SKIP_INTRO},

    /* Modern (Settlers United-style fixes & economy QoL) */
    {TAB_MODERN, ITEM_BOOL, "Unblock Farm/Tree Workers", "Nudge idle carriers off farmer, forester, vintner & rice tiles",
     "unblock_workers", 1, 0, 1, 1, "", NULL, NULL, 0, ID_UNBLOCK_WORKERS},
    {TAB_MODERN, ITEM_BOOL, "Smart Work Centers", "Auto-recenter woodcutters, foresters & waterworks",
     "smart_work_area", 1, 0, 1, 1, "", NULL, NULL, 0, ID_SMART_WORK_AREA},
    {TAB_MODERN, ITEM_BOOL, "Construction Site Helpers", "P priority & Shift+1..8 digger/builder cap on selected site",
     "construction_qol", 1, 0, 1, 1, "", NULL, NULL, 0, ID_CONSTRUCTION_QOL},
    {TAB_MODERN, ITEM_BOOL, "Mine Food Priority", "Boost hungry mines; press P on a mine for high priority",
     "mine_priority", 1, 0, 1, 1, "", NULL, NULL, 0, ID_MINE_PRIORITY},
    {TAB_MODERN, ITEM_BOOL, "House Gathering Point", "Press G on a house to gather idle carriers nearby",
     "house_gather", 1, 0, 1, 1, "", NULL, NULL, 0, ID_HOUSE_GATHER},
    {TAB_MODERN, ITEM_BOOL, "Markets: Production Only", "Skip storages/markets; press P on a market to override",
     "market_prod_only", 1, 0, 1, 1, "", NULL, NULL, 0, ID_MARKET_PROD_ONLY},
};

#define NITEMS ((int)(sizeof items / sizeof *items))

static bool ui_open;
static int active_tab = TAB_DISPLAY;
static int hover_x = -1, hover_y = -1;
static int drag_item_idx = -1;
static char status_note[96];

static uint32_t *panel_rgba;
static SDL_Texture *panel_tex;
static SDL_Renderer *panel_tex_renderer;
static bool dirty = true;

/* Layout constants in logical panel coordinates (620 x 516) */
#define CLOSE_X 574
#define CLOSE_Y 16
#define CLOSE_W 28
#define CLOSE_H 28

#define TAB_X0 20
#define TAB_Y 58
#define TAB_H 34
#define TAB_W 112
#define TAB_GAP 5

#define CONTENT_X 20
#define CONTENT_Y 100
#define CONTENT_W 580
#define CONTENT_H 348
#define ROW_H 55
#define ROW_TOP (CONTENT_Y + 8)

#define CTRL_X 352
#define CTRL_W 232

#define RESET_X 356
#define RESET_Y 462
#define RESET_W 132
#define RESET_H 36

#define DONE_X 498
#define DONE_Y 462
#define DONE_W 102
#define DONE_H 36

static inline uint32_t rgba32(int r, int g, int b, int a)
{
    return (uint32_t)(r & 0xff) | ((uint32_t)(g & 0xff) << 8) |
           ((uint32_t)(b & 0xff) << 16) | ((uint32_t)(a & 0xff) << 24);
}

static inline uint32_t argb32(int a, int r, int g, int b)
{
    return ((uint32_t)(a & 0xff) << 24) | ((uint32_t)(r & 0xff) << 16) |
           ((uint32_t)(g & 0xff) << 8) | (uint32_t)(b & 0xff);
}

static void panel_rect(int view_w, int view_h, int *rx, int *ry, int *rw, int *rh)
{
    float max_s = view_h <= 640 ? 1.0f : 1.22f;
    float sx = (float)view_w * 0.90f / (float)PANEL_W;
    float sy = (float)view_h * 0.90f / (float)PANEL_H;
    float s = sx < sy ? sx : sy;
    if (s > max_s) s = max_s;
    if (s < 0.55f) s = 0.55f;
    *rw = (int)lroundf((float)PANEL_W * s);
    *rh = (int)lroundf((float)PANEL_H * s);
    *rx = (view_w - *rw) / 2;
    *ry = (view_h - *rh) / 2;
}

static bool pt_in(int px, int py, int x, int y, int w, int h)
{
    return px >= x && py >= y && px < x + w && py < y + h;
}

static int item_get_value(const OptItem *it)
{
    switch (it->id) {
    case ID_DISPLAY_MODE: {
        int v = settings_get(SET_DISPLAY_MODE, -1);
        return v < 0 ? DISPLAY_WINDOW : v;
    }
    case ID_SFX_VOL:
        return dsound_get_sfx_volume();
    case ID_MUSIC_VOL:
        return winmm_get_music_volume();
    default:
        return settings_get(it->key, it->fallback);
    }
}

static void item_apply(const OptItem *it, int val)
{
    settings_set(it->key, val);
    switch (it->id) {
    case ID_DISPLAY_MODE:
        video_show_as_chosen();
        snprintf(status_note, sizeof status_note, "Display mode updated");
        break;
    case ID_WIDESCREEN:
        widescreen_refresh();
        snprintf(status_note, sizeof status_note, "Widescreen applies when starting or loading a match");
        break;
    case ID_MAP_ZOOM:
        if (!val)
            video_set_map_zoom(1.0f);
        snprintf(status_note, sizeof status_note, "Map zoom %s", val ? "enabled" : "disabled");
        break;
    case ID_SITE_CAP:
        settings_set(SET_MAX_BUILDERS, val);
        if (val == 0)
            snprintf(status_note, sizeof status_note, "Default site digger/builder limit: Unlimited");
        else
            snprintf(status_note, sizeof status_note, "Default site limit: max %d diggers/builders", val);
        break;
    case ID_SHARP_SCALING:
        video_apply_scaling();
        snprintf(status_note, sizeof status_note, "Scaling updated");
        break;
    case ID_VSYNC:
        video_apply_vsync();
        snprintf(status_note, sizeof status_note, "VSync %s", val ? "enabled" : "disabled");
        break;
    case ID_SHOW_FPS:
        video_apply_show_fps();
        snprintf(status_note, sizeof status_note, "FPS overlay %s", val ? "shown" : "hidden");
        break;
    case ID_SFX_VOL:
        dsound_set_sfx_volume(val);
        snprintf(status_note, sizeof status_note, "Sound effects: %d%%", val);
        break;
    case ID_MUSIC_VOL:
        winmm_set_music_volume(val);
        snprintf(status_note, sizeof status_note, "Music volume: %d%%", val);
        break;
    case ID_CUTSCENE_VOL:
        mci_media_set_volume(val);
        snprintf(status_note, sizeof status_note, "Cutscene volume: %d%%", val);
        break;
    case ID_MUTE_UNFOCUSED:
        if (!val)
            audio_set_muted(false);
        snprintf(status_note, sizeof status_note, "Mute when unfocused: %s", val ? "On" : "Off");
        break;
    case ID_SKIP_INTRO:
        snprintf(status_note, sizeof status_note, "Skip intro applies on next launch");
        break;
    default:
        snprintf(status_note, sizeof status_note, "Saved to settings.ini");
        break;
    }
    dirty = true;
}

static void reset_all_defaults(void)
{
    for (int i = 0; i < NITEMS; i++)
        item_apply(&items[i], items[i].fallback);
    snprintf(status_note, sizeof status_note, "Restored default settings");
    dirty = true;
}

/* ---- 2x HiDPI Software Drawing Primitives ---- */

static inline uint32_t blend_over(uint32_t dst, int r, int g, int b, int a)
{
    if (a >= 255)
        return rgba32(r, g, b, 255);
    if (a <= 0)
        return dst;
    int dr = (int)(dst & 0xff), dg = (int)((dst >> 8) & 0xff), db = (int)((dst >> 16) & 0xff);
    int da = (int)((dst >> 24) & 0xff);
    int or_ = (r * a + dr * (255 - a) + 127) / 255;
    int og_ = (g * a + dg * (255 - a) + 127) / 255;
    int ob_ = (b * a + db * (255 - a) + 127) / 255;
    int oa_ = a + (da * (255 - a) + 127) / 255;
    return rgba32(or_, og_, ob_, oa_);
}

static void fill_rect_px(int x, int y, int w, int h, int r, int g, int b, int a)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > TEX_W ? TEX_W : x + w, y1 = y + h > TEX_H ? TEX_H : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = panel_rgba + (size_t)py * TEX_W;
        for (int px = x0; px < x1; px++)
            row[px] = blend_over(row[px], r, g, b, a);
    }
}

static void fill_rect(int x, int y, int w, int h, int r, int g, int b, int a)
{
    fill_rect_px(x * UI_SCALE, y * UI_SCALE, w * UI_SCALE, h * UI_SCALE, r, g, b, a);
}

/* Subtle diagonal chiseled slate-blue stone texture inspired by S3's Game Setup panels */
static void fill_stone(int x, int y, int w, int h, int base_r, int base_g, int base_b, int grain)
{
    int x0 = x * UI_SCALE, y0 = y * UI_SCALE;
    int x1 = (x + w) * UI_SCALE, y1 = (y + h) * UI_SCALE;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > TEX_W) x1 = TEX_W;
    if (y1 > TEX_H) y1 = TEX_H;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = panel_rgba + (size_t)py * TEX_W;
        float vy = (float)(py - y0) / (float)(y1 - y0 > 0 ? y1 - y0 : 1);
        int grad = (int)((0.5f - vy) * 14.0f);
        for (int px = x0; px < x1; px++) {
            uint32_t u = (uint32_t)(px + py) >> 1;
            uint32_t v = (uint32_t)(px - py + 4096) >> 2;
            uint32_t h1 = (u * 374761393u + v * 668265263u);
            h1 = (h1 ^ (h1 >> 13)) * 1274126177u;
            int n = (int)((h1 >> 24) & 0x1f) - 16;
            int n2 = (int)(((px * 13 + py * 7) ^ (px * 3 - py * 11)) & 7) - 4;
            int d = ((n * 2 + n2) * grain) / 24 + grad;
            int r = base_r + d; if (r < 0) r = 0; if (r > 255) r = 255;
            int g = base_g + d; if (g < 0) g = 0; if (g > 255) g = 255;
            int b = base_b + d + (d / 4); if (b < 0) b = 0; if (b > 255) b = 255;
            row[px] = rgba32(r, g, b, 255);
        }
    }
}

static void draw_bevel(int x, int y, int w, int h, int th,
                       int hr, int hg, int hb, int sr, int sg, int sb)
{
    int px = x * UI_SCALE, py = y * UI_SCALE, pw = w * UI_SCALE, ph = h * UI_SCALE, t = th * UI_SCALE;
    fill_rect_px(px, py, pw, t, hr, hg, hb, 255);                 /* top */
    fill_rect_px(px, py, t, ph, hr, hg, hb, 255);                 /* left */
    fill_rect_px(px, py + ph - t, pw, t, sr, sg, sb, 255);        /* bottom */
    fill_rect_px(px + pw - t, py, t, ph, sr, sg, sb, 255);        /* right */
}

static void draw_outline(int x, int y, int w, int h, int r, int g, int b, int a)
{
    int px = x * UI_SCALE, py = y * UI_SCALE, pw = w * UI_SCALE, ph = h * UI_SCALE, t = UI_SCALE;
    fill_rect_px(px, py, pw, t, r, g, b, a);
    fill_rect_px(px, py + ph - t, pw, t, r, g, b, a);
    fill_rect_px(px, py, t, ph, r, g, b, a);
    fill_rect_px(px + pw - t, py, t, ph, r, g, b, a);
}

static void draw_text_shadow(int x, int y, const char *s, int size, bool bold, uint32_t col)
{
    gdi_draw_text_rgba(panel_rgba, TEX_W, TEX_H,
                       x * UI_SCALE + 2, y * UI_SCALE + 2, s, size * UI_SCALE, bold, argb32(200, 6, 8, 12));
    gdi_draw_text_rgba(panel_rgba, TEX_W, TEX_H,
                       x * UI_SCALE, y * UI_SCALE, s, size * UI_SCALE, bold, col);
}

static void draw_text_centered(int x, int y, int w, int h, const char *s, int size, bool bold, uint32_t col)
{
    int tw = gdi_measure_text(s, size * UI_SCALE, bold);
    int tx = x * UI_SCALE + (w * UI_SCALE - tw) / 2;
    int ty = y * UI_SCALE + (h * UI_SCALE - size * UI_SCALE) / 2;
    gdi_draw_text_rgba(panel_rgba, TEX_W, TEX_H, tx + 2, ty + 2, s, size * UI_SCALE, bold, argb32(200, 6, 8, 12));
    gdi_draw_text_rgba(panel_rgba, TEX_W, TEX_H, tx, ty, s, size * UI_SCALE, bold, col);
}

static void draw_button(int x, int y, int w, int h, const char *label, bool hovered, bool primary, int text_sz)
{
    if (primary) {
        fill_stone(x, y, w, h, hovered ? 76 : 58, hovered ? 98 : 78, hovered ? 124 : 102, 7);
        draw_bevel(x, y, w, h, 1, 224, 188, 86, 112, 86, 28);
        draw_outline(x - 1, y - 1, w + 2, h + 2, 14, 18, 24, 220);
        draw_text_centered(x, y, w, h, label, text_sz, true, argb32(255, 255, 226, 120));
    } else {
        fill_stone(x, y, w, h, hovered ? 58 : 42, hovered ? 78 : 58, hovered ? 100 : 78, 6);
        draw_bevel(x, y, w, h, 1, hovered ? 168 : 112, hovered ? 186 : 132, hovered ? 204 : 154, 18, 26, 36);
        draw_outline(x - 1, y - 1, w + 2, h + 2, 12, 16, 22, 200);
        draw_text_centered(x, y, w, h, label, text_sz, true,
                           hovered ? argb32(255, 255, 232, 150) : argb32(255, 224, 230, 238));
    }
}

static void get_tab_items(int tab, int out_idx[8], int *count)
{
    int n = 0;
    for (int i = 0; i < NITEMS && n < 8; i++)
        if (items[i].tab == tab)
            out_idx[n++] = i;
    *count = n;
}

static void render_panel_rgba(void)
{
    if (!panel_rgba)
        panel_rgba = malloc((size_t)TEX_W * TEX_H * 4);
    if (!panel_rgba)
        return;

    /* Main slate-blue stone panel */
    fill_stone(0, 0, PANEL_W, PANEL_H, 36, 54, 74, 14);
    /* Outer dark frame + antique gold double border */
    draw_outline(0, 0, PANEL_W, PANEL_H, 10, 14, 20, 255);
    draw_bevel(2, 2, PANEL_W - 4, PANEL_H - 4, 2, 218, 182, 78, 108, 82, 26);
    draw_bevel(5, 5, PANEL_W - 10, PANEL_H - 10, 1, 20, 28, 38, 92, 114, 138);

    /* Corner gold rivets (classic S3 dialog style) */
    const int corners[4][2] = {{4, 4}, {PANEL_W - 12, 4}, {4, PANEL_H - 12}, {PANEL_W - 12, PANEL_H - 12}};
    for (int i = 0; i < 4; i++) {
        fill_rect(corners[i][0], corners[i][1], 8, 8, 224, 188, 78, 255);
        draw_bevel(corners[i][0], corners[i][1], 8, 8, 1, 255, 232, 140, 118, 86, 22);
    }

    /* Header plaque */
    fill_stone(18, 13, PANEL_W - 64, 34, 28, 42, 58, 8);
    draw_bevel(18, 13, PANEL_W - 64, 34, 1, 16, 22, 30, 82, 104, 128);
    draw_text_shadow(30, 18, "Options", 23, true, argb32(255, 245, 142, 46));
    draw_text_shadow(130, 24, "ReSettlered III", 14, false, argb32(255, 164, 184, 206));

    /* Close X button */
    bool close_hov = pt_in(hover_x, hover_y, CLOSE_X, CLOSE_Y, CLOSE_W, CLOSE_H);
    draw_button(CLOSE_X, CLOSE_Y, CLOSE_W, CLOSE_H, "X", close_hov, false, 15);

    /* Tab bar */
    for (int t = 0; t < TAB_COUNT; t++) {
        int tx = TAB_X0 + t * (TAB_W + TAB_GAP);
        bool act = t == active_tab;
        bool hov = pt_in(hover_x, hover_y, tx, TAB_Y, TAB_W, TAB_H);
        if (act) {
            fill_stone(tx, TAB_Y, TAB_W, TAB_H + 3, 24, 36, 50, 6);
            draw_bevel(tx, TAB_Y, TAB_W, TAB_H + 2, 1, 224, 188, 86, 130, 100, 34);
            fill_rect(tx + 2, TAB_Y + TAB_H - 1, TAB_W - 4, 4, 22, 32, 44, 255);
            draw_text_centered(tx, TAB_Y, TAB_W, TAB_H, tab_names[t], 15, true, argb32(255, 255, 220, 96));
        } else {
            fill_stone(tx, TAB_Y + 2, TAB_W, TAB_H - 2, hov ? 54 : 40, hov ? 74 : 56, hov ? 96 : 74, 7);
            draw_bevel(tx, TAB_Y + 2, TAB_W, TAB_H - 2, 1,
                       hov ? 168 : 108, hov ? 186 : 128, hov ? 204 : 148, 18, 26, 36);
            draw_text_centered(tx, TAB_Y + 2, TAB_W, TAB_H - 2, tab_names[t], 15, true,
                               hov ? argb32(255, 248, 232, 168) : argb32(255, 198, 210, 224));
        }
    }

    /* Recessed content container */
    fill_stone(CONTENT_X, CONTENT_Y, CONTENT_W, CONTENT_H, 18, 27, 38, 6);
    draw_bevel(CONTENT_X, CONTENT_Y, CONTENT_W, CONTENT_H, 1, 168, 136, 54, 120, 94, 34);
    draw_outline(CONTENT_X + 1, CONTENT_Y + 1, CONTENT_W - 2, CONTENT_H - 2, 10, 14, 20, 220);

    int idxs[8], count = 0;
    get_tab_items(active_tab, idxs, &count);
    for (int r = 0; r < count; r++) {
        const OptItem *it = &items[idxs[r]];
        int ry = ROW_TOP + r * ROW_H;
        int val = item_get_value(it);

        /* Subtle alternating row band & divider */
        if (r & 1)
            fill_rect(CONTENT_X + 4, ry, CONTENT_W - 8, ROW_H - 2, 255, 255, 255, 7);
        if (r > 0)
            fill_rect(CONTENT_X + 14, ry - 1, CONTENT_W - 28, 1, 90, 114, 138, 70);

        /* Label + description */
        draw_text_shadow(CONTENT_X + 16, ry + 8, it->label, 16, true, argb32(255, 246, 232, 190));
        draw_text_shadow(CONTENT_X + 16, ry + 30, it->desc, 12, false, argb32(255, 152, 172, 194));

        int cy = ry + 13;
        int ch = 30;

        if (it->kind == ITEM_BOOL) {
            bool on = val != 0;
            int bw = 82, bx_off = CTRL_X + 60, bx_on = bx_off + bw + 6;
            bool hov_off = pt_in(hover_x, hover_y, bx_off, cy, bw, ch);
            bool hov_on = pt_in(hover_x, hover_y, bx_on, cy, bw, ch);

            /* Off button */
            if (!on) {
                fill_stone(bx_off, cy, bw, ch, 78, 48, 44, 5);
                draw_bevel(bx_off, cy, bw, ch, 1, 214, 132, 110, 62, 28, 24);
                draw_text_centered(bx_off, cy, bw, ch, "Off", 14, true, argb32(255, 255, 216, 198));
            } else {
                fill_stone(bx_off, cy, bw, ch, hov_off ? 46 : 30, hov_off ? 62 : 42, hov_off ? 80 : 56, 4);
                draw_bevel(bx_off, cy, bw, ch, 1, 84, 102, 122, 14, 20, 28);
                draw_text_centered(bx_off, cy, bw, ch, "Off", 14, false, argb32(255, 144, 160, 178));
            }

            /* On button */
            if (on) {
                fill_stone(bx_on, cy, bw, ch, 58, 92, 54, 6);
                draw_bevel(bx_on, cy, bw, ch, 1, 226, 196, 94, 56, 86, 42);
                draw_text_centered(bx_on, cy, bw, ch, "On", 14, true, argb32(255, 255, 238, 150));
            } else {
                fill_stone(bx_on, cy, bw, ch, hov_on ? 46 : 30, hov_on ? 62 : 42, hov_on ? 80 : 56, 4);
                draw_bevel(bx_on, cy, bw, ch, 1, 84, 102, 122, 14, 20, 28);
                draw_text_centered(bx_on, cy, bw, ch, "On", 14, false, argb32(255, 144, 160, 178));
            }
        } else if (it->kind == ITEM_CHOICE) {
            int aw = 28;
            int lx = CTRL_X + 20, vx = lx + aw + 4, vw = 148, rx = vx + vw + 4;
            bool hov_l = pt_in(hover_x, hover_y, lx, cy, aw, ch);
            bool hov_r = pt_in(hover_x, hover_y, rx, cy, aw, ch);
            draw_button(lx, cy, aw, ch, "<", hov_l, false, 15);
            fill_rect(vx, cy, vw, ch, 12, 18, 26, 255);
            draw_bevel(vx, cy, vw, ch, 1, 10, 14, 20, 74, 94, 118);
            const char *cur_lbl = it->choices[0];
            for (int c = 0; c < it->nchoices; c++)
                if (it->choice_vals[c] == val)
                    cur_lbl = it->choices[c];
            draw_text_centered(vx, cy, vw, ch, cur_lbl, 14, true, argb32(255, 255, 224, 112));
            draw_button(rx, cy, aw, ch, ">", hov_r, false, 15);
        } else if (it->kind == ITEM_SLIDER) {
            int bw = 24;
            int mx = CTRL_X, tx = mx + bw + 8, tw = 122, px = tx + tw + 8;
            bool hov_m = pt_in(hover_x, hover_y, mx, cy + 2, bw, ch - 4);
            bool hov_p = pt_in(hover_x, hover_y, px, cy + 2, bw, ch - 4);
            draw_button(mx, cy + 2, bw, ch - 4, "-", hov_m, false, 15);

            /* Slider track */
            int ty = cy + 10, th = 10;
            fill_rect(tx, ty, tw, th, 10, 16, 24, 255);
            draw_bevel(tx, ty, tw, th, 1, 8, 12, 18, 72, 92, 114);
            float frac = (float)(val - it->min_v) / (float)(it->max_v - it->min_v);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            int fill_w = (int)lroundf(frac * (float)(tw - 4));
            if (fill_w > 0)
                fill_rect(tx + 2, ty + 2, fill_w, th - 4, 212, 164, 52, 255);
            /* Thumb */
            int thumb_w = 10, thumb_h = 20;
            int thumb_x = tx + (int)lroundf(frac * (float)(tw - thumb_w));
            int thumb_y = cy + 5;
            bool hov_s = pt_in(hover_x, hover_y, tx - 2, cy, tw + 4, ch) || drag_item_idx == idxs[r];
            fill_rect(thumb_x, thumb_y, thumb_w, thumb_h,
                      hov_s ? 248 : 224, hov_s ? 214 : 186, hov_s ? 106 : 82, 255);
            draw_bevel(thumb_x, thumb_y, thumb_w, thumb_h, 1, 255, 242, 176, 114, 82, 20);

            draw_button(px, cy + 2, bw, ch - 4, "+", hov_p, false, 15);

            char vbuf[16];
            snprintf(vbuf, sizeof vbuf, "%d%s", val, it->suffix);
            draw_text_shadow(px + bw + 8, cy + 7, vbuf, 14, true, argb32(255, 255, 224, 112));
        }
    }

    /* Helpful shortcut hint bar at bottom of Audio tab (4 rows) */
    if (active_tab == TAB_AUDIO) {
        draw_text_shadow(CONTENT_X + 16, CONTENT_Y + CONTENT_H - 34,
                         "Shortcuts: Cmd+- / Cmd+= adjusts music volume  |  Cmd+Shift+M mutes music",
                         12, false, argb32(255, 168, 188, 210));
    }

    /* Footer note + Reset + Done buttons */
    const char *note = status_note[0] ? status_note : "Saved automatically  |  Press Cmd+, anytime";
    draw_text_shadow(22, 473, note, 12, false,
                     status_note[0] ? argb32(255, 245, 212, 118) : argb32(255, 164, 184, 206));

    bool reset_hov = pt_in(hover_x, hover_y, RESET_X, RESET_Y, RESET_W, RESET_H);
    bool done_hov = pt_in(hover_x, hover_y, DONE_X, DONE_Y, DONE_W, DONE_H);
    draw_button(RESET_X, RESET_Y, RESET_W, RESET_H, "Reset Defaults", reset_hov, false, 14);
    draw_button(DONE_X, DONE_Y, DONE_W, DONE_H, "Done", done_hov, true, 15);

    dirty = false;
}

static void update_slider_from_x(int item_idx, int px)
{
    const OptItem *it = &items[item_idx];
    int tx = CTRL_X + 24 + 8, tw = 122;
    float frac = (float)(px - tx) / (float)tw;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    int raw = it->min_v + (int)lroundf(frac * (float)(it->max_v - it->min_v));
    int stepped = it->min_v + ((raw - it->min_v + it->step / 2) / it->step) * it->step;
    if (stepped < it->min_v) stepped = it->min_v;
    if (stepped > it->max_v) stepped = it->max_v;
    if (stepped != item_get_value(it))
        item_apply(it, stepped);
}

/* ---- Public API ---- */

void options_ui_open(void)
{
    if (ui_open)
        return;
    ui_open = true;
    drag_item_idx = -1;
    status_note[0] = 0;
    dirty = true;
    SDL_ShowCursor();
    video_redraw();
}

void options_ui_close(void)
{
    if (!ui_open)
        return;
    ui_open = false;
    drag_item_idx = -1;
    hover_x = hover_y = -1;
    video_redraw();
}

void options_ui_toggle(void)
{
    if (ui_open)
        options_ui_close();
    else
        options_ui_open();
}

bool options_ui_is_open(void)
{
    return ui_open;
}

bool options_ui_handle_key(int scancode, uint16_t mod, bool down)
{
    (void)mod;
    if (!ui_open)
        return false;
    if (down) {
        if (scancode == SDL_SCANCODE_ESCAPE) {
            options_ui_close();
            return true;
        }
        if (scancode == SDL_SCANCODE_TAB) {
            active_tab = (active_tab + 1) % TAB_COUNT;
            dirty = true;
            video_redraw();
            return true;
        }
        if (scancode == SDL_SCANCODE_LEFT && active_tab > 0) {
            active_tab--;
            dirty = true;
            video_redraw();
            return true;
        }
        if (scancode == SDL_SCANCODE_RIGHT && active_tab + 1 < TAB_COUNT) {
            active_tab++;
            dirty = true;
            video_redraw();
            return true;
        }
    }
    return true; /* swallow all keys while modal is open */
}

bool options_ui_handle_mouse_move(int x, int y, int view_w, int view_h)
{
    if (!ui_open)
        return false;
    int rx, ry, rw, rh;
    panel_rect(view_w, view_h, &rx, &ry, &rw, &rh);
    int px = (x - rx) * PANEL_W / (rw > 0 ? rw : 1);
    int py = (y - ry) * PANEL_H / (rh > 0 ? rh : 1);
    if (px != hover_x || py != hover_y) {
        hover_x = px;
        hover_y = py;
        if (drag_item_idx >= 0)
            update_slider_from_x(drag_item_idx, px);
        dirty = true;
        video_redraw();
    }
    return true;
}

bool options_ui_handle_mouse_button(int button, bool down, int x, int y, int view_w, int view_h)
{
    if (!ui_open)
        return false;
    if (button != 0)
        return true;
    if (!down) {
        if (drag_item_idx >= 0) {
            drag_item_idx = -1;
            dirty = true;
            video_redraw();
        }
        return true;
    }

    int rx, ry, rw, rh;
    panel_rect(view_w, view_h, &rx, &ry, &rw, &rh);
    int px = (x - rx) * PANEL_W / (rw > 0 ? rw : 1);
    int py = (y - ry) * PANEL_H / (rh > 0 ? rh : 1);
    hover_x = px;
    hover_y = py;

    /* Click outside closes */
    if (px < 0 || py < 0 || px >= PANEL_W || py >= PANEL_H) {
        options_ui_close();
        return true;
    }
    /* Close X or Done */
    if (pt_in(px, py, CLOSE_X, CLOSE_Y, CLOSE_W, CLOSE_H) ||
        pt_in(px, py, DONE_X, DONE_Y, DONE_W, DONE_H)) {
        options_ui_close();
        return true;
    }
    /* Reset Defaults */
    if (pt_in(px, py, RESET_X, RESET_Y, RESET_W, RESET_H)) {
        reset_all_defaults();
        video_redraw();
        return true;
    }
    /* Tabs */
    for (int t = 0; t < TAB_COUNT; t++) {
        int tx = TAB_X0 + t * (TAB_W + TAB_GAP);
        if (pt_in(px, py, tx, TAB_Y, TAB_W, TAB_H)) {
            if (active_tab != t) {
                active_tab = t;
                dirty = true;
                video_redraw();
            }
            return true;
        }
    }

    /* Row controls */
    int idxs[8], count = 0;
    get_tab_items(active_tab, idxs, &count);
    for (int r = 0; r < count; r++) {
        const OptItem *it = &items[idxs[r]];
        int ry0 = ROW_TOP + r * ROW_H;
        int cy = ry0 + 13, ch = 30;
        if (!pt_in(px, py, CONTENT_X, ry0, CONTENT_W, ROW_H))
            continue;
        int val = item_get_value(it);

        if (it->kind == ITEM_BOOL) {
            int bw = 82, bx_off = CTRL_X + 60, bx_on = bx_off + bw + 6;
            if (pt_in(px, py, bx_off, cy, bw, ch))
                item_apply(it, 0);
            else if (pt_in(px, py, bx_on, cy, bw, ch))
                item_apply(it, 1);
            else
                item_apply(it, val ? 0 : 1);
            video_redraw();
            return true;
        }
        if (it->kind == ITEM_CHOICE) {
            int aw = 28, lx = CTRL_X + 20, vx = lx + aw + 4, vw = 148, rx0 = vx + vw + 4;
            int cur_i = 0;
            for (int c = 0; c < it->nchoices; c++)
                if (it->choice_vals[c] == val)
                    cur_i = c;
            if (pt_in(px, py, lx, cy, aw, ch)) {
                cur_i = (cur_i + it->nchoices - 1) % it->nchoices;
                item_apply(it, it->choice_vals[cur_i]);
                video_redraw();
            } else if (pt_in(px, py, rx0, cy, aw, ch) || pt_in(px, py, vx, cy, vw, ch)) {
                cur_i = (cur_i + 1) % it->nchoices;
                item_apply(it, it->choice_vals[cur_i]);
                video_redraw();
            }
            return true;
        }
        if (it->kind == ITEM_SLIDER) {
            int bw = 24, mx = CTRL_X, tx = mx + bw + 8, tw = 122, px0 = tx + tw + 8;
            if (pt_in(px, py, mx, cy, bw, ch)) {
                int nv = val - it->step;
                if (nv < it->min_v) nv = it->min_v;
                item_apply(it, nv);
                video_redraw();
            } else if (pt_in(px, py, px0, cy, bw, ch)) {
                int nv = val + it->step;
                if (nv > it->max_v) nv = it->max_v;
                item_apply(it, nv);
                video_redraw();
            } else if (pt_in(px, py, tx - 6, cy, tw + 12, ch)) {
                drag_item_idx = idxs[r];
                update_slider_from_x(drag_item_idx, px);
                video_redraw();
            }
            return true;
        }
    }
    return true;
}

void options_ui_render(SDL_Renderer *renderer, int view_w, int view_h)
{
    if (!ui_open || !renderer || view_w <= 0 || view_h <= 0)
        return;

    /* Dimmed backdrop */
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 6, 10, 16, 164);
    SDL_FRect full = {0, 0, (float)view_w, (float)view_h};
    SDL_RenderFillRect(renderer, &full);

    if (panel_tex && panel_tex_renderer != renderer) {
        SDL_DestroyTexture(panel_tex);
        panel_tex = NULL;
    }
    if (!panel_tex) {
        panel_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, TEX_W, TEX_H);
        if (!panel_tex)
            return;
        SDL_SetTextureScaleMode(panel_tex, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(panel_tex, SDL_BLENDMODE_BLEND);
        panel_tex_renderer = renderer;
        dirty = true;
    }
    if (dirty || !panel_rgba) {
        render_panel_rgba();
        SDL_UpdateTexture(panel_tex, NULL, panel_rgba, TEX_W * 4);
    }

    int rx, ry, rw, rh;
    panel_rect(view_w, view_h, &rx, &ry, &rw, &rh);
    /* Soft drop shadow behind panel */
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 110);
    SDL_FRect sh = {(float)(rx + 6), (float)(ry + 8), (float)rw, (float)rh};
    SDL_RenderFillRect(renderer, &sh);

    SDL_FRect dst = {(float)rx, (float)ry, (float)rw, (float)rh};
    SDL_RenderTexture(renderer, panel_tex, NULL, &dst);
}

/* Headless screenshot helper: composites dimmed backdrop + panel onto RGB565 frame */
void options_ui_composite_rgb565(uint16_t *frame, int w, int h)
{
    if (!ui_open || !frame || w <= 0 || h <= 0)
        return;
    if (dirty || !panel_rgba)
        render_panel_rgba();
    if (!panel_rgba)
        return;
    int rx, ry, rw, rh;
    panel_rect(w, h, &rx, &ry, &rw, &rh);
    for (int y = 0; y < h; y++) {
        uint16_t *row = frame + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint16_t p = row[x];
            int br = (p >> 11 & 31) * 255 / 31;
            int bg = (p >> 5 & 63) * 255 / 63;
            int bb = (p & 31) * 255 / 31;
            /* Dim backdrop */
            br = (br * 92 + 6 * 163) / 255;
            bg = (bg * 92 + 10 * 163) / 255;
            bb = (bb * 92 + 16 * 163) / 255;
            if (x >= rx && y >= ry && x < rx + rw && y < ry + rh) {
                /* 2x box filter sample from 2x HiDPI panel_rgba */
                int sx = (x - rx) * TEX_W / rw;
                int sy = (y - ry) * TEX_H / rh;
                int sx1 = sx + 1 < TEX_W ? sx + 1 : sx;
                int sy1 = sy + 1 < TEX_H ? sy + 1 : sy;
                uint32_t c00 = panel_rgba[(size_t)sy * TEX_W + sx];
                uint32_t c10 = panel_rgba[(size_t)sy * TEX_W + sx1];
                uint32_t c01 = panel_rgba[(size_t)sy1 * TEX_W + sx];
                uint32_t c11 = panel_rgba[(size_t)sy1 * TEX_W + sx1];
                br = (int)((c00 & 0xff) + (c10 & 0xff) + (c01 & 0xff) + (c11 & 0xff)) / 4;
                bg = (int)(((c00 >> 8) & 0xff) + ((c10 >> 8) & 0xff) + ((c01 >> 8) & 0xff) + ((c11 >> 8) & 0xff)) / 4;
                bb = (int)(((c00 >> 16) & 0xff) + ((c10 >> 16) & 0xff) + ((c01 >> 16) & 0xff) + ((c11 >> 16) & 0xff)) / 4;
            }
            row[x] = (uint16_t)(((br * 31 + 127) / 255) << 11 |
                                ((bg * 63 + 127) / 255) << 5 |
                                ((bb * 31 + 127) / 255));
        }
    }
}
