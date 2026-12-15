/* The DEBUG tab's game cheats (port/ui/port_bottom_ui.c): instant kill, the door warp and its
 * saved point, map reveal, god mode and forced effects, equipment and ammo. Game logic, no
 * console in it: built by the 3DS and the PC/Vita builds (moved here from the 3DS's
 * port_ppu_mzm.c so the Vita's DEBUG tab has them). */
#include "types.h"
#include "gba.h"
#include "port_gba_mem.h"
#include "port_paths.h"
#include "port_debug_log.h"
#include "structs/samus.h"
#include "constants/samus.h"
#include "samus.h"
#include "structs/bg_clip.h"
#include "structs/clipdata.h"
#include "structs/scroll.h"
#include "structs/sprite.h"
#include "constants/clipdata.h"
#include "constants/block.h"
#include "constants/game_state.h"
#include "structs/game_state.h"
#include "structs/connection.h"
#include "structs/minimap.h"
#include "structs/room.h"
#include "constants/room.h"
#include "constants/minimap.h"
#include "minimap.h"
#include "macros.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/**
 * Debug instant-kill, for iterating on issue #17 (death animation) without
 * having to actually get hit down to 0 energy in real gameplay every time.
 * Mirrors exactly what lethal damage does in src/sprite_util.c's
 * SpriteUtilTakeDamageFromSprite (the `else` branch: zero energy, then
 * request the hurt pose) rather than poking gSamusData.pose directly --
 * SamusSetPose(SPOSE_HURT_REQUEST) is the real entry point that backs up
 * Samus's data into gSamusDataCopy and calls SamusChangeToHurtPose, which
 * itself checks gEquipment.currentEnergy and only then transitions to
 * SPOSE_DYING (src/samus.c). Zeroing energy first reproduces that exact
 * path instead of a synthetic one. Triggered from the debug tools menu
 * (port/ui/port_bottom_ui.c, which can't call SamusSetPose directly for the
 * same <3ds.h>/structs-samus.h conflict reason PortPpuMzm_GetSamusRecordState
 * exists). No-op if Samus is already in a hurt/dying/getting-knocked-back
 * pose so pressing it again doesn't
 * re-trigger mid-animation.
 */
void PortPpuMzm_DebugKillSamus(void) {
    switch (gSamusData.pose) {
        case SPOSE_GETTING_HURT:
        case SPOSE_GETTING_HURT_IN_MORPH_BALL:
        case SPOSE_GETTING_KNOCKED_BACK:
        case SPOSE_GETTING_KNOCKED_BACK_IN_MORPH_BALL:
        case SPOSE_DYING:
            return;
        default:
            break;
    }
    gEquipment.currentEnergy = 0;
    SamusSetPose(SPOSE_HURT_REQUEST);
}

/**
 * Compact Samus state for the scene recorder (platform_gpu_3ds.c):
 * that file can't include structs/samus.h directly (its u32 typedef conflicts
 * with <3ds.h>'s, see PortPpuMzm_DumpSamusState's comment above), so it gets
 * the handful of fields worth recording per sample through here instead.
 * `out` must have space for PORT_PPU_MZM_RECORD_STATE_WORDS u32s.
 */
#define PORT_PPU_MZM_RECORD_STATE_WORDS 6
void PortPpuMzm_GetSamusRecordState(uint32_t* out) {
    out[0] = (uint32_t)gSamusData.pose;
    out[1] = (uint32_t)gSamusData.currentAnimationFrame;
    out[2] = (uint32_t)gSamusData.walljumpTimer;
    out[3] = (uint32_t)gEquipment.suitType;
    out[4] = (uint32_t)gEquipment.suitMiscActivation;
    out[5] = (uint32_t)gSamusPhysics.unk_22;
}

/* ---------------------------------------------------------------------
 * Debug warp ("teletransporte")
 *
 * Lives here rather than in port/ui/port_bottom_ui.c (which owns the menu that
 * triggers it) for the same reason PortPpuMzm_DebugKillSamus does: that
 * file includes <3ds.h>, whose u32 typedef conflicts with the GBA port's
 * own, so it can't touch gSamusData/gCurrentArea/the door tables directly.
 *
 * Warps are addressed by (area, DOOR id) rather than by (area, room) plus
 * raw coordinates. src/room.c's RoomReset derives EVERYTHING from
 * gLastDoorUsed: gCurrentRoom = pDoor->sourceRoom, and Samus's position
 * from the door's xStart/yEnd/xExit/yExit -- exactly what a normal door
 * transition does. Setting a room number and a guessed x/y instead (what
 * the PORT_LINUX_DIAG_WARP_TO_DEOREM block in src/agbmain.c does, where the
 * coordinates were hand-tuned for one specific room) would drop Samus
 * wherever those coordinates happen to land in the new room's geometry --
 * fine for one known room, useless as a general "jump anywhere" tool.
 * RoomReset recomputes gCurrentRoom from the door regardless, so the room
 * number here is only ever advisory/for display.
 *
 * The point is persisted to sdmc:/3ds/mzm-warp-point.txt so it survives a
 * reflash: the whole reason this exists is iterating on a rendering bug
 * that only shows up in one specific room, where re-walking there after
 * every new CIA install is the actual cost.
 * ------------------------------------------------------------------- */
