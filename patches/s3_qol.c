/* The Settlers III quality-of-life & modern controls patches:
 * - Smooth Map Zoom (pinch, Cmd+wheel, +/-/Cmd+0) with fixed crisp 216px sidebar (map_zoom)
 * - Two-finger touchpad map panning (two_finger_pan, pan_speed)
 * - Smooth WASD camera panning, auto-disabled while typing (wasd_pan)
 * - Settlers IV-style controls: double-click select same type, X select soldiers,
 *   H jump to HQ/towers, Space jump to last alert (s4_controls)
 * - Optional screen-edge scrolling without disabling RMB drag (edge_scroll)
 * - Live CD music volume hotkeys (Cmd+- / Cmd+= / Cmd+Shift+M)
 * - Smooth 1x / 2x / 3x / 4x game speed via tick-timer scaling (fast_forward, [/]/\)
 * - Periodic single-player autosave & Cmd+S quicksave (autosave, autosave_minutes, autosave_slot) */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "mod.h"
#include "patchlist.h"
#include "rt.h"

#define BASE_TICK_MS 64u
#define TICKS_PER_MIN 882u /* 0x372, matching S3's own F12 1-minute skip */
#define S3_SIDEBAR_W 216

static uint32_t call_thiscall_0(uint32_t addr, uint32_t this_ptr)
{
    uint32_t s_eax = EAX, s_ebx = EBX, s_ecx = ECX, s_edx = EDX;
    uint32_t s_esi = ESI, s_edi = EDI, s_ebp = EBP, s_ret = cpu.last_ret;
    ECX = this_ptr;
    guest_call(addr);
    uint32_t r = EAX;
    EAX = s_eax; EBX = s_ebx; ECX = s_ecx; EDX = s_edx;
    ESI = s_esi; EDI = s_edi; EBP = s_ebp; cpu.last_ret = s_ret;
    return r;
}

static uint32_t call_thiscall_1(uint32_t addr, uint32_t this_ptr, uint32_t a0)
{
    uint32_t s_eax = EAX, s_ebx = EBX, s_ecx = ECX, s_edx = EDX;
    uint32_t s_esi = ESI, s_edi = EDI, s_ebp = EBP, s_ret = cpu.last_ret;
    ECX = this_ptr;
    PUSH32(a0);
    guest_call(addr);
    uint32_t r = EAX;
    EAX = s_eax; EBX = s_ebx; ECX = s_ecx; EDX = s_edx;
    ESI = s_esi; EDI = s_edi; EBP = s_ebp; cpu.last_ret = s_ret;
    return r;
}

static uint32_t call_thiscall_2(uint32_t addr, uint32_t this_ptr, uint32_t a0, uint32_t a1)
{
    uint32_t s_eax = EAX, s_ebx = EBX, s_ecx = ECX, s_edx = EDX;
    uint32_t s_esi = ESI, s_edi = EDI, s_ebp = EBP, s_ret = cpu.last_ret;
    ECX = this_ptr;
    PUSH32(a1);
    PUSH32(a0);
    guest_call(addr);
    uint32_t r = EAX;
    EAX = s_eax; EBX = s_ebx; ECX = s_ecx; EDX = s_edx;
    ESI = s_esi; EDI = s_edi; EBP = s_ebp; cpu.last_ret = s_ret;
    return r;
}

static float pan_rem_x, pan_rem_y;
static uint64_t edge_last_us;
static uint64_t wasd_last_us;
static uint64_t in_game_last_us;
static bool can_pan_live;
static bool wasd_held[4]; /* W, A, S, D */

static int prev_music_vol = 45;
static int game_speed = 1;
static int applied_speed = 1;
static bool applying_speed;

static uint32_t last_world;
static uint32_t last_autosave_tick;
static bool quicksave_requested;

/* S4 controls state */
static uint64_t last_map_click_us;
static int32_t last_map_click_x, last_map_click_y;
static uint16_t last_map_click_sid;
static bool select_soldiers_req;
static bool jump_home_req;
static bool jump_event_req;
static int home_cycle_idx;
static uint32_t last_event_world;
static uint32_t last_event_c0, last_event_c1;
static bool has_last_event;

/* Specialist cycling state: 0=Pioneer, 1=Geologist, 2=Thief, 3=Priest, 4=Ship/Ferry */
enum { SPEC_NONE = -1, SPEC_PIONEER = 0, SPEC_GEOLOGIST, SPEC_THIEF, SPEC_PRIEST, SPEC_SHIP, SPEC_COUNT };
static int spec_cycle_req = SPEC_NONE;
static int spec_cycle_idx[SPEC_COUNT];

/* Auto-pause on focus loss state */
static int focus_pause_req; /* 1=pause, -1=resume, 0=none */
static bool auto_paused_by_focus;

/* Compact live HUD stats throttle */
static uint64_t hud_last_us;
static int hud_last_speed = -1;
static int hud_last_paused = -1;
static int hud_last_zoom = -1;

static void update_speed_title(int spd)
{
    if (spd > 1) {
        char buf[16];
        snprintf(buf, sizeof buf, "[%dx]", spd);
        video_set_title_suffix(buf);
    } else {
        video_set_title_suffix("");
    }
}

static int clamp_speed(int s)
{
    return s < 1 ? 1 : s > 4 ? 4 : s;
}

static void apply_camera_pan(uint32_t world, int px, int py)
{
    if (!px && !py)
        return;
    int32_t cx = (int32_t)RD(world + 0x2d25c) + px;
    int32_t cy = (int32_t)RD(world + 0x2d260) + py;
    WD(world + 0x2d25c, (uint32_t)cx);
    WD(world + 0x2d260, (uint32_t)cy);
    call_thiscall_0(0x0051b4d0u, world);
    WD(world + 0x2d264, 0);
}

static void center_camera_on_tile(uint32_t world, uint32_t c0, uint32_t c1)
{
    call_thiscall_2(0x0051b560u, world, c0, c1);
    WD(world + 0x2d264, 0);
}

static void adjust_map_zoom(float next, bool show_toast)
{
    if (!patch_on(P_MAP_ZOOM))
        next = 1.0f;
    if (next < 1.0f) next = 1.0f;
    if (next > 2.5f) next = 2.5f;
    if (next < 1.02f) next = 1.0f;
    float prev = video_get_map_zoom();
    if (fabsf(next - prev) < 0.005f)
        return;
    video_set_map_zoom(next);
    if (show_toast)
        video_toast("Zoom: %d%%", (int)(next * 100.0f + 0.5f));
}

