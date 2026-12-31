/* What the web guide tells a page about Zero Mission (port_web_guide.h). It only reads the game's
 * globals, from the server's thread: a value caught halfway is right again in the next message. */
#include "types.h"
#include "gba.h"
#include "event.h"
#include "syscall_wrappers.h"

#include "data/block_data.h"
#include "data/menus/pause_screen_data.h"
#include "data/menus/pause_screen_map_data.h"

#include "constants/block.h"
#include "constants/connection.h"
#include "constants/game_state.h"

#include "structs/bg_clip.h"
#include "structs/game_state.h"
#include "structs/in_game_timer.h"
#include "structs/minimap.h"
#include "structs/room.h"
#include "structs/samus.h"

#include "port_web_guide.h"

#ifndef MZM_PORT_VERSION
#define MZM_PORT_VERSION "dev"
#endif

extern const u32* sMinimapDataPointers[AREA_COUNT];
extern int Port_BottomUI_Language(void);
extern bool Port_RA_IsHardcore(void);
extern bool Port_Config_GetHideSpoilers(void);

enum {
    GUIDE_AREAS = AREA_NORMAL_COUNT,
    MAP_TILES_SIZE = 400 * 32, /* the tiles the map uses, past the array's declared size (port_bottom_ui.c) */
    MAP_PALETTE_SIZE = 5 * 32,
};

static bool InGame(void) {
    switch (gMainGameMode) {
        case GM_INGAME:
        case GM_MAP_SCREEN:
        case GM_CHOZODIA_ESCAPE:
        case GM_TOURIAN_ESCAPE:
        case GM_CUTSCENE:
            return !gIsLoadingFile && gCurrentArea < GUIDE_AREAS;
        default:
            return false;
    }
}

const char* WebGuideGame_EventName(WebGuideEvent event) {
    static const char* const kNames[WEB_GUIDE_EVENTS] = { "meta", "map", "state", "position" };
    return kNames[event];
}

bool WebGuideGame_PlacesAllowed(void) { return !Port_RA_IsHardcore(); }

static void WriteMeta(WebGuideText* t) {
    WebGuide_Put(t, "{\"version\":\"%s\",\"lang\":%d,\"places\":%d,\"hide\":%d}", MZM_PORT_VERSION, Port_BottomUI_Language(),
                 WebGuideGame_PlacesAllowed(), Port_Config_GetHideSpoilers() != 0);
}

/* One number for each row of each area, bit x = column x. */
static void WriteMap(WebGuideText* t) {
    WebGuide_Put(t, "{\"visited\":\"");
    const u32* row = (const u32*)gVisitedMinimapTiles;
    for (int i = 0; i < GUIDE_AREAS * MINIMAP_SIZE; ++i) WebGuide_Put(t, "%08lx", (unsigned long)row[i]);
    WebGuide_Put(t, "\"}");
}