#define PORT_WARP_POINT_PATH PORT_STATES_DIR "/mzm-warp-point.txt"

/* Populated by RoomInitDoors (src/room.c). Same extern src/menus/boot_debug.c
 * uses for the original game's own room/door debug menu. */
extern const struct Door* sAreaDoorsPointers[AREA_ENTRY_COUNT];

/* Safety cap for the door-table walk below. The table is terminated by a
 * DOOR_TYPE_NONE entry rather than by a count, so an unexpected table must not
 * turn into an unbounded scan. It has to clear the biggest real one: Chozodia
 * has 246 doors (sChozodiaDoors), and a cap of 128 left the rooms whose doors sit
 * past it (the ones around Chozodia's map tile 2,13) with no warp target. */
#define PORT_WARP_MAX_DOORS 512

static bool sWarpPointValid;
static bool sWarpPending;
static u8 sWarpArea;
static u8 sWarpDoor;
static bool sWarpLoadTried;

/* Selection shown in the menu's manual AREA/DOOR spinner. Starts on
 * Crateria rather than area 0 purely because that's where the room this
 * tool was first needed for lives. */
static u8 sWarpSelArea = AREA_CRATERIA;
static u8 sWarpSelDoor = 0;

int PortPpuMzm_DebugGetDoorCount(int area) {
    if (area < 0 || area >= AREA_ENTRY_COUNT) return 0;
    const struct Door* doors = sAreaDoorsPointers[area];
    if (doors == NULL) return 0;
    int n = 0;
    while (n < PORT_WARP_MAX_DOORS && doors[n].type != DOOR_TYPE_NONE) ++n;
    return n;
}

/* Room a given door leads into, or -1 if the door id is out of range. Lets
 * the menu show "PUERTA 12 -> SALA 8", so a room can be found by stepping
 * doors without knowing door ids up front. */
int PortPpuMzm_DebugGetDoorRoom(int area, int door) {
    if (door < 0 || door >= PortPpuMzm_DebugGetDoorCount(area)) return -1;
    return (int)sAreaDoorsPointers[area][door].sourceRoom;
}

static void PortPpuMzm_WarpPointLoad(void) {
    sWarpLoadTried = true;
    FILE* f = fopen(PORT_WARP_POINT_PATH, "r");
    if (!f) return;
    unsigned a = 0, d = 0;
    if (fscanf(f, "%u %u", &a, &d) == 2 && a < AREA_ENTRY_COUNT) {
        sWarpArea = (u8)a;
        sWarpDoor = (u8)d;
        sWarpPointValid = true;
        sWarpSelArea = sWarpArea;
        sWarpSelDoor = sWarpDoor;
    }
    fclose(f);
}

/* Records the door Samus last came through as the warp target, i.e.
 * "bring me back to this room". */
void PortPpuMzm_DebugSaveWarpPoint(void) {
    sWarpArea = (u8)gCurrentArea;
    sWarpDoor = gLastDoorUsed;
    sWarpPointValid = true;
    sWarpLoadTried = true;
    sWarpSelArea = sWarpArea;
    sWarpSelDoor = sWarpDoor;

    FILE* f = fopen(PORT_WARP_POINT_PATH, "w");
    if (f) {
        fprintf(f, "%u %u\n", sWarpArea, sWarpDoor);
        fclose(f);
    }
    char msg[96];
    snprintf(msg, sizeof(msg), "WARP POINT SAVED: area=%u door=%u room=%u",
             sWarpArea, sWarpDoor, gCurrentRoom);
    Port_DebugLog(msg);
}

bool PortPpuMzm_DebugHasWarpPoint(void) {
    if (!sWarpPointValid && !sWarpLoadTried) PortPpuMzm_WarpPointLoad();
    return sWarpPointValid;
}

void PortPpuMzm_DebugGetWarpPointInfo(char* out, int outSize) {
    if (!out || outSize <= 0) return;
    if (!PortPpuMzm_DebugHasWarpPoint()) {
        snprintf(out, (size_t)outSize, "SIN PUNTO GUARDADO");
        return;
    }
    int room = PortPpuMzm_DebugGetDoorRoom(sWarpArea, sWarpDoor);
    snprintf(out, (size_t)outSize, "AREA %u PUERTA %u -> SALA %d", sWarpArea, sWarpDoor, room);
}

/* Manual (area, door) spinner state, driven by the menu's arrows. */
void PortPpuMzm_DebugGetWarpSelection(int* outArea, int* outDoor, int* outRoom) {
    if (!sWarpLoadTried) PortPpuMzm_WarpPointLoad();
    if (outArea) *outArea = sWarpSelArea;
    if (outDoor) *outDoor = sWarpSelDoor;
    if (outRoom) *outRoom = PortPpuMzm_DebugGetDoorRoom(sWarpSelArea, sWarpSelDoor);
}

