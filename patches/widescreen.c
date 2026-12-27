/* Widescreen / native aspect-ratio resolution patch for The Settlers III:
 * Expands Mode 3 (1024x768) horizontally to Wx768 matching the desktop aspect ratio
 * (or user-configured display_width) while keeping the 216x768 sidebar pixel-perfect.
 * Cutscenes (640x480) and Main Menu (800x600) keep their native resolutions. */
#include "mod.h"
#include "patchlist.h"
#include "rt.h"

#define SIDEBAR_W 216
#define BASE_W 1024
#define BASE_H 768
#define MAX_WS_W 1920

static int ws_w = BASE_W;
static int ws_h = BASE_H;
static bool ws_computed;

void widescreen_refresh(void)
{
    ws_computed = false;
}

static void compute_widescreen(void)
{
    if (ws_computed)
        return;
    ws_computed = true;
    ws_w = BASE_W;
    ws_h = BASE_H;

    if (!patch_on(P_WIDESCREEN))
        return;

    int cw = settings_get(SET_DISPLAY_WIDTH, 0);
    int ch = settings_get(SET_DISPLAY_HEIGHT, 0);
    if (cw >= BASE_W) {
        ws_w = cw & ~7;
        if (ws_w > MAX_WS_W)
            ws_w = MAX_WS_W;
        /* Keep height at 768 unless explicitly overridden >= 768 */
        ws_h = (ch >= BASE_H && ch <= 1200) ? (ch & ~7) : BASE_H;
        rt_log("widescreen: configured %dx%d (map viewport %dx%d)", ws_w, ws_h, ws_w - SIDEBAR_W, ws_h);
        return;
    }

    int dw = 0, dh = 0;
    if (!video_desktop_size(&dw, &dh) || dw <= 0 || dh <= 0)
        return;

    /* Match display aspect ratio at 768px height so S3's 216x768 sidebar fits top-to-bottom */
    int target_w = ((int)((int64_t)dw * BASE_H / dh) + 4) & ~7;
    if (target_w < BASE_W)
        target_w = BASE_W;
    if (target_w > MAX_WS_W)
        target_w = MAX_WS_W;
    ws_w = target_w;
    ws_h = BASE_H;
    rt_log("widescreen: display %dx%d -> game mode %dx%d (map viewport %dx%d)",
           dw, dh, ws_w, ws_h, ws_w - SIDEBAR_W, ws_h);
}

static bool widescreen_active(void)
{
    compute_widescreen();
    return ws_w != BASE_W || ws_h != BASE_H;
}

static void apply_mode3_globals(void)
{
    if (!widescreen_active())
        return;
    if (RD(0x730f08) == 3) {
        WD(0x730f0c, (uint32_t)ws_w);               /* screen width */
        WD(0x730f10, (uint32_t)ws_h);               /* screen height */
        WD(0x730f18, (uint32_t)(ws_w - SIDEBAR_W)); /* map viewport width */
        WD(0x730f1c, (uint32_t)ws_h);               /* map viewport height */
    }
}

/* Startup resolution geometry setup: stdcall f_004c6d70(mode) */
MOD_REPLACE(004c6d70)
{
    MOD_ORIGINAL(004c6d70);
    apply_mode3_globals();
}

/* In-game resolution switcher (F1/F2/F3): thiscall f_004c7490(state) */
MOD_REPLACE(004c7490)
{
    MOD_ORIGINAL(004c7490);
    apply_mode3_globals();
}

/* Display mode dispatch: thiscall f_0042ce90(w, h, bpp, refresh, flags) */
MOD_REPLACE(0042ce90)
{
    uint32_t w = ARG(0);
    if (widescreen_active() && w >= BASE_W) {
        apply_mode3_globals();
        /* f_0042ce90 maps w == 0x400 to mode index 2 (handled by f_00405c80 below) */
        WD(ESP + 4, BASE_W);
        WD(ESP + 8, BASE_H);
    }
    MOD_ORIGINAL(0042ce90);
}

/* DirectDraw SetDisplayMode wrapper: thiscall f_00405c80(mode_idx) */
MOD_REPLACE(00405c80)
{
    uint32_t mode = ARG(0);
    if (mode == 2 && widescreen_active()) {
        uint32_t s_ebx = EBX, s_esi = ESI, s_edi = EDI, s_ebp = EBP;
        uint32_t this_obj = ECX;
        uint32_t ddraw_wrap = RD(this_obj + 0x58);
        uint32_t dd_iface = RD(ddraw_wrap + 4);
        uint32_t set_mode_fn = RD(RD(dd_iface) + 0x54); /* IDirectDraw2::SetDisplayMode */
        PUSH32(0);
        PUSH32(0);
        PUSH32(16);
        PUSH32((uint32_t)ws_h);
        PUSH32((uint32_t)ws_w);
        PUSH32(dd_iface);
        guest_call(set_mode_fn);
        uint32_t hr = EAX;
        PUSH32(0x695f50u);
        PUSH32(hr);
        ECX = ddraw_wrap;
        guest_call(0x00405d10u);
        EBX = s_ebx; ESI = s_esi; EDI = s_edi; EBP = s_ebp;
        MOD_RETURN(4, 1);
        return;
    }
    MOD_ORIGINAL(00405c80);
}

MOD("widescreen", NULL)