static unsigned CountBits(unsigned v) {
    unsigned n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

/* The game's own sum (ChozodiaEscapeGetItemCountAndEndingNumber): a point for each tank and ability. */
static unsigned Percent(void) {
    if (gDifficulty >= DIFF_COUNT) return 0;
    const struct TankList* each = &sTankIncreaseAmount[gDifficulty];
    if (!each->energy || !each->missile || !each->superMissile || !each->powerBomb) return 0;
    const unsigned energy = gEquipment.maxEnergy > 99 ? (gEquipment.maxEnergy - 99u) / each->energy : 0;
    return energy + gEquipment.maxMissiles / each->missile + gEquipment.maxSuperMissiles / each->superMissile +
           gEquipment.maxPowerBombs / each->powerBomb + CountBits(gEquipment.suitMisc & 0xFFu) +
           CountBits(gEquipment.beamBombs & 0x9Fu);
}

static void WriteState(WebGuideText* t) {
    WebGuide_Put(t, "{\"game\":1,\"lang\":%d,\"places\":%d,\"hide\":%d,\"percent\":%u,\"time\":[%u,%u],\"difficulty\":%u",
                 Port_BottomUI_Language(), WebGuideGame_PlacesAllowed(), Port_Config_GetHideSpoilers() != 0, Percent(),
                 gInGameTimer.hours, gInGameTimer.minutes, (unsigned)gDifficulty);
    WebGuide_Put(t, ",\"energy\":[%u,%u],\"missiles\":[%u,%u],\"supers\":[%u,%u],\"powerBombs\":[%u,%u]", gEquipment.currentEnergy,
                 gEquipment.maxEnergy, gEquipment.currentMissiles, gEquipment.maxMissiles, gEquipment.currentSuperMissiles,
                 gEquipment.maxSuperMissiles, gEquipment.currentPowerBombs, gEquipment.maxPowerBombs);
    WebGuide_Put(t, ",\"beams\":[%u,%u],\"suits\":[%u,%u],\"maps\":%u", gEquipment.beamBombs, gEquipment.beamBombsActivation,
                 gEquipment.suitMisc, gEquipment.suitMiscActivation, gEquipment.downloadedMapStatus);
    WebGuide_Put(t, ",\"events\":\"");
    for (int i = 0; i < 3; ++i) WebGuide_Put(t, "%08lx", (unsigned long)gEventsTriggered[i]);
    /* What was picked up, in each area: room, type, x and y (in blocks) of each, two digits each. */
    WebGuide_Put(t, "\",\"items\":[");
    for (int area = 0; area < GUIDE_AREAS; ++area) {
        WebGuide_Put(t, "%s\"", area ? "," : "");
        for (int i = 0; i < MAX_AMOUNT_OF_ITEMS_PER_AREA; ++i) {
            const struct ItemInfo item = gItemsCollected[area][i];
            if (item.room == UCHAR_MAX) break;
            WebGuide_Put(t, "%02x%02x%02x%02x", item.room, (u8)item.type, item.xPosition, item.yPosition);
        }
        WebGuide_Put(t, "\"");
    }
    WebGuide_Put(t, "]}");
}

/* Hundredths of a map square, inside the room's own squares (as MinimapCheckForUnexploredTile). */
static int MapPosition(int position, int sizeInBlocks, int screenBlocks) {
    int inside = position - 2 * BLOCK_SIZE;
    const int last = (sizeInBlocks - 4) * BLOCK_SIZE - 1;
    if (inside > last) inside = last;
    if (inside < 0) inside = 0;
    return inside * 100 / (screenBlocks * BLOCK_SIZE);
}

static void WritePosition(WebGuideText* t) {
    const int x = gCurrentRoomEntry.mapX * 100 +
                  MapPosition(gSamusData.xPosition, gBgPointersAndDimensions.clipdataWidth, SCREEN_SIZE_X_BLOCKS);
    const int y = gCurrentRoomEntry.mapY * 100 +
                  MapPosition(gSamusData.yPosition, gBgPointersAndDimensions.clipdataHeight, SCREEN_SIZE_Y_BLOCKS);
    WebGuide_Put(t, "{\"game\":1,\"area\":%u,\"room\":%u,\"x\":%d,\"y\":%d}", (unsigned)gCurrentArea, gCurrentRoom, x, y);
}

void WebGuideGame_Write(WebGuideEvent event, WebGuideText* t) {
    if (event == WEB_GUIDE_META) {
        WriteMeta(t);
    } else if (!InGame()) {
        WebGuide_Put(t, "{\"game\":0}");
    } else if (event == WEB_GUIDE_MAP) {
        WriteMap(t);
    } else if (event == WEB_GUIDE_STATE) {
        WriteState(t);
    } else {
        WritePosition(t);
    }
}

void WebGuideGame_Prepare(uint8_t* work) {
    for (int area = 0; area < GUIDE_AREAS; ++area)
        CallLZ77UncompWram(sMinimapDataPointers[area], work + area * MINIMAP_SIZE * MINIMAP_SIZE * 2);
}

/* 400 tiles of 4 bits per pixel, 5 palettes of 16 colours, and the 32x32 map of each area. */
void WebGuideGame_MapGraphics(const uint8_t* work, WebGuidePiece pieces[WEB_GUIDE_PIECES]) {
    pieces[0] = (WebGuidePiece){ (const uint8_t*)sMinimapTilesGfx, MAP_TILES_SIZE };
    pieces[1] = (WebGuidePiece){ (const uint8_t*)sMinimapTilesPal, MAP_PALETTE_SIZE };
    pieces[2] = (WebGuidePiece){ work, WEB_GUIDE_WORK };
}
