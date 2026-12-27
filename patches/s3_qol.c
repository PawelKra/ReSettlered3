/* The Settlers III quality-of-life patches:
 * - Two-finger touchpad map panning (two_finger_pan, pan_speed)
 * - Optional screen-edge scrolling without disabling RMB drag (edge_scroll)
 * - Live CD music volume hotkeys (Cmd+- / Cmd+= / Cmd+Shift+M)
 * - Smooth 1x / 2x / 3x / 4x game speed via tick-timer scaling (fast_forward, [/]/\)
 * - Periodic single-player autosave & Cmd+S quicksave (autosave, autosave_minutes, autosave_slot) */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "mod.h"
#include "patchlist.h"
#include "rt.h"

#define BASE_TICK_MS 64u
#define TICKS_PER_MIN 882u /* 0x372, matching S3's own F12 1-minute skip */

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
static uint64_t in_game_last_us;

static int prev_music_vol = 45;
static int game_speed = 1;
static int applied_speed = 1;
static bool applying_speed;

static uint32_t last_world;
static uint32_t last_autosave_tick;
static bool quicksave_requested;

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

static void handle_pan_and_edge(uint32_t game_ui, uint32_t world)
{
    bool can_pan = world != 0 && RD(game_ui + 0x220) == 0 && RB(0x7deb55) == 0 && RB(0x7a800b) == 0;

    /* Always keep S3's ScrollMode at 0 so RMB-drag camera panning stays enabled;
     * edge_scroll=1 is handled cleanly below without disabling RMB drag. */
    if (!patch_on(P_EDGE_SCROLL) && RD(0x7dfd80) != 0)
        WD(0x7dfd80, 0);

    float dx = 0.0f, dy = 0.0f;
    if (video_take_pan(&dx, &dy)) {
        if (can_pan && patch_on(P_TWO_FINGER_PAN)) {
            int pct = settings_get(SET_PAN_SPEED, 100);
            if (pct < 10) pct = 10;
            if (pct > 500) pct = 500;
            float scale = 40.0f * ((float)pct / 100.0f);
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
            int step = (int)((double)spd * (double)dt_us / 20000.0);
            if (step < 1) step = 1;
            int ex = (mx <= 0) ? -step : (sw > 0 && mx >= sw - 1) ? step : 0;
            int ey = (my <= 0) ? -step : (sh > 0 && my >= sh - 1) ? step : 0;
            apply_camera_pan(world, ex, ey);
        }
    } else {
        edge_last_us = 0;
    }
}

static void handle_speed(uint32_t game_ui)
{
    if (!patch_on(P_FAST_FORWARD))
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
        if (world != 0 && opt.user_dir) {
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

    bool single_player = world != 0 && RB(0x7deb55) == 0 && RD(0x7dfd2c) == 0;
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
    if (!down)
        return false;
    bool cmd = (mod & SDL_KMOD_GUI) != 0;
    bool shift = (mod & SDL_KMOD_SHIFT) != 0;
    bool in_map = in_game_last_us != 0 && (host_time_us() - in_game_last_us) < 500000ULL;

    /* Live CD music volume controls (always active) */
    if (cmd && (scancode == SDL_SCANCODE_MINUS || scancode == SDL_SCANCODE_KP_MINUS)) {
        int v = winmm_get_music_volume() - 10;
        if (v < 0) v = 0;
        winmm_set_music_volume(v);
        settings_set(SET_MUSIC_VOLUME, v);
        video_toast("Music: %d%%", v);
        return true;
    }
    if (cmd && (scancode == SDL_SCANCODE_EQUALS || scancode == SDL_SCANCODE_KP_PLUS)) {
        int v = winmm_get_music_volume() + 10;
        if (v > 100) v = 100;
        winmm_set_music_volume(v);
        settings_set(SET_MUSIC_VOLUME, v);
        video_toast("Music: %d%%", v);
        return true;
    }
    if (cmd && shift && scancode == SDL_SCANCODE_M) {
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

    /* In-game Fast-Forward hotkeys: ] faster, [ slower, \ reset to 1x */
    if (in_map && patch_on(P_FAST_FORWARD)) {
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

    /* In-game Quicksave: Cmd+S */
    if (in_map && cmd && !shift && scancode == SDL_SCANCODE_S) {
        quicksave_requested = true;
        return true;
    }

    /* Cycle Autosave option: Cmd+Shift+A (Off -> 2m -> 5m -> 10m -> 15m) */
    if (cmd && shift && scancode == SDL_SCANCODE_A) {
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

    return false;
}

static void s3_qol_init(void)
{
    video_set_key_hook(qol_key_hook);
}

/* WaitableTimer SetPeriod: thiscall f_0060d3a0(period_ms).
 * S3 initializes its main simulation tick timer with 0x40 (64 ms). */
MOD_REPLACE(0060d3a0)
{
    if (!applying_speed && ARG(0) == BASE_TICK_MS) {
        int init_spd = patch_on(P_FAST_FORWARD) ? clamp_speed(settings_get("game_speed", 1)) : 1;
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

/* Main in-game UI/input tick handler: ECX = game_ui */
MOD_REPLACE(00524fa0)
{
    uint32_t game_ui = ECX;
    uint32_t world = RD(game_ui + 0x3a0);
    if (world != 0)
        in_game_last_us = host_time_us();
    handle_pan_and_edge(game_ui, world);
    handle_speed(game_ui);
    handle_autosave(game_ui, world);
    MOD_ORIGINAL(00524fa0);
}

MOD("s3_qol", s3_qol_init)
