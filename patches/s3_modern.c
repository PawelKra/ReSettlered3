/* The Settlers III gameplay bugfixes & micromanagement modernization patches:
 * 1. Unblock workers (unblock_workers): nudges idle carriers off tiles needed by
 *    farmers, foresters, vintners, beekeepers, rice farmers, woodcutters & waterworkers.
 * 2. Smart work centers (smart_work_area): automatically keeps woodcutters, foresters,
 *    and waterworks centered on closest valid resources/clearings/rivers without manual resets.
 * 3. Construction site limits & prioritization (construction_qol, max_diggers, max_builders):
 *    global + per-site digger/builder caps (Shift+1..8 / Shift+0) and priority toggle (P)
 *    boosting both worker assignment and plank/stone delivery.
 * 4. Mine food delivery priority (mine_priority): boosts hungry mines & per-mine priority (P).
 * 5. House idle-settler gathering point (house_gather): toggle selected house (G) so idle
 *    carriers gather cleanly near it instead of blocking fields.
 * 6. Market & landing place production-only sourcing (market_prod_only): prevents markets
 *    and landing places from shuttling goods out of storages/markets (with per-building P override).
 *
 * All custom per-building state lives host-side and resets automatically on world change,
 * preserving 100% binary save-game compatibility with vanilla Settlers III 1.60. */
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "patchlist.h"
#include "rt.h"

#define MAX_BUILDINGS 8192u
#define MAX_SETTLERS 16384u

/* S3 Building type IDs (building + 0x0a) */
#define BTYPE_STORAGE       0x01u
#define BTYPE_WOODCUTTER    0x02u
#define BTYPE_FORESTER      0x05u
#define BTYPE_COAL_MINE     0x07u
#define BTYPE_IRON_MINE     0x08u
#define BTYPE_GOLD_MINE     0x09u
#define BTYPE_WATERWORKS    0x18u
#define BTYPE_HOUSE_SMALL   0x1au
#define BTYPE_HOUSE_MED     0x1bu
#define BTYPE_HOUSE_LARGE   0x1cu
#define BTYPE_SULFUR_MINE   0x1du
#define BTYPE_LANDING_PLACE 0x21u
#define BTYPE_MARKET        0x22u
#define BTYPE_GEM_MINE      0x25u
#define BTYPE_MINE_EX       0x38u

/* S3 Settler type IDs (settler + 0x01) */
#define STYPE_CARRIER       0x00u
#define STYPE_DIGGER        0x01u
#define STYPE_BUILDER       0x02u
#define STYPE_WOODCUTTER    0x03u
#define STYPE_FORESTER      0x07u
#define STYPE_WATERWORKER   0x10u
#define STYPE_FARMER        0x11u
#define STYPE_VINTNER       0x1du
#define STYPE_BEEKEEPER     0x26u
#define STYPE_RICE_FARMER   0x2du

static uint32_t active_world;
static uint32_t last_periodic_tick;

/* Host-side per-building metadata (cleared when world pointer changes) */
static uint8_t b_priority[MAX_BUILDINGS];      /* 1 = prioritized construction site or mine */
static uint8_t b_worker_cap[MAX_BUILDINGS];    /* 0 = use global default, 1..8 = per-site max diggers/builders */
static uint8_t b_market_all_src[MAX_BUILDINGS];/* 1 = allow storages for this market/landing place */
static uint8_t b_house_gather[MAX_BUILDINGS];  /* 1 = designated idle-settler gathering house */
static uint8_t b_last_type[MAX_BUILDINGS];     /* detect slot reuse / demolish */
static uint32_t s_nudge_tick[MAX_SETTLERS];    /* cooldown per settler to avoid pathfinding spam */

/* Queued key actions executed safely on the guest simulation thread */
static bool req_toggle_priority;
static bool req_toggle_gather;
static int req_set_cap = -1; /* -1 none, 0 reset default, 1..8 explicit limit */