void PortPpuMzm_DebugStepWarpArea(int delta) {
    int a = (int)sWarpSelArea + delta;
    if (a < 0) a = AREA_ENTRY_COUNT - 1;
    if (a >= AREA_ENTRY_COUNT) a = 0;
    sWarpSelArea = (u8)a;
    /* A door id valid in the previous area usually isn't in the new one. */
    if (sWarpSelDoor >= PortPpuMzm_DebugGetDoorCount(sWarpSelArea)) sWarpSelDoor = 0;
}

void PortPpuMzm_DebugStepWarpDoor(int delta) {
    int count = PortPpuMzm_DebugGetDoorCount(sWarpSelArea);
    if (count <= 0) { sWarpSelDoor = 0; return; }
    int d = (int)sWarpSelDoor + delta;
    if (d < 0) d = count - 1;
    if (d >= count) d = 0;
    sWarpSelDoor = (u8)d;
}

/* Requests a warp; the jump itself happens between frames (Port_SaveState_ServicePending, called from src/agbmain.c's loop). */
static bool PortPpuMzm_RequestWarpTo(u8 area, u8 door) {
    if (PortPpuMzm_DebugGetDoorRoom(area, door) < 0) return false;
    sWarpArea = area;
    sWarpDoor = door;
    sWarpPending = true;
    return true;
}

bool PortPpuMzm_DebugRequestWarp(void) {
    if (!PortPpuMzm_DebugHasWarpPoint()) return false;
    return PortPpuMzm_RequestWarpTo(sWarpArea, sWarpDoor);
}

bool PortPpuMzm_DebugRequestWarpToSelection(void) {
    return PortPpuMzm_RequestWarpTo(sWarpSelArea, sWarpSelDoor);
}

/* Called once per main-loop iteration (from Port_SaveState_ServicePending). Only fires while
 * really in gameplay (GM_INGAME / SUB_GAME_MODE_PLAYING): applying it during
 * a menu, a cutscene or a door transition would fight whatever state machine
 * owns gSubGameMode1 at that moment. The request stays pending until
 * gameplay is reached, so triggering it from the pause screen warps as soon
 * as the game resumes instead of being dropped. */
static void PortPpuMzm_MapWarpQueryService(void);

void PortPpuMzm_DebugApplyPendingWarp(void) {
    PortPpuMzm_MapWarpQueryService();
    if (!sWarpPending) return;
    if (gMainGameMode != GM_INGAME || gSubGameMode1 != SUB_GAME_MODE_PLAYING) return;

    gCurrentArea = (Area)sWarpArea;
    gLastDoorUsed = sWarpDoor;
    /* Advisory only -- RoomReset overwrites this from the door -- but it
     * keeps anything reading gCurrentRoom before then consistent. */
    gCurrentRoom = sAreaDoorsPointers[sWarpArea][sWarpDoor].sourceRoom;
    gSubGameMode1 = 0; /* re-enter InitAndLoadGenerics -> real RoomLoad */
    sWarpPending = false;

    char msg[96];
    snprintf(msg, sizeof(msg), "WARP APPLIED: area=%u door=%u room=%u",
             sWarpArea, sWarpDoor, gCurrentRoom);
    Port_DebugLog(msg);
}


/* ---------------------------------------------------------------------
 * Debug: warp to a minimap tile, reveal every map, edit equipment.
 *
 * Same placement rationale as the warp block above: everything here needs
 * the GBA-side structs that port/ui/port_bottom_ui.c (which owns the menus)
 * cannot include alongside <3ds.h>.
 * ------------------------------------------------------------------- */

/* Room table, populated by RoomInitRoomEntries (src/room.c). Needed to turn
 * a door into the minimap tile it sits on. */
extern const struct RoomEntryRom* sAreaRoomEntryPointers[AREA_ENTRY_COUNT];

/* Minimap tile a door occupies. Same arithmetic as
 * BootDebugUpdateMapScreenPosition (src/menus/boot_debug.c), which is the
 * game's own "where on the area map is this door" code: the room's map
 * origin plus the door's offset within the room, in screens. The constant
 * 2-block bias is that function's `xOffset`/`yOffset` default -- doors sit
 * two blocks inside the screen edge. */
static bool PortPpuMzm_DoorMapTile(int area, int door, int* outX, int* outY) {
    if (PortPpuMzm_DebugGetDoorRoom(area, door) < 0) return false;
    const struct Door* pDoor = &sAreaDoorsPointers[area][door];
    const struct RoomEntryRom* pRoom = &sAreaRoomEntryPointers[area][pDoor->sourceRoom];
    *outX = (int)pRoom->mapX + ((int)pDoor->xStart - 2) / SCREEN_SIZE_X_BLOCKS;
    *outY = (int)pRoom->mapY + ((int)pDoor->yStart - 2) / SCREEN_SIZE_Y_BLOCKS;
    return true;
}