static void handle_pan_and_edge(uint32_t game_ui, uint32_t world)
{
    bool can_pan = world != 0 && RD(game_ui + 0x220) == 0 && RB(0x7deb55) == 0 && RB(0x7a800b) == 0;
    can_pan_live = can_pan;
    if (!can_pan)
        memset(wasd_held, 0, sizeof wasd_held);

    /* Always keep S3's ScrollMode at 0 so RMB-drag camera panning stays enabled;
     * edge_scroll=1 is handled cleanly below without disabling RMB drag. */
    if (!patch_on(P_EDGE_SCROLL) && RD(0x7dfd80) != 0)
        WD(0x7dfd80, 0);

    float zdelta = 0.0f;
    if (video_take_pinch_zoom(&zdelta)) {
        if (can_pan && patch_on(P_MAP_ZOOM)) {
            float cur = video_get_map_zoom();
            float next = cur * (1.0f + zdelta);
            adjust_map_zoom(next, true);
        }
    }
    if (!patch_on(P_MAP_ZOOM) && video_get_map_zoom() > 1.001f)
        video_set_map_zoom(1.0f);

    float zdiv = video_get_map_zoom();
    if (zdiv < 1.0f) zdiv = 1.0f;

    float dx = 0.0f, dy = 0.0f;
    if (video_take_pan(&dx, &dy)) {
        if (can_pan && patch_on(P_TWO_FINGER_PAN)) {
            int pct = settings_get(SET_PAN_SPEED, 100);
            if (pct < 10) pct = 10;
            if (pct > 500) pct = 500;
            float scale = (40.0f * ((float)pct / 100.0f)) / zdiv;
            pan_rem_x += dx * scale;
            pan_rem_y += dy * scale;
            int px = (int)pan_rem_x;
            int py = (int)pan_rem_y;
            pan_rem_x -= (float)px;
            pan_rem_y -= (float)py;
            apply_camera_pan(world, px, py);
        } else {
            pan_rem_x = pan_rem_y = 0.0f;
        }
    }

    /* Smooth WASD camera panning */
    if (can_pan && patch_on(P_WASD_PAN) && (wasd_held[0] || wasd_held[1] || wasd_held[2] || wasd_held[3])) {
        uint64_t now = host_time_us();
        if (!wasd_last_us)
            wasd_last_us = now;
        uint64_t dt_us = now - wasd_last_us;
        if (dt_us > 100000)
            dt_us = 16000;
        if (dt_us >= 8000) {
            wasd_last_us = now;
            int pct = settings_get(SET_PAN_SPEED, 100);
            if (pct < 10) pct = 10;
            if (pct > 500) pct = 500;
            float vx = (wasd_held[3] ? 1.0f : 0.0f) - (wasd_held[1] ? 1.0f : 0.0f);
            float vy = (wasd_held[2] ? 1.0f : 0.0f) - (wasd_held[0] ? 1.0f : 0.0f);
            if (vx != 0.0f && vy != 0.0f) {
                vx *= 0.70710678f;
                vy *= 0.70710678f;
            }
            float px_per_sec = (640.0f * ((float)pct / 100.0f)) / zdiv;
            int px = (int)lroundf(vx * px_per_sec * ((float)dt_us / 1000000.0f));
            int py = (int)lroundf(vy * px_per_sec * ((float)dt_us / 1000000.0f));
            apply_camera_pan(world, px, py);
        }
    } else {
        wasd_last_us = 0;
    }

    if (can_pan && patch_on(P_EDGE_SCROLL) && !window_mouse_down(1) && !window_mouse_down(0)) {
        if (RD(0x7dfd80) != 0)
            WD(0x7dfd80, 0);
        uint64_t now = host_time_us();
        if (!edge_last_us)
            edge_last_us = now;
        uint64_t dt_us = now - edge_last_us;
        if (dt_us > 100000)
            dt_us = 16000;
        if (dt_us >= 8000) {
            edge_last_us = now;
            int mx = (int32_t)RD(game_ui + 0x44);
            int my = (int32_t)RD(game_ui + 0x48);
            int sw = (int32_t)RD(0x730f0c);
            int sh = (int32_t)RD(0x730f10);
            int spd = (int32_t)RD(0x7acf84);
            if (spd <= 0) spd = 16;
            int step = (int)((double)spd * (double)dt_us / (20000.0 * (double)zdiv));
            if (step < 1) step = 1;
            int ex = (mx <= 0) ? -step : (sw > 0 && mx >= sw - 1) ? step : 0;
            int ey = (my <= 0) ? -step : (sh > 0 && my >= sh - 1) ? step : 0;
            apply_camera_pan(world, ex, ey);
        }
    } else {
        edge_last_us = 0;
    }
}