static uint32_t call_thiscall_3(uint32_t addr, uint32_t this_ptr, uint32_t a0, uint32_t a1, uint32_t a2)
{
    uint32_t s_eax = EAX, s_ebx = EBX, s_ecx = ECX, s_edx = EDX;
    uint32_t s_esi = ESI, s_edi = EDI, s_ebp = EBP, s_ret = cpu.last_ret;
    ECX = this_ptr;
    PUSH32(a2);
    PUSH32(a1);
    PUSH32(a0);
    guest_call(addr);
    uint32_t r = EAX;
    EAX = s_eax; EBX = s_ebx; ECX = s_ecx; EDX = s_edx;
    ESI = s_esi; EDI = s_edi; EBP = s_ebp; cpu.last_ret = s_ret;
    return r;
}

static bool is_mine_type(uint8_t bt)
{
    return bt == BTYPE_COAL_MINE || bt == BTYPE_IRON_MINE || bt == BTYPE_GOLD_MINE ||
           bt == BTYPE_SULFUR_MINE || bt == BTYPE_GEM_MINE || bt == BTYPE_MINE_EX;
}

static bool is_house_type(uint8_t bt)
{
    return bt == BTYPE_HOUSE_SMALL || bt == BTYPE_HOUSE_MED || bt == BTYPE_HOUSE_LARGE;
}

static bool is_trade_type(uint8_t bt)
{
    return bt == BTYPE_MARKET || bt == BTYPE_LANDING_PLACE;
}

static bool is_unblockable_worker(uint32_t stype)
{
    return stype == STYPE_FARMER || stype == STYPE_FORESTER || stype == STYPE_VINTNER ||
           stype == STYPE_BEEKEEPER || stype == STYPE_RICE_FARMER ||
           stype == STYPE_WOODCUTTER || stype == STYPE_WATERWORKER;
}

static inline uint32_t bldg_ptr(uint32_t world, uint32_t bid)
{
    return world + 0x1499e60u + bid * 58u;
}

static inline uint32_t settler_ptr(uint32_t world, uint32_t sid)
{
    return world + 0x12a5e60u + sid * 64u;
}

static inline uint32_t tile_base(uint32_t world, uint32_t c0, uint32_t c1)
{
    return world + (c0 * 768u + c1) * 24u;
}

static inline uint16_t tile_eco_sector(uint32_t world, uint32_t c0, uint32_t c1)
{
    return RW(tile_base(world, c0, c1) + 0x67458u);
}

static void reset_world_state(uint32_t world)
{
    active_world = world;
    last_periodic_tick = 0;
    memset(b_priority, 0, sizeof b_priority);
    memset(b_worker_cap, 0, sizeof b_worker_cap);
    memset(b_market_all_src, 0, sizeof b_market_all_src);
    memset(b_house_gather, 0, sizeof b_house_gather);
    memset(b_last_type, 0, sizeof b_last_type);
    memset(s_nudge_tick, 0, sizeof s_nudge_tick);
    req_toggle_priority = false;
    req_toggle_gather = false;
    req_set_cap = -1;
}

static void sync_building_slot(uint32_t world, uint32_t bid)
{
    if (!bid || bid >= MAX_BUILDINGS)
        return;
    uint32_t bp = bldg_ptr(world, bid);
    uint8_t bt = RB(bp + 0x0a);
    if (bt != b_last_type[bid]) {
        b_last_type[bid] = bt;
        b_priority[bid] = 0;
        b_worker_cap[bid] = 0;
        b_market_all_src[bid] = 0;
        b_house_gather[bid] = 0;
    }
}

/* Safely nudge an idle carrier (state == 1) to a nearby walkable tile in the same EcoSector.
 * Uses S3's own state 2 (idle walking) so the EcoSector idle-settler linked list stays intact. */