/* The map rectangle a room covers, in map tiles: its map origin plus its size in screens. The
 * clipdata is whole screens of blocks plus a 4 block border (15 x 10 blocks a screen), so a
 * 34 x 44 one is 2 x 4 screens. False for a room the ROM does not describe. */
static bool PortPpuMzm_RoomMapRect(int area, int room, int* x0, int* y0, int* x1, int* y1) {
    const struct RoomEntryRom* pRoom = &sAreaRoomEntryPointers[area][room];
    const u8* clip = GBA_RESOLVE(pRoom->pClipData);
    if (clip == NULL) return false;
    const int widthBlocks = clip[0], heightBlocks = clip[1];
    if (widthBlocks == 0 || heightBlocks == 0) return false;
    *x0 = pRoom->mapX;
    *y0 = pRoom->mapY;
    int screensX = (widthBlocks - 4 + SCREEN_SIZE_X_BLOCKS - 1) / SCREEN_SIZE_X_BLOCKS;
    int screensY = (heightBlocks - 4 + SCREEN_SIZE_Y_BLOCKS - 1) / SCREEN_SIZE_Y_BLOCKS;
    if (screensX < 1) screensX = 1;
    if (screensY < 1) screensY = 1;
    *x1 = *x0 + screensX;
    *y1 = *y0 + screensY;
    return true;
}

/* The door to warp to for a tap on map tile (tileX, tileY): the nearest door of the room that
 * covers that tile. The nearest door of ANY room, which this used to pick, sends a tap in a
 * tall or wide room to a neighbour whose door happens to sit closer (a tap in the room above
 * landed in the room below). Falls back to the nearest door within maxDist when no described
 * room covers the tile. */
int PortPpuMzm_DebugFindDoorNearMapTile(int area, int tileX, int tileY, int maxDist) {
    int best = -1, bestDist = 0x7FFFFFFF;
    int count = PortPpuMzm_DebugGetDoorCount(area);
    for (int d = 0; d < count; ++d) {
        int x0, y0, x1, y1, dx, dy;
        if (!PortPpuMzm_DoorMapTile(area, d, &dx, &dy)) continue;
        const int room = PortPpuMzm_DebugGetDoorRoom(area, d);
        if (!PortPpuMzm_RoomMapRect(area, room, &x0, &y0, &x1, &y1)) continue;
        if (tileX < x0 || tileX >= x1 || tileY < y0 || tileY >= y1) continue;
        const int ddx = dx - tileX, ddy = dy - tileY;
        const int dist = ddx * ddx + ddy * ddy;
        if (dist < bestDist) {
            bestDist = dist;
            best = d;
        }
    }
    if (best >= 0) return best;

    bestDist = maxDist * maxDist + 1;
    for (int d = 0; d < count; ++d) {
        int dx, dy;
        if (!PortPpuMzm_DoorMapTile(area, d, &dx, &dy)) continue;
        const int ddx = dx - tileX, ddy = dy - tileY;
        const int dist = ddx * ddx + ddy * ddy;
        if (dist < bestDist) {
            bestDist = dist;
            best = d;
        }
    }
    return best;
}

/* The last map tap's lookup, for checking it from the PC: `mzm-link.py peek gMapWarpDiag 22`
 * (int16 each: area, tile x, tile y, door, room, x0, y0, x1, y1, door tile x, door tile y). */
int16_t gMapWarpDiag[16];

/* A tap's lookup without the warp, for checking the map from the PC: poke gMapWarpQuery
 * (int16: area, tile x, tile y, pending = 1), read gMapWarpDiag once pending is 0 again. */
int16_t gMapWarpQuery[4];