/* S4-style controls helpers (executed safely on the guest simulation thread) */
static void expand_same_type_selection(uint32_t game_ui, uint32_t world, uint32_t slot)
{
    if (!world || slot >= 10)
        return;
    uint32_t map_size = RD(world + 0x2d2d0);
    uint32_t local_player = RD(world + 0x2d2d4);
    if (map_size < 64 || map_size > 1024)
        return;

    uint16_t cnt = RW(0x7ad620u + slot * 2u);
    if (cnt != 1)
        return;
    uint32_t arr_base = 0x7ad634u + slot * 200u;
    uint16_t sid0 = RW(arr_base);
    uint32_t max_s = RD(world + 0x12a5e5c);
    if (sid0 < 1 || sid0 > max_s)
        return;

    uint32_t s0 = world + 0x12a5e60u + (uint32_t)sid0 * 64u;
    uint8_t stype = RB(s0 + 1);
    uint32_t cls = stype < 64 ? RD(0x658f64u + (uint32_t)stype * 4u) : 0;
    if (RB(s0) != (uint8_t)local_player || cls == 0)
        return;

    uint32_t c0 = RW(s0 + 4);
    uint32_t c1 = RW(s0 + 6);
    uint32_t count = 1;
    /* Scan spiral around clicked unit (~radius 43 tiles, covering full widescreen view) */
    for (uint32_t i = 0; i < 6000 && count < 100; i++) {
        int32_t tc0 = (int32_t)c0 + (int32_t)RD(world + 0x110a588u + i * 8u);
        int32_t tc1 = (int32_t)c1 + (int32_t)RD(world + 0x110a58cu + i * 8u);
        if (tc0 < 0 || tc1 < 0 || (uint32_t)tc0 >= map_size || (uint32_t)tc1 >= map_size)
            continue;
        uint32_t tidx = (uint32_t)tc0 * 768u + (uint32_t)tc1;
        uint16_t sid = RW(world + tidx * 24u + 0x67444u);
        if (!sid || sid == sid0 || sid > max_s)
            continue;
        uint32_t sp = world + 0x12a5e60u + (uint32_t)sid * 64u;
        if (RB(sp) != (uint8_t)local_player)
            continue;
        uint8_t t = RB(sp + 1);
        if (t >= 64 || RD(0x658f64u + (uint32_t)t * 4u) != cls)
            continue;
        bool dup = false;
        for (uint32_t k = 0; k < count; k++) {
            if (RW(arr_base + k * 2u) == sid) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;
        WW(arr_base + count * 2u, sid);
        call_thiscall_2(0x005428e0u, game_ui, sid, slot);
        count++;
    }
    if (count > 1) {
        WW(0x7ad620u + slot * 2u, (uint16_t)count);
        WD(0x7ad5f8u + slot * 4u, 1);
        WD(game_ui + 0x4c, 1);
        WD(0x7dfd6c, 0);
        WD(world + 0x2d284, 5);
        WD(world + 0x2d298, 0);
        WD(world + 0x2d27c, 1);
        video_toast("Selected %u units", count);
        DEBUG("s4_controls: double-click selected %u units of class %u (slot %u)", count, cls, slot);
    }
}

/* Hook GameUI::UpdateSelectionPanel (f_00542990, called at 0x53415f right at the end of S3's
 * WM_LBUTTONUP unit selection handler) so double-click expands synchronously before the
 * selection panel updates and can never be overwritten by a late mouse-up event. */
MOD_REPLACE(00542990)
{
    uint32_t game_ui = ECX;
    uint32_t slot = ARG(0);
    if (RD(ESP) == 0x00534164u && game_ui && slot < 10 && patch_on(P_S4_CONTROLS)) {
        uint32_t world = RD(game_ui + 0x3a0);
        int32_t dx = (int32_t)RD(0x7dfd38) - (int32_t)RD(0x7dfb9c);
        int32_t dy = (int32_t)RD(0x7dfd3c) - (int32_t)RD(0x7dfb98);
        bool small_click = abs(dx) < 8 && abs(dy) < 8;
        uint16_t cnt = RW(0x7ad620u + slot * 2u);
        uint16_t sid = (cnt == 1) ? RW(0x7ad634u + slot * 200u) : 0;
        int32_t mx = (int32_t)RD(game_ui + 0x44);
        int32_t my = (int32_t)RD(game_ui + 0x48);
        uint64_t now = host_time_us();
        if (small_click && sid != 0 &&
            last_map_click_us != 0 && (now - last_map_click_us) <= 450000ULL &&
            (sid == last_map_click_sid || (abs(mx - last_map_click_x) <= 14 && abs(my - last_map_click_y) <= 14))) {
            expand_same_type_selection(game_ui, world, slot);
            last_map_click_us = 0;
            last_map_click_sid = 0;
        } else if (small_click && sid != 0) {
            last_map_click_us = now;
            last_map_click_x = mx;
            last_map_click_y = my;
            last_map_click_sid = sid;
        } else {
            last_map_click_us = 0;
            last_map_click_sid = 0;
        }
    }
    MOD_ORIGINAL(00542990);
}

static void handle_s4_post_tick(uint32_t game_ui, uint32_t world)
{
    if (!world || !patch_on(P_S4_CONTROLS)) {
        select_soldiers_req = jump_home_req = jump_event_req = false;
        return;
    }
    uint32_t map_size = RD(world + 0x2d2d0);
    uint32_t local_player = RD(world + 0x2d2d4);
    if (map_size < 64 || map_size > 1024)
        return;

    /* 2. X: Select all visible friendly soldiers around camera center */
    if (select_soldiers_req) {
        select_soldiers_req = false;
        uint32_t slot = RD(0x7dfd68);
        if (slot >= 10) slot = 0;
        int32_t cam_x = (int32_t)RD(world + 0x2d25c);
        int32_t cam_y = (int32_t)RD(world + 0x2d260);
        int32_t map_w = (int32_t)RD(0x730f18);
        int32_t map_h = (int32_t)RD(0x730f1c);
        int32_t cc1 = (cam_y + map_h / 2 - 200) / 9;
        int32_t cc0 = ((cam_x + map_w / 2) / 8 - (int32_t)map_size - 24 + cc1) / 2;
        if (cc0 < 0) cc0 = 0;
        if (cc0 >= (int32_t)map_size) cc0 = (int32_t)map_size - 1;
        if (cc1 < 0) cc1 = 0;
        if (cc1 >= (int32_t)map_size) cc1 = (int32_t)map_size - 1;

        uint32_t arr_base = 0x7ad634u + slot * 200u;
        uint32_t max_s = RD(world + 0x12a5e5c);
        uint16_t found[100];
        uint32_t count = 0;
        for (uint32_t i = 0; i < 4500 && count < 100; i++) {
            int32_t tc0 = cc0 + (int32_t)RD(world + 0x110a588u + i * 8u);
            int32_t tc1 = cc1 + (int32_t)RD(world + 0x110a58cu + i * 8u);
            if (tc0 < 0 || tc1 < 0 || (uint32_t)tc0 >= map_size || (uint32_t)tc1 >= map_size)
                continue;
            uint32_t tidx = (uint32_t)tc0 * 768u + (uint32_t)tc1;
            uint16_t sid = RW(world + tidx * 24u + 0x67444u);
            if (!sid || sid > max_s)
                continue;
            uint32_t sp = world + 0x12a5e60u + (uint32_t)sid * 64u;
            if (RB(sp) != (uint8_t)local_player)
                continue;
            uint8_t t = RB(sp + 1);
            uint32_t cls = t < 64 ? RD(0x658f64u + (uint32_t)t * 4u) : 0;
            if (cls < 1 || cls > 9)
                continue;
            bool dup = false;
            for (uint32_t k = 0; k < count; k++) {
                if (found[k] == sid) { dup = true; break; }
            }
            if (!dup)
                found[count++] = sid;
        }
        if (count > 0) {
            for (uint32_t k = 0; k < count; k++) {
                WW(arr_base + k * 2u, found[k]);
                call_thiscall_2(0x005428e0u, game_ui, found[k], slot);
            }
            WW(0x7ad620u + slot * 2u, (uint16_t)count);
            WD(0x7ad5f8u + slot * 4u, 1);
            WD(game_ui + 0x4c, 1);
            WD(0x7dfd6c, 0);
            WD(world + 0x2d284, 5);
            WD(world + 0x2d298, 0);
            WD(world + 0x2d27c, 1);
            call_thiscall_1(0x00542990u, game_ui, slot);
            video_toast("Selected %u soldier%s", count, count == 1 ? "" : "s");
        } else {
            video_toast("No soldiers in view");
        }
    }

    /* 3. H: Cycle player's towers/castles (or fallback to first player building) */
    if (jump_home_req) {
        jump_home_req = false;
        uint32_t max_b = RD(world + 0x1499e60u);
        uint32_t candidates[64];
        int nc = 0;
        uint32_t fallback_b = 0;
        for (uint32_t bid = 1; bid <= max_b && bid < 8000; bid++) {
            uint32_t bp = world + 0x1499e60u + bid * 58u;
            if (RB(bp + 4) != (uint8_t)local_player)
                continue;
            uint8_t bt = RB(bp + 0x0a);
            if (!bt || bt == 0xff)
                continue;
            if (!fallback_b)
                fallback_b = bid;
            if ((bt == 0x0f || bt == 0x10 || bt == 0x12) && nc < 64)
                candidates[nc++] = bid;
        }
        uint32_t pick = 0;
        if (nc > 0) {
            pick = candidates[home_cycle_idx % nc];
            home_cycle_idx = (home_cycle_idx + 1) % nc;
        } else {
            pick = fallback_b;
        }
        if (pick) {
            uint32_t bp = world + 0x1499e60u + pick * 58u;
            center_camera_on_tile(world, RW(bp + 6), RW(bp + 8));
            video_toast(nc > 1 ? "HQ / Tower (%d/%d)" : "Home", (home_cycle_idx == 0 ? nc : home_cycle_idx), nc);
        }
    }

    /* 4. Space: Jump to latest game notification/alert */
    if (jump_event_req) {
        jump_event_req = false;
        if (has_last_event && last_event_world == world) {
            center_camera_on_tile(world, last_event_c0, last_event_c1);
            video_toast("Jumped to last event");
        } else {
            jump_home_req = true;
        }
    }

    /* 5. Specialist cycling: , Pioneers | . Geologists | / Thieves | M Priests | N Ships */
    if (spec_cycle_req != SPEC_NONE) {
        int kind = spec_cycle_req;
        spec_cycle_req = SPEC_NONE;
        static const char *const spec_names[SPEC_COUNT] = {
            "Pioneer", "Geologist", "Thief", "Priest", "Ship"
        };
        static const char *const spec_plural[SPEC_COUNT] = {
            "pioneers", "geologists", "thieves", "priests", "ships"
        };
        uint32_t max_s = RD(world + 0x12a5e5c);
        if (max_s > 16384u) max_s = 16384u;

        uint16_t idle_list[128], busy_list[128];
        int n_idle = 0, n_busy = 0;
        for (uint32_t sid = 1; sid <= max_s; sid++) {
            uint32_t sp = world + 0x12a5e60u + sid * 64u;
            if (RB(sp) != (uint8_t)local_player)
                continue;
            uint8_t t = RB(sp + 1);
            bool match = false;
            switch (kind) {
            case SPEC_PIONEER:   match = (t == 0x16u); break;
            case SPEC_GEOLOGIST: match = (t == 0x17u); break;
            case SPEC_THIEF:     match = (t == 0x28u); break;
            case SPEC_PRIEST:    match = (t == 0x24u); break;
            case SPEC_SHIP:      match = (t == 0x29u || t == 0x2au || t == 0x2bu); break;
            default: break;
            }
            if (!match)
                continue;
            uint16_t st = RW(sp + 0x0e);
            bool is_idle = (st <= 2u);
            if (is_idle && n_idle < 128)
                idle_list[n_idle++] = (uint16_t)sid;
            else if (!is_idle && n_busy < 128)
                busy_list[n_busy++] = (uint16_t)sid;
        }
        int total = n_idle + n_busy;
        if (total == 0) {
            video_toast("No %s", spec_plural[kind]);
        } else {
            int idx = spec_cycle_idx[kind] % total;
            spec_cycle_idx[kind] = (idx + 1) % total;
            bool picked_idle = idx < n_idle;
            uint16_t sid = picked_idle ? idle_list[idx] : busy_list[idx - n_idle];
            uint32_t sp = world + 0x12a5e60u + (uint32_t)sid * 64u;
            uint32_t slot = RD(0x7dfd68);
            if (slot >= 10) slot = 0;
            uint32_t arr_base = 0x7ad634u + slot * 200u;
            WW(arr_base, sid);
            call_thiscall_2(0x005428e0u, game_ui, sid, slot);
            WW(0x7ad620u + slot * 2u, 1);
            WD(0x7ad5f8u + slot * 4u, 1);
            WD(game_ui + 0x4c, 1);
            WD(0x7dfd6c, 0);
            WD(world + 0x2d284, 5);
            WD(world + 0x2d298, 0);
            WD(world + 0x2d27c, 1);
            call_thiscall_1(0x00542990u, game_ui, slot);
            center_camera_on_tile(world, RW(sp + 4), RW(sp + 6));
            video_toast("%s %d/%d%s", spec_names[kind], idx + 1, total, picked_idle ? " (idle)" : "");
        }
    }
}

void qol_on_focus(bool focused)
{
    if (!patch_on(P_AUTO_PAUSE)) {
        focus_pause_req = 0;
        auto_paused_by_focus = false;
        return;
    }
    focus_pause_req = focused ? -1 : 1;
}

static void handle_auto_pause(uint32_t game_ui, uint32_t world)
{
    if (!world || RD(0x7dfd2c) != 0 || dplay_in_session() || RB(0x7deb55) != 0) {
        focus_pause_req = 0;
        auto_paused_by_focus = false;
        return;
    }
    if (!patch_on(P_AUTO_PAUSE)) {
        focus_pause_req = 0;
        auto_paused_by_focus = false;
        return;
    }
    if (focus_pause_req == 1) {
        focus_pause_req = 0;
        if (RD(game_ui + 0x220) == 0) {
            WD(game_ui + 0x220, 1);
            WD(world + 0x2d284, 9);
            WD(world + 0x2d27c, 1);
            auto_paused_by_focus = true;
            rt_log("auto_pause: paused on focus lost");
        }
    } else if (focus_pause_req == -1) {
        focus_pause_req = 0;
        if (auto_paused_by_focus) {
            auto_paused_by_focus = false;
            if (RD(game_ui + 0x220) != 0) {
                WD(game_ui + 0x220, 0);
                WD(world + 0x2d284, 0);
                WD(world + 0x2d27c, 1);
                video_toast("Resumed");
                rt_log("auto_pause: resumed on focus gained");
            }
        }
    }
}

static void handle_hud_stats(uint32_t game_ui, uint32_t world)
{
    if (!world || !patch_on(P_HUD_BAR)) {
        video_set_hud_stats("");
        return;
    }
    int paused = RD(game_ui + 0x220) != 0 ? 1 : 0;
    int zpct = (int)(video_get_map_zoom() * 100.0f + 0.5f);
    uint64_t now = host_time_us();
    if (now - hud_last_us < 400000ULL &&
        paused == hud_last_paused && game_speed == hud_last_speed && zpct == hud_last_zoom)
        return;
    hud_last_us = now;
    hud_last_paused = paused;
    hud_last_speed = game_speed;
    hud_last_zoom = zpct;

    uint32_t local_player = RD(world + 0x2d2d4);
    uint32_t max_s = RD(world + 0x12a5e5c);
    if (max_s > 16384u) max_s = 16384u;

    uint32_t soldiers = 0, idle_carriers = 0;
    for (uint32_t sid = 1; sid <= max_s; sid++) {
        uint32_t sp = world + 0x12a5e60u + sid * 64u;
        if (RB(sp) != (uint8_t)local_player)
            continue;
        uint8_t t = RB(sp + 1);
        if (t == 0) {
            uint16_t st = RW(sp + 0x0e);
            if (st == 1u || st == 2u)
                idle_carriers++;
        } else if (t < 64) {
            uint32_t cls = RD(0x658f64u + (uint32_t)t * 4u);
            if (cls >= 1u && cls <= 3u)
                soldiers++;
        }
    }

    uint32_t tick = RD(0x7dfd48);
    uint32_t sec = (uint32_t)(((uint64_t)tick * 60ULL) / (uint64_t)TICKS_PER_MIN);
    uint32_t hrs = sec / 3600u;
    uint32_t mins = (sec / 60u) % 60u;
    uint32_t srem = sec % 60u;

    char clk[20];
    if (hrs > 0)
        snprintf(clk, sizeof clk, "%u:%02u:%02u", hrs, mins, srem);
    else
        snprintf(clk, sizeof clk, "%02u:%02u", mins, srem);

    char buf[120];
    int n = snprintf(buf, sizeof buf, "%s | %u sol | %u idle", clk, soldiers, idle_carriers);
    if (paused && n > 0 && (size_t)n < sizeof buf)
        n += snprintf(buf + n, sizeof buf - (size_t)n, " | PAUSED");
    else if (game_speed > 1 && n > 0 && (size_t)n < sizeof buf)
        n += snprintf(buf + n, sizeof buf - (size_t)n, " | %dx", game_speed);
    if (zpct > 101 && n > 0 && (size_t)n < sizeof buf)
        snprintf(buf + n, sizeof buf - (size_t)n, " | %d%%", zpct);
    video_set_hud_stats(buf);
}

static void handle_speed(uint32_t game_ui)
{
    if (!patch_on(P_FAST_FORWARD) || RD(0x7dfd2c) != 0 || dplay_in_session())
        game_speed = 1;
    if (game_speed == applied_speed)
        return;
    uint32_t timer = RD(game_ui + 0x3bc);
    if (!timer)
        return;
    uint32_t period = BASE_TICK_MS / (uint32_t)game_speed;
    if (period < 10)
        period = 10;
    applying_speed = true;
    call_thiscall_1(0x0060d3a0u, timer, period);
    applying_speed = false;
    applied_speed = game_speed;
    update_speed_title(game_speed);
    rt_log("speed: %dx (%u ms/tick)", game_speed, period);
}

static void handle_autosave(uint32_t game_ui, uint32_t world)
{
    uint32_t tick = RD(0x7dfd48);
    if (world != last_world || tick < last_autosave_tick) {
        last_world = world;
        last_autosave_tick = tick;
        quicksave_requested = false;
        if (world != last_event_world) {
            has_last_event = false;
            home_cycle_idx = 0;
        }
        if (world != 0 && opt.user_dir && RD(0x7dfd2c) == 0 && !dplay_in_session()) {
            int slot = settings_get(SET_AUTOSAVE_SLOT, 8);
            if (slot < 1) slot = 1;
            if (slot > 8) slot = 8;
            if (patch_on(P_AUTOSAVE)) {
                int mins = settings_get(SET_AUTOSAVE_MINUTES, 5);
                if (mins < 1) mins = 1;
                if (mins > 60) mins = 60;
                video_toast("Autosave: every %d min (Slot %d)", mins, slot);
            }
        }
        return;
    }

    bool single_player = world != 0 && RB(0x7deb55) == 0 && RD(0x7dfd2c) == 0 && !dplay_in_session();
    if (!single_player) {
        quicksave_requested = false;
        return;
    }
    if (!opt.user_dir) {
        if (quicksave_requested) {
            quicksave_requested = false;
            video_toast("No user folder for saves");
        }
        return;
    }

    int custom_ticks = settings_get("autosave_ticks", 0);
    uint32_t interval;
    if (custom_ticks > 0) {
        interval = (uint32_t)custom_ticks;
    } else {
        int mins = settings_get(SET_AUTOSAVE_MINUTES, 5);
        if (mins < 1) mins = 1;
        if (mins > 60) mins = 60;
        interval = (uint32_t)mins * TICKS_PER_MIN;
    }

    bool due = patch_on(P_AUTOSAVE) && tick > 0 && (tick - last_autosave_tick) >= interval;
    if (!quicksave_requested && !due)
        return;

    bool was_quick = quicksave_requested;
    quicksave_requested = false;
    last_autosave_tick = tick;

    int slot = settings_get(SET_AUTOSAVE_SLOT, 8);
    if (slot < 1) slot = 1;
    if (slot > 8) slot = 8;

    vfs_mkdir("Save");
    uint32_t ok = call_thiscall_2(0x0050ac40u, game_ui, 0, (uint32_t)slot) & 0xffu;
    if (ok == 1) {
        video_toast(was_quick ? "Quicksaved (Slot %d)" : "Autosaved (Slot %d)", slot);
        rt_log("%s: saved to Save\\slot%2d.sav at tick %u", was_quick ? "quicksave" : "autosave", slot, tick);
    } else {
        video_toast("Save failed (Slot %d)", slot);
        rt_log("%s: f_0050ac40 returned %u for slot %d at tick %u",
               was_quick ? "quicksave" : "autosave", ok, slot, tick);
    }
}

static bool qol_key_hook(int scancode, uint16_t mod, bool down)
{
    bool hmod = HOST_MOD_DOWN(mod);
    bool any_mod = (mod & (SDL_KMOD_GUI | SDL_KMOD_CTRL | SDL_KMOD_ALT)) != 0;
    bool shift = (mod & SDL_KMOD_SHIFT) != 0;
    bool in_map = in_game_last_us != 0 && (host_time_us() - in_game_last_us) < 500000ULL;

    /* WASD camera panning key tracking (active only in-game when not typing in chat/dialogs) */
    if (scancode == SDL_SCANCODE_W || scancode == SDL_SCANCODE_A ||
        scancode == SDL_SCANCODE_S || scancode == SDL_SCANCODE_D) {
        int idx = scancode == SDL_SCANCODE_W ? 0 : scancode == SDL_SCANCODE_A ? 1
                : scancode == SDL_SCANCODE_S ? 2 : 3;
        if (!down) {
            bool was = wasd_held[idx];
            wasd_held[idx] = false;
            return was;
        }
        if (in_map && can_pan_live && patch_on(P_WASD_PAN) && !any_mod) {
            wasd_held[idx] = true;
            return true;
        }
    }

    if (!down)
        return false;

    /* Live CD music volume controls (always active: Cmd on macOS, Ctrl on Linux) */
    if (hmod && (scancode == SDL_SCANCODE_MINUS || scancode == SDL_SCANCODE_KP_MINUS)) {
        int v = winmm_get_music_volume() - 10;
        if (v < 0) v = 0;
        winmm_set_music_volume(v);
        settings_set(SET_MUSIC_VOLUME, v);
        video_toast("Music: %d%%", v);
        return true;
    }
    if (hmod && (scancode == SDL_SCANCODE_EQUALS || scancode == SDL_SCANCODE_KP_PLUS)) {
        int v = winmm_get_music_volume() + 10;
        if (v > 100) v = 100;
        winmm_set_music_volume(v);
        settings_set(SET_MUSIC_VOLUME, v);
        video_toast("Music: %d%%", v);
        return true;
    }
    if (hmod && shift && scancode == SDL_SCANCODE_M) {
        int cur = winmm_get_music_volume();
        int next;
        if (cur > 0) {
            prev_music_vol = cur;
            next = 0;
        } else {
            next = prev_music_vol > 0 ? prev_music_vol : 45;
        }
        winmm_set_music_volume(next);
        settings_set(SET_MUSIC_VOLUME, next);
        video_toast(next ? "Music: %d%%" : "Music: Muted", next);
        return true;
    }

    /* Map Zoom hotkeys (in-game, not typing): =/+ zoom in, - zoom out, Cmd/Ctrl+0 / KP_0 reset 100% */
    if (in_map && can_pan_live && patch_on(P_MAP_ZOOM)) {
        if (!any_mod && (scancode == SDL_SCANCODE_EQUALS || scancode == SDL_SCANCODE_KP_PLUS)) {
            float cur = video_get_map_zoom();
            adjust_map_zoom(floorf(cur * 4.0f + 0.01f) * 0.25f + 0.25f, true);
            return true;
        }
        if (!any_mod && (scancode == SDL_SCANCODE_MINUS || scancode == SDL_SCANCODE_KP_MINUS)) {
            float cur = video_get_map_zoom();
            adjust_map_zoom(ceilf(cur * 4.0f - 0.01f) * 0.25f - 0.25f, true);
            return true;
        }
        if ((hmod && scancode == SDL_SCANCODE_0) || (!any_mod && scancode == SDL_SCANCODE_KP_0)) {
            adjust_map_zoom(1.0f, true);
            return true;
        }
    }

    /* Compact Economy & Military HUD Bar toggle: L (in-game, not typing) */
    if (in_map && can_pan_live && !any_mod && !shift && scancode == SDL_SCANCODE_L) {
        int next = patch_on(P_HUD_BAR) ? 0 : 1;
        settings_set(patch_defs[P_HUD_BAR].key, next);
        video_apply_hud_bar();
        hud_last_us = 0;
        video_toast("HUD Bar: %s", next ? "On" : "Off");
        return true;
    }

    /* Settlers IV-style & Specialist cycling hotkeys (in-game, not typing) */
    if (in_map && can_pan_live && patch_on(P_S4_CONTROLS) && !any_mod && !shift) {
        if (scancode == SDL_SCANCODE_X) {
            select_soldiers_req = true;
            return true;
        }
        if (scancode == SDL_SCANCODE_H) {
            jump_home_req = true;
            return true;
        }
        if (scancode == SDL_SCANCODE_SPACE) {
            jump_event_req = true;
            return true;
        }
        if (scancode == SDL_SCANCODE_COMMA) {
            spec_cycle_req = SPEC_PIONEER;
            return true;
        }
        if (scancode == SDL_SCANCODE_PERIOD) {
            spec_cycle_req = SPEC_GEOLOGIST;
            return true;
        }
        if (scancode == SDL_SCANCODE_SLASH) {
            spec_cycle_req = SPEC_THIEF;
            return true;
        }
        if (scancode == SDL_SCANCODE_M) {
            spec_cycle_req = SPEC_PRIEST;
            return true;
        }
        if (scancode == SDL_SCANCODE_N) {
            spec_cycle_req = SPEC_SHIP;
            return true;
        }
    }

    /* In-game Fast-Forward hotkeys: ] faster, [ slower, \ reset to 1x (single-player only) */
    if (in_map && can_pan_live && patch_on(P_FAST_FORWARD) && RD(0x7dfd2c) == 0 && !dplay_in_session() &&
        !any_mod) {
        if (scancode == SDL_SCANCODE_RIGHTBRACKET) {
            int next = clamp_speed(game_speed + 1);
            game_speed = next;
            video_toast("Speed: %dx", next);
            return true;
        }
        if (scancode == SDL_SCANCODE_LEFTBRACKET) {
            int next = clamp_speed(game_speed - 1);
            game_speed = next;
            video_toast("Speed: %dx", next);
            return true;
        }
        if (scancode == SDL_SCANCODE_BACKSLASH) {
            game_speed = 1;
            video_toast("Speed: 1x");
            return true;
        }
    }

    /* In-game Quicksave: Cmd+S (macOS) / Ctrl+S (Linux) */
    if (in_map && hmod && !shift && scancode == SDL_SCANCODE_S) {
        quicksave_requested = true;
        return true;
    }

    /* Cycle Autosave option: Cmd/Ctrl+Shift+A (Off -> 2m -> 5m -> 10m -> 15m) */
    if (hmod && shift && scancode == SDL_SCANCODE_A) {
        static const int intervals[] = {0, 2, 5, 10, 15};
        int cur = patch_on(P_AUTOSAVE) ? settings_get(SET_AUTOSAVE_MINUTES, 5) : 0;
        int next = intervals[0];
        for (size_t i = 0; i < sizeof intervals / sizeof *intervals; i++) {
            if (intervals[i] > cur) {
                next = intervals[i];
                break;
            }
        }
        if (next == 0) {
            settings_set(patch_defs[P_AUTOSAVE].key, 0);
            video_toast("Autosave: Off");
        } else {
            int slot = settings_get(SET_AUTOSAVE_SLOT, 8);
            if (slot < 1) slot = 1;
            if (slot > 8) slot = 8;
            settings_set(patch_defs[P_AUTOSAVE].key, 1);
            settings_set(SET_AUTOSAVE_MINUTES, next);
            video_toast("Autosave: every %d min (Slot %d)", next, slot);
        }
        return true;
    }

    /* Building / economy micromanagement hotkeys (patches/s3_modern.c) */
    if (in_map && can_pan_live && s3_modern_handle_key(scancode, mod, down))
        return true;

    return false;
}

static void s3_qol_init(void)
{
    video_set_key_hook(qol_key_hook);
}

/* Capture game notifications (World::AddGameNotification) for Space event jump */
MOD_REPLACE(004fec10)
{
    uint32_t world = ECX;
    uint32_t player = ARG(0);
    uint32_t c0 = ARG(2);
    uint32_t c1 = ARG(3);
    if (world && player == RD(world + 0x2d2d4)) {
        uint32_t map_size = RD(world + 0x2d2d0);
        if (c0 < map_size && c1 < map_size) {
            last_event_world = world;
            last_event_c0 = c0;
            last_event_c1 = c1;
            has_last_event = true;
        }
    }
    MOD_ORIGINAL(004fec10);
}

/* WaitableTimer SetPeriod: thiscall f_0060d3a0(period_ms).
 * S3 initializes its main simulation tick timer with 0x40 (64 ms). */
MOD_REPLACE(0060d3a0)
{
    if (!applying_speed && ARG(0) == BASE_TICK_MS) {
        int init_spd = (patch_on(P_FAST_FORWARD) && RD(0x7dfd2c) == 0 && !dplay_in_session())
                           ? clamp_speed(settings_get("game_speed", 1))
                           : 1;
        game_speed = applied_speed = init_spd;
        uint32_t period = BASE_TICK_MS / (uint32_t)init_spd;
        if (period < 10)
            period = 10;
        WD(ESP + 4, period);
        update_speed_title(init_spd);
        if (init_spd > 1)
            rt_log("speed: starting at %dx (%u ms/tick)", init_spd, period);
    }
    MOD_ORIGINAL(0060d3a0);
}

/* Main Menu native "Options" VCButton injection:
 * Adds a real Settlers III button in the left column between Load Game and Online Help
 * (shifting Online Help / Tips & Tricks / Credits cleanly) and routes clicks to options_ui. */
#define OPT_FUNCTOR_MAGIC 0x53334f50u /* 'S3OP' */
static uint32_t opt_mem;              /* guest block: 0x00=VCButton(0x94), 0xa0=functor(0x18), 0xc0=rect(0x10), 0xd0=str */
static bool opt_btn_ready;

static void set_widget_rect(uint32_t widget, int x1, int y1, int x2, int y2, uint32_t tmp_rect)
{
    WD(tmp_rect + 0, (uint32_t)x1);
    WD(tmp_rect + 4, (uint32_t)y1);
    WD(tmp_rect + 8, (uint32_t)x2);
    WD(tmp_rect + 12, (uint32_t)y2);
    call_thiscall_1(0x004156e0u, widget, tmp_rect);
}

/* VCMainMenu::VCMainMenu(arg0, arg1, arg2): stdcall-thiscall returning this in EAX */
MOD_REPLACE(00474010)
{
    video_set_in_game_map(false);
    video_set_hud_stats("");
    MOD_ORIGINAL(00474010);
    uint32_t mm = EAX;
    if (!mm)
        return;

    uint32_t s_eax = EAX, s_ebx = EBX, s_ecx = ECX, s_edx = EDX;
    uint32_t s_esi = ESI, s_edi = EDI, s_ebp = EBP, s_ret = cpu.last_ret;

    if (!opt_mem)
        opt_mem = heap_alloc(process_heap(), 0x100, true);
    if (opt_mem) {
        uint32_t btn = opt_mem;
        uint32_t functor = opt_mem + 0xa0;
        uint32_t rect = opt_mem + 0xc0;
        uint32_t str_buf = opt_mem + 0xd0;

        /* Shift Online Help / Tips & Tricks / Credits to make a clean slot below Load Game
         * while keeping Exit Game (540..572) and Version 1.60 (572..596) untouched. */
        set_widget_rect(mm + 0x568 + 0x74, 80, 422, 252, 454, rect); /* Online Help */
        set_widget_rect(mm + 0x5fc + 0x74, 80, 460, 252, 492, rect); /* Tips & Tricks */
        set_widget_rect(mm + 0x690 + 0x74, 80, 498, 252, 530, rect); /* Credits */

        if (!opt_btn_ready) {
            WD(rect + 0, 80);
            WD(rect + 4, 384);
            WD(rect + 8, 252);
            WD(rect + 12, 416);

            /* VCButton::VCButton(rect, str_id=Credits, toggle=0, skin=0x20000, is_most_derived=1) */
            ECX = btn;
            PUSH32(1);
            PUSH32(0x20000u);
            PUSH32(0);
            PUSH32(0x900d4u);
            PUSH32(rect);
            guest_call(0x0041b640u);

            /* Replace label with "Options" via S3's own std::string::assign */
            memcpy(MEM_PTR(str_buf), "Options", 8);
            call_thiscall_2(0x004021c0u, btn + 0x5c, str_buf, 7);

            /* Wire functor { vtable=0x657b04, magic='S3OP', 0, 0, 0 } */
            WD(functor + 0x00, 0x657b04u);
            WD(functor + 0x04, OPT_FUNCTOR_MAGIC);
            WD(functor + 0x08, 0);
            WD(functor + 0x0c, 0);
            WD(functor + 0x10, 0);
            WD(btn + 0x38, functor);
            opt_btn_ready = true;
        }

        /* Match the active edition skin (Base/Amazon/Gold) and text colour of Exit Game */
        WD(btn + 0x4c, RD(mm + 0x724 + 0x4c));
        call_thiscall_1(0x0041b960u, btn, 0xau);

        /* Register our native VCButton widget with VCMainMenu's child container */
        call_thiscall_1(0x00416f10u, mm + 0x38, btn + 0x74);
    }

    EAX = s_eax; EBX = s_ebx; ECX = s_ecx; EDX = s_edx;
    ESI = s_esi; EDI = s_edi; EBP = s_ebp; cpu.last_ret = s_ret;
}

/* Menu button click functor dispatcher: intercept our Options button magic marker */
MOD_REPLACE(0044cd00)
{
    if (ECX && RD(ECX + 4) == OPT_FUNCTOR_MAGIC) {
        options_ui_open();
        MOD_RETURN(4, 0);
        return;
    }
    MOD_ORIGINAL(0044cd00);
}

/* Native mouse wheel / two-finger scroll support for ALL S3 menu scrollable lists & text boxes.
 * S3 (1998) never wired WM_MOUSEWHEEL (0x020A) into its VCListBox/VCTextArea/VCListView widgets,
 * which all embed a VCScrollBar (constructed at 0x41df70, destroyed at 0x41e210, scrolled via 0x41e290). */
typedef struct {
    uint32_t sb;
    uint32_t parent;
    uint32_t paint_seq;
} UiScrollEntry;

#define MAX_UI_SCROLLBARS 64
static UiScrollEntry ui_scrollbars[MAX_UI_SCROLLBARS];
static int ui_scrollbar_count;
static uint32_t ui_paint_seq;
static int ui_wheel_acc;

static uint32_t vc_widget_of(uint32_t obj)
{
    if (obj < 0x00100000u || obj > 0x7fff0000u)
        return 0;
    uint32_t vb = RD(obj + 4u);
    if (vb < 0x00650000u || vb > 0x006b0000u)
        return 0;
    int32_t off = (int32_t)RD(vb + 4u);
    if (off < 0 || off > 0x2000)
        return 0;
    uint32_t w = obj + 4u + (uint32_t)off;
    uint32_t vt = RD(w);
    return (vt >= 0x00650000u && vt <= 0x006b0000u) ? w : 0;
}

/* VCScrollBar::VCScrollBar(rect, arg1, arg2): register live scrollbars with their parent widget */
MOD_REPLACE(0041df70)
{
    uint32_t sb = ECX;
    uint32_t ret_addr = RD(ESP);
    uint32_t parent = 0;
    if (ret_addr == 0x0041eaf9u || ret_addr == 0x004205d3u)
        parent = sb - 0xc0u;   /* VCListBox / VCTextArea */
    else if (ret_addr == 0x0042369bu)
        parent = sb - 0x198u;  /* VCListView */

    MOD_ORIGINAL(0041df70);

    if (!sb)
        return;
    for (int i = 0; i < ui_scrollbar_count; i++) {
        if (ui_scrollbars[i].sb == sb) {
            ui_scrollbars[i].parent = parent;
            ui_scrollbars[i].paint_seq = ++ui_paint_seq;
            return;
        }
    }
    if (ui_scrollbar_count < MAX_UI_SCROLLBARS)
        ui_scrollbars[ui_scrollbar_count++] = (UiScrollEntry){sb, parent, ++ui_paint_seq};
}

/* VCScrollBar::~VCScrollBar(): ECX is sb + 0xb8 */
MOD_REPLACE(0041e210)
{
    uint32_t sb = ECX - 0xb8u;
    for (int i = 0; i < ui_scrollbar_count; i++) {
        if (ui_scrollbars[i].sb == sb) {
            ui_scrollbars[i] = ui_scrollbars[--ui_scrollbar_count];
            break;
        }
    }
    MOD_ORIGINAL(0041e210);
}

/* VCWidget::Paint(): bump paint_seq for topmost-dialog disambiguation */
MOD_REPLACE(00415aa0)
{
    uint32_t w = ECX;
    for (int i = 0; i < ui_scrollbar_count; i++) {
        uint32_t pw = ui_scrollbars[i].parent ? vc_widget_of(ui_scrollbars[i].parent) : 0;
        uint32_t sw = vc_widget_of(ui_scrollbars[i].sb);
        if (w == pw || w == sw) {
            ui_scrollbars[i].paint_seq = ++ui_paint_seq;
            break;
        }
    }
    MOD_ORIGINAL(00415aa0);
}

/* Main window message handler: route WM_MOUSEWHEEL (0x020A) to the scrollable list under cursor */
MOD_REPLACE(0045c860)
{
    if (ARG(1) == 0x020au && ui_scrollbar_count > 0) {
        int16_t delta = (int16_t)(ARG(2) >> 16);
        int mx = (int16_t)(ARG(3) & 0xffffu);
        int my = (int16_t)(ARG(3) >> 16);
        ui_wheel_acc += (int)delta;
        int lines = ui_wheel_acc / 40; /* 120 (1 notch) = 3 lines; trackpad steps 1 line smoothly */
        if (lines != 0) {
            ui_wheel_acc -= lines * 40;
            uint32_t best_sb = 0;
            uint32_t best_seq = 0;
            for (int i = 0; i < ui_scrollbar_count; i++) {
                uint32_t sb = ui_scrollbars[i].sb;
                uint32_t sw = vc_widget_of(sb);
                uint32_t pw = ui_scrollbars[i].parent ? vc_widget_of(ui_scrollbars[i].parent) : sw;
                if (!sw || !pw)
                    continue;
                if (RD(sw + 0x18u) == 0 || RD(pw + 0x18u) == 0)
                    continue;
                int32_t total = (int32_t)RD(sb + 0x2e0u);
                int32_t page = (int32_t)RD(sb + 0x2e8u);
                if (total <= page)
                    continue;
                int32_t l = (int32_t)RD(pw + 8u);
                int32_t t = (int32_t)RD(pw + 12u);
                int32_t r = (int32_t)RD(pw + 16u);
                int32_t b = (int32_t)RD(pw + 20u);
                if (mx >= l && mx < r && my >= t && my < b) {
                    if (!best_sb || ui_scrollbars[i].paint_seq >= best_seq) {
                        best_sb = sb;
                        best_seq = ui_scrollbars[i].paint_seq;
                    }
                }
            }
            if (best_sb) {
                call_thiscall_1(0x0041e290u, best_sb, (uint32_t)(-lines));
                MOD_RETURN(16, 0);
                return;
            }
        } else {
            MOD_RETURN(16, 0);
            return;
        }
    }
    MOD_ORIGINAL(0045c860);
}

/* Main in-game UI/input tick handler: ECX = game_ui */
MOD_REPLACE(00524fa0)
{
    uint32_t game_ui = ECX;
    uint32_t world = RD(game_ui + 0x3a0);
    video_set_in_game_map(world != 0);
    if (world != 0) {
        in_game_last_us = host_time_us();
        static uint32_t zoom_init_world;
        if (world != zoom_init_world) {
            zoom_init_world = world;
            int zpct = settings_get("zoom_level", 100);
            if (zpct > 100 && patch_on(P_MAP_ZOOM))
                adjust_map_zoom((float)zpct / 100.0f, false);
        }
    }
    handle_auto_pause(game_ui, world);
    handle_pan_and_edge(game_ui, world);
    handle_speed(game_ui);
    handle_autosave(game_ui, world);
    handle_hud_stats(game_ui, world);

    uint32_t prev_drag = RD(0x7dfd34);
    MOD_ORIGINAL(00524fa0);

    uint32_t post_world = RD(game_ui + 0x3a0);
    if (prev_drag != 0 && RD(0x7dfd34) == 0) {
        uint32_t slot = RD(0x7dfd68);
        uint16_t cnt = (slot < 10) ? RW(0x7ad620u + slot * 2u) : 0;
        if (cnt == 0) {
            last_map_click_us = 0;
            last_map_click_sid = 0;
        }
    }
    handle_s4_post_tick(game_ui, post_world);
}

MOD("s3_qol", s3_qol_init)