static bool nudge_idle_carrier(uint32_t world, uint32_t sid, uint32_t target_c0, uint32_t target_c1,
                               uint32_t min_spiral, uint32_t max_spiral, uint32_t avoid_c0, uint32_t avoid_c1)
{
    if (!sid || sid >= MAX_SETTLERS)
        return false;
    uint32_t tick = RD(0x7dfd48);
    if (tick >= s_nudge_tick[sid] && (tick - s_nudge_tick[sid]) < 24u)
        return false;

    uint32_t sp = settler_ptr(world, sid);
    uint8_t owner = RB(sp + 0);
    if (RB(sp + 1) != STYPE_CARRIER || RW(sp + 0x0e) != 1u)
        return false;

    uint32_t map_size = RD(world + 0x2d2d0);
    if (map_size < 64 || map_size > 1024)
        return false;

    uint32_t cur_c0 = RW(sp + 4);
    uint32_t cur_c1 = RW(sp + 6);
    if (cur_c0 >= map_size || cur_c1 >= map_size)
        return false;
    uint16_t eco = tile_eco_sector(world, cur_c0, cur_c1);

    for (uint32_t i = min_spiral; i < max_spiral && i < 10000u; i++) {
        int32_t nc0 = (int32_t)target_c0 + (int32_t)RD(world + 0x110a588u + i * 8u);
        int32_t nc1 = (int32_t)target_c1 + (int32_t)RD(world + 0x110a58cu + i * 8u);
        if (nc0 < 2 || nc1 < 2 || (uint32_t)nc0 >= map_size - 2 || (uint32_t)nc1 >= map_size - 2)
            continue;
        if ((uint32_t)nc0 == avoid_c0 && (uint32_t)nc1 == avoid_c1)
            continue;
        uint32_t tb = tile_base(world, (uint32_t)nc0, (uint32_t)nc1);
        if ((RB(tb + 0x6744eu) & 0x23u) != 0)
            continue; /* obstacle, reserved, or building */
        if (RW(tb + 0x67444u) != 0)
            continue; /* already occupied by another settler */
        if (RB(tb + 0x6744cu) != owner)
            continue;
        if (RW(tb + 0x67458u) != eco)
            continue;
        /* Avoid walking onto crops/trees */
        uint8_t obj = RB(tb + 0x6744bu);
        if (obj >= 0x44u && obj <= 0x60u)
            continue;
        s_nudge_tick[sid] = tick;
        call_thiscall_3(0x00503610u, world, sid, (uint32_t)nc0, (uint32_t)nc1);
        WW(sp + 0x0e, 2u); /* idle walking state (remains cleanly in EcoSector idle list) */
        WW(sp + 0x0c, 0u);
        return true;
    }
    return false;
}

/* 1. Classic S3 Bugfix: Unblock Farmers / Foresters / Vintners / Rice Farmers / etc.
 * Hook f_00503760(c0, c1, owner, settler_type) — tile availability check called by workers. */
MOD_REPLACE(00503760)
{
    uint32_t world = ECX;
    uint32_t c0 = ARG(0);
    uint32_t c1 = ARG(1);
    uint32_t owner = ARG(2);
    uint32_t stype = ARG(3);

    MOD_ORIGINAL(00503760);
    if (EAX != 0 || !world || RD(0x7dfd2c) != 0 || dplay_in_session() ||
        !patch_on(P_UNBLOCK_WORKERS) || !is_unblockable_worker(stype))
        return;

    uint32_t map_size = RD(world + 0x2d2d0);
    if (c0 >= map_size || c1 >= map_size)
        return;

    uint32_t tb = tile_base(world, c0, c1);
    /* Only unblock when there is no static obstacle and the tile belongs to this player */
    if ((RB(tb + 0x6744eu) & 1u) != 0)
        return;
    if (RB(tb + 0x6744cu) != (uint8_t)owner)
        return;

    uint16_t blocking_sid = RW(tb + 0x67444u);
    uint32_t max_s = RD(world + 0x12a5e5c);
    if (!blocking_sid || blocking_sid > max_s || blocking_sid >= MAX_SETTLERS)
        return;

    uint32_t sp = settler_ptr(world, blocking_sid);
    if (RB(sp + 0) != (uint8_t)owner || RB(sp + 1) != STYPE_CARRIER || RW(sp + 0x0e) != 1u)
        return;

    /* Politely walk the idle carrier 2..5 tiles away so the worker can use this tile */
    uint32_t s_eax = EAX;
    nudge_idle_carrier(world, blocking_sid, c0, c1, 10u, 110u, c0, c1);
    EAX = s_eax;
}

/* 2. Construction Site Digger / Builder Limits & Priority:
 * Hook f_004dacd0(building_id, settler_type) — World::AssignIdleSettlerToBuilding. */