static void PortPpuMzm_MapWarpQueryService(void) {
    if (gMapWarpQuery[3] == 0) return;
    if (gMapWarpQuery[3] == 2) {
        /* Door `gMapWarpQuery[1]` of the area: room, its map origin and clipdata size, door start. */
        const int a = gMapWarpQuery[0], d = gMapWarpQuery[1];
        for (int i = 0; i < 11; ++i) gMapWarpDiag[i] = -1;
        gMapWarpDiag[10] = (int16_t)PortPpuMzm_DebugGetDoorCount(a);
        if (PortPpuMzm_DebugGetDoorRoom(a, d) >= 0) {
            const struct Door* pDoor = &sAreaDoorsPointers[a][d];
            const struct RoomEntryRom* pRoom = &sAreaRoomEntryPointers[a][pDoor->sourceRoom];
            const u8* clip = GBA_RESOLVE(pRoom->pClipData);
            gMapWarpDiag[0] = (int16_t)a;
            gMapWarpDiag[1] = (int16_t)d;
            gMapWarpDiag[2] = (int16_t)pDoor->sourceRoom;
            gMapWarpDiag[3] = (int16_t)pDoor->type;
            gMapWarpDiag[4] = pRoom->mapX;
            gMapWarpDiag[5] = pRoom->mapY;
            gMapWarpDiag[6] = clip ? clip[0] : -1;
            gMapWarpDiag[7] = clip ? clip[1] : -1;
            gMapWarpDiag[8] = pDoor->xStart;
            gMapWarpDiag[9] = pDoor->yStart;
        }
        gMapWarpQuery[3] = 0;
        return;
    }
    if (gMapWarpQuery[3] == 3) {
        /* Room `gMapWarpQuery[1]` of the area, doors or not: map origin and clipdata size. */
        const int a = gMapWarpQuery[0], r = gMapWarpQuery[1];
        const struct RoomEntryRom* pRoom = &sAreaRoomEntryPointers[a][r];
        const u8* clip = GBA_RESOLVE(pRoom->pClipData);
        for (int i = 0; i < 11; ++i) gMapWarpDiag[i] = -1;
        gMapWarpDiag[0] = (int16_t)a;
        gMapWarpDiag[1] = (int16_t)r;
        gMapWarpDiag[4] = pRoom->mapX;
        gMapWarpDiag[5] = pRoom->mapY;
        gMapWarpDiag[6] = clip ? clip[0] : -1;
        gMapWarpDiag[7] = clip ? clip[1] : -1;
        gMapWarpQuery[3] = 0;
        return;
    }
    const int area = gMapWarpQuery[0], tx = gMapWarpQuery[1], ty = gMapWarpQuery[2];
    const int door = PortPpuMzm_DebugFindDoorNearMapTile(area, tx, ty, 6);
    gMapWarpDiag[0] = (int16_t)area;
    gMapWarpDiag[1] = (int16_t)tx;
    gMapWarpDiag[2] = (int16_t)ty;
    gMapWarpDiag[3] = (int16_t)door;
    for (int i = 4; i < 11; ++i) gMapWarpDiag[i] = -1;
    if (door >= 0) {
        int x0 = -1, y0 = -1, x1 = -1, y1 = -1, dx = -1, dy = -1;
        const int room = PortPpuMzm_DebugGetDoorRoom(area, door);
        PortPpuMzm_RoomMapRect(area, room, &x0, &y0, &x1, &y1);
        PortPpuMzm_DoorMapTile(area, door, &dx, &dy);
        gMapWarpDiag[4] = (int16_t)room;
        gMapWarpDiag[5] = (int16_t)x0;
        gMapWarpDiag[6] = (int16_t)y0;
        gMapWarpDiag[7] = (int16_t)x1;
        gMapWarpDiag[8] = (int16_t)y1;
        gMapWarpDiag[9] = (int16_t)dx;
        gMapWarpDiag[10] = (int16_t)dy;
    }
    gMapWarpQuery[3] = 0;
}

int PortPpuMzm_DebugRequestWarpToMapTile(int area, int tileX, int tileY) {
    int door = PortPpuMzm_DebugFindDoorNearMapTile(area, tileX, tileY, 6);
    gMapWarpDiag[0] = (int16_t)area;
    gMapWarpDiag[1] = (int16_t)tileX;
    gMapWarpDiag[2] = (int16_t)tileY;
    gMapWarpDiag[3] = (int16_t)door;
    if (door >= 0) {
        int x0 = -1, y0 = -1, x1 = -1, y1 = -1, dx = -1, dy = -1;
        const int room = PortPpuMzm_DebugGetDoorRoom(area, door);
        PortPpuMzm_RoomMapRect(area, room, &x0, &y0, &x1, &y1);
        PortPpuMzm_DoorMapTile(area, door, &dx, &dy);
        gMapWarpDiag[4] = (int16_t)room;
        gMapWarpDiag[5] = (int16_t)x0;
        gMapWarpDiag[6] = (int16_t)y0;
        gMapWarpDiag[7] = (int16_t)x1;
        gMapWarpDiag[8] = (int16_t)y1;
        gMapWarpDiag[9] = (int16_t)dx;
        gMapWarpDiag[10] = (int16_t)dy;
    }
    if (door < 0) return -1;
    if (!PortPpuMzm_RequestWarpTo((u8)area, (u8)door)) return -1;
    char msg[96];
    snprintf(msg, sizeof(msg), "MAP WARP: area=%d tile=%d,%d -> door=%d", area, tileX, tileY, door);
    Port_DebugLog(msg);
    return door;
}

/* Marks every tile of every area as explored, and every area map as
 * downloaded.
 *
 * gVisitedMinimapTiles is the persistent per-area bitfield (one bit per
 * column, 32 rows) the save file carries; setting it wholesale is what
 * "explored" means. downloadedMapStatus is the separate per-area
 * map-station bit that MinimapSetDownloadedTiles checks.
 *
 * The current area additionally keeps a decompressed working copy
 * (gDecompressedMinimapVisitedTiles) that is only rebuilt on an area
 * transition, so it has to be refreshed by hand here -- with exactly the
 * sequence MinimapCheckOnTransition uses (copy the raw map over it, then
 * MinimapSetDownloadedTiles), or the tiles the player is standing among
 * would stay dark until they walked to another area and back. */