MOD_REPLACE(004dacd0)
{
    uint32_t world = ECX;
    uint32_t bid = ARG(0);
    uint32_t stype = ARG(1);

    if (world && bid >= 1 && bid < MAX_BUILDINGS && RD(0x7dfd2c) == 0 && !dplay_in_session() &&
        patch_on(P_CONSTRUCTION_QOL) &&
        (stype == STYPE_DIGGER || stype == STYPE_BUILDER)) {
        if (world != active_world)
            reset_world_state(world);
        sync_building_slot(world, bid);

        uint32_t bp = bldg_ptr(world, bid);
        uint8_t status = RB(bp + 0x25);
        uint32_t local_player = RD(world + 0x2d2d4);
        /* Apply player caps/priorities only to the local human player's construction sites */
        if (status != 0 && RB(bp + 4) == (uint8_t)local_player) {
            uint8_t cur_cnt = (stype == STYPE_DIGGER) ? RB(bp + 0x1f) : RB(bp + 0x20);
            int cap = b_worker_cap[bid];
            if (cap == 0) {
                cap = (stype == STYPE_DIGGER)
                    ? settings_get(SET_MAX_DIGGERS, 0)
                    : settings_get(SET_MAX_BUILDERS, 0);
            }
            if (cap > 0 && cur_cnt >= (uint8_t)cap) {
                MOD_RETURN(8, 0);
                return;
            }

            /* If this site is NOT prioritized, check if a prioritized site in the same
             * EcoSector still needs a digger/builder; if so, defer non-priority sites. */
            if (!b_priority[bid]) {
                uint32_t entry_c0 = RW(bp + 0x0e);
                uint32_t entry_c1 = RW(bp + 0x10);
                uint32_t map_size = RD(world + 0x2d2d0);
                if (entry_c0 < map_size && entry_c1 < map_size) {
                    uint16_t my_eco = tile_eco_sector(world, entry_c0, entry_c1);
                    uint32_t max_b = RD(world + 0x1499e60u);
                    if (max_b >= MAX_BUILDINGS) max_b = MAX_BUILDINGS - 1;
                    for (uint32_t other = 1; other <= max_b; other++) {
                        if (!b_priority[other] || other == bid)
                            continue;
                        sync_building_slot(world, other);
                        if (!b_priority[other])
                            continue;
                        uint32_t obp = bldg_ptr(world, other);
                        uint8_t ost = RB(obp + 0x25);
                        if (RB(obp + 4) != (uint8_t)local_player)
                            continue;
                        if ((stype == STYPE_DIGGER && ost != 1u) ||
                            (stype == STYPE_BUILDER && ost != 2u))
                            continue;
                        uint32_t oc0 = RW(obp + 0x0e);
                        uint32_t oc1 = RW(obp + 0x10);
                        if (oc0 >= map_size || oc1 >= map_size)
                            continue;
                        if (tile_eco_sector(world, oc0, oc1) != my_eco)
                            continue;
                        uint8_t ocur = (stype == STYPE_DIGGER) ? RB(obp + 0x1f) : RB(obp + 0x20);
                        int ocap = b_worker_cap[other];
                        if (ocap == 0) {
                            ocap = (stype == STYPE_DIGGER)
                                ? settings_get(SET_MAX_DIGGERS, 0)
                                : settings_get(SET_MAX_BUILDERS, 0);
                        }
                        if (ocap == 0) ocap = 8;
                        if (ocur < (uint8_t)ocap) {
                            /* Yield this idle worker to the prioritized construction site! */
                            MOD_RETURN(8, 0);
                            return;
                        }
                    }
                }
            }
        }
    }
    MOD_ORIGINAL(004dacd0);
}

/* 3. Mine Food Delivery Priority & Construction Site Material Priority:
 * Hook f_004ddf30(building_id, good_type, priority) — World::RequestGoodForBuilding.
 * Higher priority value wins (vanilla range ~0..64000). */
MOD_REPLACE(004ddf30)
{
    uint32_t world = ECX;
    uint32_t bid = ARG(0);
    uint32_t prio = ARG(2);

    if (world && bid >= 1 && bid < MAX_BUILDINGS && RD(0x7dfd2c) == 0 && !dplay_in_session()) {
        if (world != active_world)
            reset_world_state(world);
        sync_building_slot(world, bid);

        uint32_t bp = bldg_ptr(world, bid);
        uint32_t local_player = RD(world + 0x2d2d4);
        if (RB(bp + 4) == (uint8_t)local_player) {
            uint8_t bt = RB(bp + 0x0a);
            uint8_t status = RB(bp + 0x25);
            uint32_t new_prio = prio;

            /* Prioritized construction site: boost wood/stone delivery to maximum */
            if (status != 0 && patch_on(P_CONSTRUCTION_QOL) && b_priority[bid]) {
                new_prio = 0xfa00u;
            }
            /* Mines: boost user-prioritized mines to maximum, and give starving mines a strong lift */
            else if (status == 0 && patch_on(P_MINE_PRIORITY) && is_mine_type(bt)) {
                if (b_priority[bid]) {
                    new_prio = 0xfa00u;
                } else if (prio >= 16000u && prio < 48000u) {
                    new_prio = prio + 16000u;
                }
            }

            if (new_prio != prio)
                WD(ESP + 12, new_prio);
        }
    }
    MOD_ORIGINAL(004ddf30);
}

/* 4. Markets & Landing Places: Production Buildings Only:
 * Hook f_004de0a0(eco_sector, building_id, good_type) — World::DispatchSupplyToTradeBuilding.
 * Temporarily hides pile_role == 0xfe (storage/market/landing place) piles while dispatching
 * goods to a Market (0x22) or Landing Place (0x21), so they pull only from production/ground piles. */
MOD_REPLACE(004de0a0)
{
    uint32_t world = ECX;
    uint32_t eco = ARG(0);
    uint32_t bid = ARG(1);
    uint32_t good = ARG(2);

    if (!world || !bid || bid >= MAX_BUILDINGS || RD(0x7dfd2c) != 0 || dplay_in_session() ||
        !patch_on(P_MARKET_PROD_ONLY)) {
        MOD_ORIGINAL(004de0a0);
        return;
    }
    if (world != active_world)
        reset_world_state(world);
    sync_building_slot(world, bid);

    uint32_t bp = bldg_ptr(world, bid);
    uint8_t bt = RB(bp + 0x0a);
    uint32_t local_player = RD(world + 0x2d2d4);
    if (!is_trade_type(bt) || RB(bp + 4) != (uint8_t)local_player || b_market_all_src[bid]) {
        MOD_ORIGINAL(004de0a0);
        return;
    }

    /* Walk the EcoSector's supply pile list and temporarily mask storage/trade piles (role 0xfe) */
    uint32_t eco_idx = (eco * 23u * 16u) + good;
    uint16_t pid = RW(world + eco_idx * 2u + 0xe145f2u);
    uint16_t saved_pid[128];
    uint8_t saved_res[128];
    int nsaved = 0;
    int guard = 0;
    while (pid && guard++ < 512) {
        uint32_t pp = world + (uint32_t)pid * 14u;
        uint8_t role = RB(pp + 0x1238860u);
        if (role == 0xfeu && nsaved < 128) {
            uint8_t cnt = RB(pp + 0x123885du);
            uint8_t res = RB(pp + 0x123885eu);
            if (cnt != res) {
                saved_pid[nsaved] = pid;
                saved_res[nsaved] = res;
                nsaved++;
                WB(pp + 0x123885eu, cnt); /* temporarily appears fully reserved -> skipped */
            }
        }
        pid = RW(pp + 0x1238868u);
    }

    MOD_ORIGINAL(004de0a0);

    /* Restore exact reserved counts immediately */
    for (int i = 0; i < nsaved; i++) {
        uint32_t pp = world + (uint32_t)saved_pid[i] * 14u;
        WB(pp + 0x123885eu, saved_res[i]);
    }
}