/* Rebuild the current area's rendered tilemap from the base + the download
 * + visited pass. The memcpy is essential: MinimapSetDownloadedTiles mutates
 * its buffer in place (strips the "hidden" flag, adds the 0x1000 explored
 * bit), so it has to start from the clean base each time or a second call is
 * a no-op and nothing new appears. */
static void MinimapRefreshCurrent(void) {
    memcpy(gDecompressedMinimapVisitedTiles, gDecompressedMinimapData,
           MINIMAP_SIZE * MINIMAP_SIZE * sizeof(u16));
    MinimapSetDownloadedTiles(gCurrentArea, gDecompressedMinimapVisitedTiles);
}

/* Fill `buf` with an area's minimap as it renders once downloaded: base
 * decompress + item/boss icons + the downloaded-tiles pass. After this any
 * cell != MINIMAP_TILE_BACKGROUND is a drawn map tile (pause_screen_map.c
 * uses the same test). Forces the downloaded bit for the duration. */
static void MinimapAreaResolved(int area, u16* buf) {
    u8 saved = gEquipment.downloadedMapStatus;
    gEquipment.downloadedMapStatus |= (u8)(1u << area);
    if (area == gCurrentArea)
        memcpy(buf, gDecompressedMinimapData, MINIMAP_SIZE * MINIMAP_SIZE * sizeof(u16));
    else
        PauseScreenGetMinimapData((Area)area, buf);
    MinimapSetDownloadedTiles((Area)area, buf);
    gEquipment.downloadedMapStatus = saved;
}

/* Snapshot of an area's real exploration, taken the first time a debug
 * reveal/mark touches it, so "clear" (third tap) restores exactly what the
 * player had rather than wiping it. */
static u32  sMapBackup[MAX_AMOUNT_OF_AREAS][MINIMAP_SIZE];
static u8   sMapBackupDl[MAX_AMOUNT_OF_AREAS];
static bool sMapBackedUp[MAX_AMOUNT_OF_AREAS];

static void MinimapBackupArea(int area) {
    if (sMapBackedUp[area]) return;
    for (int r = 0; r < MINIMAP_SIZE; ++r)
        sMapBackup[area][r] = gVisitedMinimapTiles[area][r];
    sMapBackupDl[area] = (u8)((gEquipment.downloadedMapStatus >> area) & 1u);
    sMapBackedUp[area] = true;
}

/* Just the per-area "map downloaded" bit -- like touching a map station:
 * the area outline appears, only tiles Samus actually walked read as
 * explored (no whole-area green fill). */
void PortPpuMzm_DebugRevealAllMaps(void) {
    gEquipment.downloadedMapStatus = 0xFF;
    MinimapRefreshCurrent();
    Port_DebugLog("DEBUG: all maps revealed");
}

void PortPpuMzm_DebugRevealAreaMap(int area) {
    if (area < 0 || area >= MAX_AMOUNT_OF_AREAS) return;
    MinimapBackupArea(area);
    gEquipment.downloadedMapStatus |= (u8)(1u << area);
    if (area == gCurrentArea) MinimapRefreshCurrent();
    Port_DebugLog("DEBUG: area map revealed");
}

/* ---- Minimap completion --------------------------------------------- *
 * "Drawn map tile" = != MINIMAP_TILE_BACKGROUND in the tilemap after the
 * download pass (pause_screen_map.c uses that exact test). The base has
 * room tiles spread across several id ranges plus 0xF000-flag bits, so a
 * plain id range misses most of them -- resolve first, then count. */
static int sMapTileTotal[MAX_AMOUNT_OF_AREAS] = { [0 ... MAX_AMOUNT_OF_AREAS - 1] = -1 };

static int MinimapAreaDrawnCount(int area, u16* resolved /*optional, 1024 u16*/) {
    static u16 local[MINIMAP_SIZE * MINIMAP_SIZE];
    u16* buf = resolved ? resolved : local;
    MinimapAreaResolved(area, buf);
    int n = 0;
    for (int i = 0; i < MINIMAP_SIZE * MINIMAP_SIZE; ++i)
        if (buf[i] != MINIMAP_TILE_BACKGROUND) ++n;
    return n;
}

void PortPpuMzm_DebugGetAreaMapProgress(int area, int* outVisited, int* outTotal) {
    if (outVisited) *outVisited = 0;
    if (outTotal) *outTotal = 0;
    if (area < 0 || area >= MAX_AMOUNT_OF_AREAS) return;

    if (sMapTileTotal[area] < 0)
        sMapTileTotal[area] = MinimapAreaDrawnCount(area, NULL);
    int total = sMapTileTotal[area];

    int vis = 0;
    for (int r = 0; r < MINIMAP_SIZE; ++r)
        vis += __builtin_popcount(gVisitedMinimapTiles[area][r]);
    if (vis > total) vis = total;

    if (outVisited) *outVisited = vis;
    if (outTotal) *outTotal = total;
}