/* Helper: check if any valid resource tile exists near (center_c0, center_c1) */
static bool find_nearest_resource(uint32_t world, uint32_t center_c0, uint32_t center_c1,
                                  uint8_t btype, uint8_t owner, uint16_t eco, uint32_t max_spiral,
                                  uint32_t *out_c0, uint32_t *out_c1)
{
    uint32_t map_size = RD(world + 0x2d2d0);
    for (uint32_t i = 0; i < max_spiral && i < 10000u; i++) {
        int32_t tc0 = (int32_t)center_c0 + (int32_t)RD(world + 0x110a588u + i * 8u);
        int32_t tc1 = (int32_t)center_c1 + (int32_t)RD(world + 0x110a58cu + i * 8u);
        if (tc0 < 2 || tc1 < 2 || (uint32_t)tc0 >= map_size - 2 || (uint32_t)tc1 >= map_size - 2)
            continue;
        uint32_t tb = tile_base(world, (uint32_t)tc0, (uint32_t)tc1);

        if (btype == BTYPE_WOODCUTTER) {
            uint8_t obj = RB(tb + 0x6744bu);
            if (obj >= 0x44u && obj <= 0x52u && RW(tb + 0x67458u) == eco) {
                *out_c0 = (uint32_t)tc0;
                *out_c1 = (uint32_t)tc1;
                return true;
            }
        } else if (btype == BTYPE_FORESTER) {
            uint8_t terrain = RB(tb + 0x6744au) & 0xf0u;
            uint8_t obj = RB(tb + 0x6744bu);
            uint8_t flags = RB(tb + 0x6744eu);
            if (terrain == 0x10u && obj == 0 && (flags & 0x21u) == 0 &&
                RB(tb + 0x6744cu) == owner && RW(tb + 0x67458u) == eco) {
                *out_c0 = (uint32_t)tc0;
                *out_c1 = (uint32_t)tc1;
                return true;
            }
        } else if (btype == BTYPE_WATERWORKS) {
            if ((RB(tb + 0x6744au) & 0xf0u) == 0x60u) {
                *out_c0 = (uint32_t)tc0;
                *out_c1 = (uint32_t)tc1;
                return true;
            }
        }
    }
    return false;
}

/* 5. Periodic Smart Work Centers (Woodcutter, Forester, Waterworks) & House Gathering Point:
 * Runs gently once every 32 game ticks (~2 seconds) inside World::UpdateBuildings (f_004e05e0). */
static void run_periodic_modernizations(uint32_t world)
{
    uint32_t tick = RD(0x7dfd48);
    if (world != active_world)
        reset_world_state(world);
    if (tick == 0 || (tick - last_periodic_tick) < 32u)
        return;
    last_periodic_tick = tick;

    uint32_t map_size = RD(world + 0x2d2d0);
    uint32_t local_player = RD(world + 0x2d2d4);
    uint32_t max_b = RD(world + 0x1499e60u);
    if (map_size < 64 || map_size > 1024 || max_b == 0)
        return;
    if (max_b >= MAX_BUILDINGS)
        max_b = MAX_BUILDINGS - 1;

    /* 5A. Smart Work Centers for Woodcutters, Foresters, and Waterworks */
    if (patch_on(P_SMART_WORK_AREA)) {
        for (uint32_t bid = 1; bid <= max_b; bid++) {
            uint32_t bp = bldg_ptr(world, bid);
            if (RB(bp + 4) != (uint8_t)local_player)
                continue;
            if (RB(bp + 0x25) != 0)
                continue; /* still under construction */
            uint8_t bt = RB(bp + 0x0a);
            if (bt != BTYPE_WOODCUTTER && bt != BTYPE_FORESTER && bt != BTYPE_WATERWORKS)
                continue;

            uint32_t ec0 = RW(bp + 0x0e);
            uint32_t ec1 = RW(bp + 0x10);
            if (ec0 >= map_size || ec1 >= map_size)
                continue;
            uint16_t eco = tile_eco_sector(world, ec0, ec1);
            uint32_t wc0 = RW(bp + 0x34);
            uint32_t wc1 = RW(bp + 0x36);

            /* Initialize unset work center to building entrance */
            if (wc0 == 0 && wc1 == 0) {
                wc0 = ec0;
                wc1 = ec1;
                WW(bp + 0x34, (uint16_t)wc0);
                WW(bp + 0x36, (uint16_t)wc1);
            }

            /* Only auto-adjust if the current work area (radius ~9 tiles -> spiral 260) has NO valid targets */
            uint32_t dummy0 = 0, dummy1 = 0;
            uint32_t local_radius = (bt == BTYPE_WATERWORKS) ? 120u : 260u;
            if (wc0 < map_size && wc1 < map_size &&
                find_nearest_resource(world, wc0, wc1, bt, (uint8_t)local_player, eco, local_radius, &dummy0, &dummy1))
                continue;

            /* Search closest-first around building entrance (up to radius ~18 tiles -> spiral 1000) */
            uint32_t nc0 = 0, nc1 = 0;
            if (find_nearest_resource(world, ec0, ec1, bt, (uint8_t)local_player, eco, 1000u, &nc0, &nc1)) {
                WW(bp + 0x34, (uint16_t)nc0);
                WW(bp + 0x36, (uint16_t)nc1);
            }
        }
    }

    /* 5B. House Idle-Settler Gathering Point: gently herd faraway idle carriers toward marked houses */
    if (patch_on(P_HOUSE_GATHER)) {
        uint32_t max_s = RD(world + 0x12a5e5c);
        if (max_s >= MAX_SETTLERS)
            max_s = MAX_SETTLERS - 1;

        for (uint32_t bid = 1; bid <= max_b; bid++) {
            if (!b_house_gather[bid])
                continue;
            sync_building_slot(world, bid);
            if (!b_house_gather[bid])
                continue;
            uint32_t bp = bldg_ptr(world, bid);
            uint8_t bt = RB(bp + 0x0a);
            if (!is_house_type(bt) || RB(bp + 4) != (uint8_t)local_player || RB(bp + 0x25) != 0) {
                b_house_gather[bid] = 0;
                continue;
            }
            uint32_t hc0 = RW(bp + 0x0e);
            uint32_t hc1 = RW(bp + 0x10);
            if (hc0 >= map_size || hc1 >= map_size)
                continue;
            uint16_t house_eco = tile_eco_sector(world, hc0, hc1);

            /* Walk up to 4 far-away idle carriers per cycle toward an open tile near the house */
            int moved = 0;
            for (uint32_t sid = 1; sid <= max_s && moved < 4; sid++) {
                uint32_t sp = settler_ptr(world, sid);
                if (RB(sp + 0) != (uint8_t)local_player || RB(sp + 1) != STYPE_CARRIER)
                    continue;
                if (RW(sp + 0x0e) != 1u)
                    continue;
                uint32_t sc0 = RW(sp + 4);
                uint32_t sc1 = RW(sp + 6);
                if (sc0 >= map_size || sc1 >= map_size)
                    continue;
                if (tile_eco_sector(world, sc0, sc1) != house_eco)
                    continue;
                int32_t dc0 = (int32_t)sc0 - (int32_t)hc0;
                int32_t dc1 = (int32_t)sc1 - (int32_t)hc1;
                int32_t dist2 = dc0 * dc0 + dc1 * dc1;
                if (dist2 <= 100) /* already within ~10 tiles of house */
                    continue;
                if (nudge_idle_carrier(world, sid, hc0, hc1, 14u, 220u, hc0, hc1))
                    moved++;
            }
        }
    }
}