int PortPpuMzm_DebugAreaMapPercent(int area) {
    int v = 0, t = 0;
    PortPpuMzm_DebugGetAreaMapProgress(area, &v, &t);
    return t > 0 ? (v * 100 + t / 2) / t : 0;
}

/* STATUS second tap: mark every drawn tile of the (downloaded) area
 * visited, so the whole outline fills in and the % reads 100. */
void PortPpuMzm_DebugMarkAreaVisited(int area) {
    if (area < 0 || area >= MAX_AMOUNT_OF_AREAS) return;
    MinimapBackupArea(area);
    gEquipment.downloadedMapStatus |= (u8)(1u << area);

    static u16 buf[MINIMAP_SIZE * MINIMAP_SIZE];
    int drawn = MinimapAreaDrawnCount(area, buf);
    for (int r = 0; r < MINIMAP_SIZE; ++r)
        for (int c = 0; c < MINIMAP_SIZE; ++c)
            if (buf[r * MINIMAP_SIZE + c] != MINIMAP_TILE_BACKGROUND)
                gVisitedMinimapTiles[area][r] |= (1u << c);
    sMapTileTotal[area] = drawn; /* keep total and marked set in lockstep */
    if (area == gCurrentArea) MinimapRefreshCurrent();
    Port_DebugLog("DEBUG: area marked fully visited");
}

/* STATUS first tap of a new cycle: restore the area to exactly what the
 * player had before the debug reveal/mark (from MinimapBackupArea's
 * snapshot). If there is no snapshot, fall back to a full clear. */
void PortPpuMzm_DebugClearAreaMap(int area) {
    if (area < 0 || area >= MAX_AMOUNT_OF_AREAS) return;
    if (sMapBackedUp[area]) {
        for (int r = 0; r < MINIMAP_SIZE; ++r)
            gVisitedMinimapTiles[area][r] = sMapBackup[area][r];
        if (sMapBackupDl[area]) gEquipment.downloadedMapStatus |= (u8)(1u << area);
        else                    gEquipment.downloadedMapStatus &= (u8)~(1u << area);
        sMapBackedUp[area] = false; /* re-snapshot on the next debug touch */
    } else {
        for (int r = 0; r < MINIMAP_SIZE; ++r)
            gVisitedMinimapTiles[area][r] = 0;
        gEquipment.downloadedMapStatus &= (u8)~(1u << area);
    }
    if (area == gCurrentArea) MinimapRefreshCurrent();
    Port_DebugLog("DEBUG: area map restored");
}

/* ---- Cheat tick ----------------------------------------------------------
 * God mode: forced from Port_BottomUI_FrameTick once per frame. While on,
 * energy is held at max (invincible) and ammo counts are kept topped
 * (infinite). Deliberately does NOT raise beam damage -- that would let
 * every shot break blocks; a "one-shot bosses without breaking anything"
 * cheat is a separate, later thing. */
static bool sDebugGod = false;
void PortPpuMzm_DebugSetGod(bool on) { sDebugGod = on; }
bool PortPpuMzm_DebugGetGod(void) { return sDebugGod; }

/* "Always active" forced continuous effects, keyed by SMF_* bit. Only
 * SMF_SPEEDBOOSTER and SMF_SCREW_ATTACK are meaningful here. Independent of
 * god mode: driven every frame from PortPpuMzm_DebugCheatTick. */
static u8 sForcedEffects = 0;

void PortPpuMzm_DebugSetForceEffect(unsigned smfBit, bool on) {
    if (on) {
        sForcedEffects |= (u8)smfBit;
        gEquipment.suitMisc |= (u8)smfBit;
        gEquipment.suitMiscActivation |= (u8)smfBit;
    } else {
        sForcedEffects &= (u8)~smfBit;
    }
}

bool PortPpuMzm_DebugGetForceEffect(unsigned smfBit) {
    return (sForcedEffects & smfBit) != 0;
}

void PortPpuMzm_DebugSetMisc(unsigned bit, bool on) {
    if (on) {
        gEquipment.suitMisc |= (u8)bit;
        gEquipment.suitMiscActivation |= (u8)bit;
    } else {
        gEquipment.suitMisc &= (u8)~bit;
        gEquipment.suitMiscActivation &= (u8)~bit;
        sForcedEffects &= (u8)~bit;
    }
}

void PortPpuMzm_DebugCheatTick(void) {
    if (gMainGameMode != GM_INGAME) return;

    if (sDebugGod) {
        gEquipment.currentEnergy = gEquipment.maxEnergy;
        gEquipment.currentMissiles = gEquipment.maxMissiles;
        gEquipment.currentSuperMissiles = gEquipment.maxSuperMissiles;
        gEquipment.currentPowerBombs = gEquipment.maxPowerBombs;
    }

    /* The continuous-effect forcing itself lives in PORT-guarded hooks in
     * src/samus.c (SamusCheckShinesparking / ...AffectingEnvironment), which
     * read PortPpuMzm_DebugGetForceEffect(). Here we only keep the owned/
     * activation bits set so those hooks and the HUD stay consistent. */
    if (sForcedEffects & SMF_SPEEDBOOSTER) {
        gEquipment.suitMisc |= SMF_SPEEDBOOSTER;
        gEquipment.suitMiscActivation |= SMF_SPEEDBOOSTER;
    }
    if (sForcedEffects & SMF_SCREW_ATTACK) {
        /* Also grant Space Jump so the aerial spinning-screw is sustained. */
        gEquipment.suitMisc |= (SMF_SCREW_ATTACK | SMF_SPACE_JUMP);
        gEquipment.suitMiscActivation |= (SMF_SCREW_ATTACK | SMF_SPACE_JUMP);
    }
}