/* Process player-triggered building QoL hotkeys safely on the guest simulation thread */
static void handle_building_hotkeys(uint32_t world)
{
    if (!req_toggle_priority && !req_toggle_gather && req_set_cap < 0)
        return;

    bool do_prio = req_toggle_priority;
    bool do_gather = req_toggle_gather;
    int do_cap = req_set_cap;
    req_toggle_priority = false;
    req_toggle_gather = false;
    req_set_cap = -1;

    uint32_t bid = RD(0x7dfd6c);
    uint32_t max_b = RD(world + 0x1499e60u);
    if (!bid || bid > max_b || bid >= MAX_BUILDINGS) {
        if (do_prio || do_gather || do_cap >= 0)
            video_toast("Select a building first");
        return;
    }

    sync_building_slot(world, bid);
    uint32_t bp = bldg_ptr(world, bid);
    uint32_t local_player = RD(world + 0x2d2d4);
    if (RB(bp + 4) != (uint8_t)local_player)
        return;

    uint8_t bt = RB(bp + 0x0a);
    uint8_t status = RB(bp + 0x25);

    if (do_prio) {
        if (status != 0 && patch_on(P_CONSTRUCTION_QOL)) {
            b_priority[bid] = !b_priority[bid];
            video_toast("Construction Priority: %s", b_priority[bid] ? "HIGH" : "Normal");
        } else if (status == 0 && is_mine_type(bt) && patch_on(P_MINE_PRIORITY)) {
            b_priority[bid] = !b_priority[bid];
            video_toast("Mine Food Priority: %s", b_priority[bid] ? "HIGH" : "Normal");
        } else if (status == 0 && is_trade_type(bt) && patch_on(P_MARKET_PROD_ONLY)) {
            b_market_all_src[bid] = !b_market_all_src[bid];
            video_toast("%s Source: %s",
                        bt == BTYPE_MARKET ? "Market" : "Landing Place",
                        b_market_all_src[bid] ? "All (incl. Storage)" : "Production Only");
        } else {
            video_toast("Priority applies to Sites, Mines & Markets");
        }
    }

    if (do_gather) {
        if (patch_on(P_HOUSE_GATHER) && status == 0 && is_house_type(bt)) {
            uint32_t hc0 = RW(bp + 0x0e);
            uint32_t hc1 = RW(bp + 0x10);
            uint32_t map_size = RD(world + 0x2d2d0);
            uint16_t eco = (hc0 < map_size && hc1 < map_size) ? tile_eco_sector(world, hc0, hc1) : 0;
            bool next = !b_house_gather[bid];
            /* Only one active gathering house per EcoSector */
            if (next) {
                for (uint32_t i = 1; i <= max_b && i < MAX_BUILDINGS; i++) {
                    if (!b_house_gather[i]) continue;
                    uint32_t obp = bldg_ptr(world, i);
                    uint32_t oc0 = RW(obp + 0x0e), oc1 = RW(obp + 0x10);
                    if (oc0 < map_size && oc1 < map_size && tile_eco_sector(world, oc0, oc1) == eco)
                        b_house_gather[i] = 0;
                }
            }
            b_house_gather[bid] = next ? 1 : 0;
            video_toast("House Gathering Point: %s", next ? "SET" : "Cleared");
        } else {
            video_toast("Select a completed House to set Gathering Point");
        }
    }

    if (do_cap >= 0) {
        if (patch_on(P_CONSTRUCTION_QOL) && status != 0) {
            b_worker_cap[bid] = (uint8_t)do_cap;
            if (do_cap == 0)
                video_toast("Site Digger/Builder Limit: Default");
            else
                video_toast("Site Limit: max %d diggers/builders", do_cap);
        } else {
            video_toast("Select a construction site to limit diggers/builders");
        }
    }
}

/* Hook World::UpdateBuildings (f_004e05e0) to drive periodic work-area & gathering logic */
MOD_REPLACE(004e05e0)
{
    uint32_t world = ECX;
    if (world && RD(0x7dfd2c) == 0 && !dplay_in_session()) {
        handle_building_hotkeys(world);
        run_periodic_modernizations(world);
    }
    MOD_ORIGINAL(004e05e0);
}

bool s3_modern_handle_key(int scancode, uint16_t mod, bool down)
{
    if (!down || RD(0x7dfd2c) != 0 || dplay_in_session())
        return false;
    bool cmd = (mod & SDL_KMOD_GUI) != 0;
    bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
    bool alt = (mod & SDL_KMOD_ALT) != 0;
    bool shift = (mod & SDL_KMOD_SHIFT) != 0;

    if (cmd || ctrl || alt)
        return false;

    /* P: Toggle priority on selected Construction Site, Mine, or Market/Landing Place source mode */
    if (!shift && scancode == SDL_SCANCODE_P) {
        if (RD(0x7dfd6c) != 0) {
            req_toggle_priority = true;
            return true;
        }
        return false;
    }

    /* G: Toggle selected House as idle-settler gathering point */
    if (!shift && scancode == SDL_SCANCODE_G) {
        if (RD(0x7dfd6c) != 0) {
            req_toggle_gather = true;
            return true;
        }
        return false;
    }

    /* Shift+1..8 (and Shift+0 to reset): Set per-site digger/builder limit on selected construction site */
    if (shift && patch_on(P_CONSTRUCTION_QOL) && RD(0x7dfd6c) != 0) {
        if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_8) {
            req_set_cap = 1 + (scancode - SDL_SCANCODE_1);
            return true;
        }
        if (scancode == SDL_SCANCODE_0) {
            req_set_cap = 0;
            return true;
        }
    }

    return false;
}

MOD("s3_modern", NULL)