/* ---- Equipment -------------------------------------------------------
 * Every flag exists twice in gEquipment: the "owned" set (beamBombs /
 * suitMisc) and the "currently switched on" set (beamBombsActivation /
 * suitMiscActivation) that the pause screen toggles. A debug toggle has to
 * move both together, or an item reads as collected but does nothing (or,
 * worse, as active but not owned).
 * -------------------------------------------------------------------- */
void PortPpuMzm_DebugGetEquipment(unsigned* outBeams, unsigned* outMisc) {
    if (outBeams) *outBeams = gEquipment.beamBombs;
    if (outMisc) *outMisc = gEquipment.suitMisc;
}

void PortPpuMzm_DebugToggleBeam(unsigned bit) {
    if (gEquipment.beamBombs & bit) {
        gEquipment.beamBombs &= (u8)~bit;
        gEquipment.beamBombsActivation &= (u8)~bit;
    } else {
        gEquipment.beamBombs |= (u8)bit;
        gEquipment.beamBombsActivation |= (u8)bit;
    }
}

void PortPpuMzm_DebugToggleMisc(unsigned bit) {
    if (gEquipment.suitMisc & bit) {
        gEquipment.suitMisc &= (u8)~bit;
        gEquipment.suitMiscActivation &= (u8)~bit;
        sForcedEffects &= (u8)~bit;
    } else {
        gEquipment.suitMisc |= (u8)bit;
        gEquipment.suitMiscActivation |= (u8)bit;
    }
}

void PortPpuMzm_DebugSetAllEquipment(bool on) {
    u8 v = on ? 0xFF : 0x00;
    gEquipment.beamBombs = v;
    gEquipment.beamBombsActivation = v;
    gEquipment.suitMisc = v;
    gEquipment.suitMiscActivation = v;
    /* suitType tracks which suit sprite Samus wears; keep it consistent with
     * having/not having the suit upgrades rather than leaving a fully
     * powered suit on a Samus who now owns nothing. */
    gEquipment.suitType = on ? SUIT_FULLY_POWERED : SUIT_NORMAL;
}

/* Ammo/energy. The maxima are the real 100%-run totals for normal
 * difficulty, not arbitrary big numbers, so a debug-maxed file behaves like
 * a legitimately completed one. */
#define PORT_DEBUG_MAX_ENERGY        1299
#define PORT_DEBUG_MAX_MISSILES      250
#define PORT_DEBUG_MAX_SUPERS        30
#define PORT_DEBUG_MAX_POWER_BOMBS   30

void PortPpuMzm_DebugSetAmmo(bool full) {
    if (full) {
        gEquipment.maxEnergy = PORT_DEBUG_MAX_ENERGY;
        gEquipment.maxMissiles = PORT_DEBUG_MAX_MISSILES;
        gEquipment.maxSuperMissiles = PORT_DEBUG_MAX_SUPERS;
        gEquipment.maxPowerBombs = PORT_DEBUG_MAX_POWER_BOMBS;
    } else {
        gEquipment.maxEnergy = 99;
        gEquipment.maxMissiles = 0;
        gEquipment.maxSuperMissiles = 0;
        gEquipment.maxPowerBombs = 0;
    }
    gEquipment.currentEnergy = gEquipment.maxEnergy;
    gEquipment.currentMissiles = gEquipment.maxMissiles;
    gEquipment.currentSuperMissiles = gEquipment.maxSuperMissiles;
    gEquipment.currentPowerBombs = gEquipment.maxPowerBombs;
}

/* Tops up the current counts without touching the capacities. */
void PortPpuMzm_DebugRefillAmmo(void) {
    gEquipment.currentEnergy = gEquipment.maxEnergy;
    gEquipment.currentMissiles = gEquipment.maxMissiles;
    gEquipment.currentSuperMissiles = gEquipment.maxSuperMissiles;
    gEquipment.currentPowerBombs = gEquipment.maxPowerBombs;
}

void PortPpuMzm_DebugGetAmmoText(char* out, int outSize) {
    if (!out || outSize <= 0) return;
    snprintf(out, (size_t)outSize, "E%u/%u M%u S%u P%u",
             gEquipment.currentEnergy, gEquipment.maxEnergy,
             gEquipment.maxMissiles, gEquipment.maxSuperMissiles,
             gEquipment.maxPowerBombs);
}
