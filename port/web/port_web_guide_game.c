/* What the web guide tells a page about Zero Mission (port_web_guide.h). It only reads the game's
 * globals, from the server's thread: a value caught halfway is right again in the next message. */
#include <stdio.h>
#include <string.h>

#include "types.h"
#include "gba.h"
#include "event.h"
#include "syscall_wrappers.h"

#include "data/animated_graphics_data.h"
#include "data/animated_tiles_data.h"
#include "data/block_data.h"
#include "data/clipdata_types.h"
#include "data/common_pals.h"
#include "data/menus/pause_screen_data.h"
#include "data/menus/pause_screen_map_data.h"
#include "data/rooms_data.h"
#include "data/sprites/charge_beam.h"
#include "data/sprites/chozo_statue.h"
#include "data/sprites/gunship.h"
#include "data/sprites/morph_ball.h"
#include "data/sprites/power_grip.h"
#include "data/sprites/unknown_item_chozo_statue.h"

#include "constants/animated_graphics.h"
#include "constants/block.h"
#include "constants/connection.h"
#include "constants/game_state.h"

#include "structs/animated_graphics.h"
#include "structs/bg_clip.h"
#include "structs/game_state.h"
#include "structs/in_game_timer.h"
#include "structs/minimap.h"
#include "structs/room.h"
#include "structs/samus.h"

#include "port_gba_mem.h"
#include "port_web_guide.h"

#ifndef MZM_PORT_VERSION
#define MZM_PORT_VERSION "dev"
#endif

extern const u32* sMinimapDataPointers[AREA_COUNT];
extern const struct RoomEntryRom* sAreaRoomEntryPointers[AREA_ENTRY_COUNT];
extern int Port_BottomUI_Language(void);
extern bool Port_RA_IsHardcore(void);
extern bool Port_Config_GetHideSpoilers(void);

enum {
    GUIDE_AREAS = AREA_NORMAL_COUNT,
    MAP_TILES_SIZE = 400 * 32, /* the tiles the map uses, past the array's declared size (port_bottom_ui.c) */
    MAP_PALETTE_SIZE = 5 * 32,
};

/* The ROM's own bytes, which the page takes as the GBA does: on a big-endian console the numbers of
 * its tables were turned round in the copy the game reads (port/port_rom_swap.c). */
static const u8* Raw(const void* data) { return data ? (const u8*)port_resolve_copy_src(data, 1) : NULL; }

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
#if PORT_HOST_BIG_ENDIAN
    /* It leaves u16 as the console reads them; the page takes them as the GBA does. */
    for (int i = 0; i < WEB_GUIDE_WORK; i += 2) {
        const uint8_t low = work[i + 1];
        work[i + 1] = work[i];
        work[i] = low;
    }
#endif
}

/* 400 tiles of 4 bits per pixel, 5 palettes of 16 colours, and the 32x32 map of each area. */
void WebGuideGame_MapGraphics(const uint8_t* work, WebGuideAnswer* answer) {
    WebGuidePiece* pieces = answer->pieces;
    answer->count = 3;
    pieces[0] = (WebGuidePiece){ Raw(sMinimapTilesGfx), MAP_TILES_SIZE };
    pieces[1] = (WebGuidePiece){ Raw(sMinimapTilesPal), MAP_PALETTE_SIZE };
    pieces[2] = (WebGuidePiece){ work, WEB_GUIDE_WORK };
}

/* ---- the real rooms ---- */

static uint32_t LittleEndian(uint32_t v) { return PORT_HOST_BIG_ENDIAN ? __builtin_bswap32(v) : v; }

/* The size of packed data is not written anywhere: it is found by following it, without unpacking. */
static uint32_t Lz77Size(const u8* src) {
    const uint32_t out = src[1] | src[2] << 8 | src[3] << 16;
    const u8* p = src + 4;
    for (uint32_t n = 0; n < out;) {
        const u8 flags = *p++;
        for (int bit = 0x80; bit && n < out; bit >>= 1) {
            if (flags & bit) {
                n += (p[0] >> 4) + 3;
                p += 2;
            } else {
                ++n;
                ++p;
            }
        }
    }
    return (uint32_t)(p - src);
}

/* A map of blocks: width, height and what RoomRleDecompress reads. */
static uint32_t BlocksSize(const u8* src) {
    const u8* p = src + 2;
    for (int half = 0; half < 2; ++half) {
        const bool wide = *p++ != 1;
        const unsigned repeat = wide ? 0x8000 : 0x80;
        for (;;) {
            const unsigned n = wide ? p[0] << 8 | p[1] : p[0];
            p += wide ? 2 : 1;
            if (n == 0) break;
            p += n & repeat ? 1 : n;
        }
    }
    return (uint32_t)(p - src);
}

static void Add(WebGuideAnswer* a, const void* data, uint32_t size) {
    a->pieces[a->count] = (WebGuidePiece){ (const uint8_t*)data, size };
    a->sizes[a->count] = LittleEndian(size);
    a->count++;
}

static void AddBlocks(WebGuideAnswer* a, u8 property, const u8* data) {
    data = Raw(data);
    if ((property & BG_PROP_RLE_COMPRESSED) && data) Add(a, data, BlocksSize(data));
    else Add(a, NULL, 0);
}

/* Backgrounds 0 to 3 of a room; empty where it has none made of blocks. */
static bool AddRoom(WebGuideAnswer* a, unsigned area, unsigned room) {
    const unsigned rooms[GUIDE_AREAS] = {
        ARRAY_SIZE(sBrinstarRoomEntries), ARRAY_SIZE(sKraidRoomEntries),    ARRAY_SIZE(sNorfairRoomEntries),
        ARRAY_SIZE(sRidleyRoomEntries),   ARRAY_SIZE(sTourianRoomEntries),  ARRAY_SIZE(sCrateriaRoomEntries),
        ARRAY_SIZE(sChozodiaRoomEntries),
    };
    if (area >= GUIDE_AREAS || room >= rooms[area]) return false;
    const struct RoomEntryRom* entry = &sAreaRoomEntryPointers[area][room];
    AddBlocks(a, entry->bg0Prop, entry->pBg0Data);
    AddBlocks(a, entry->bg1Prop, entry->pBg1Data);
    AddBlocks(a, entry->bg2Prop, entry->pBg2Data);
    const u8* back = Raw(entry->pBg3Data);
    Add(a, back, 4 + Lz77Size(back + 4));
    return true;
}

/* A tileset: its graphics, its background's, palettes, blocks, and the 16 animated tiles as they
 * start (AnimatedGraphicsLoad). */
static bool AddTileset(WebGuideAnswer* a, unsigned number) {
    enum { BLOCKS_MAX = 8192, PALETTE_SIZE = 15 * 32 };
    if (number >= ARRAY_SIZE(sTilesetEntries)) return false;
    const struct TilesetEntry* entry = &sTilesetEntries[number];
    const u8* graphics = Raw(entry->pTileGraphics);
    const u8* background = Raw(entry->pBackgroundGraphics);
    const u8* blocks = Raw(entry->pTilemap);
    /* They end where the next tileset's begin, at the latest. */
    uint32_t size = BLOCKS_MAX;
    for (unsigned i = 0; i < ARRAY_SIZE(sTilesetEntries); ++i) {
        const u8* other = Raw(sTilesetEntries[i].pTilemap);
        if (other > blocks && (uint32_t)(other - blocks) < size) size = (uint32_t)(other - blocks);
    }
    Add(a, graphics, Lz77Size(graphics));
    Add(a, background, Lz77Size(background));
    Add(a, Raw(entry->pPalette), PALETTE_SIZE);
    Add(a, blocks + 2, size - 2);
    for (int i = 0; i < 16; ++i) {
        const struct AnimatedGraphicsData* data = &sAnimatedGraphicsEntries[sAnimatedTilesetEntries[entry->animatedTileset][i * 3]];
        const bool last = data->type == ANIMATED_GFX_TYPE_NORMAL_ONCE || data->type == ANIMATED_GFX_TYPE_REVERSE;
        const u8* frames = Raw(data->pGraphics);
        Add(a, frames + (last && data->numberOfStates ? (data->numberOfStates - 1) * ANIMATED_GFX_SIZE : 0), ANIMATED_GFX_SIZE);
    }
    return true;
}

/* The tiles every room has (doors, tanks) with their palettes: Zebes's, the mother ship's, and the tanks. */
static bool AddCommon(WebGuideAnswer* a) {
    Add(a, Raw(sCommonTilesGfx), sizeof(sCommonTilesGfx));
    Add(a, Raw(sCommonTilesPal), 3 * 32); /* the ones that follow in the ROM too, as RoomLoadTileset does */
    Add(a, Raw(sCommonTilesMothershipGfx), sizeof(sCommonTilesMothershipGfx));
    Add(a, Raw(sCommonTilesMotherShipPal), 3 * 32);
    Add(a, Raw(sAnimatedTankGfx), sizeof(sAnimatedTankGfx));
    return true;
}

/* The game's own pictures of the things on the map, in the order game.js unpacks them: the pause
 * screen's icons, the tanks, and the sprites of the ship and of every ability. */
static void AddSprite(WebGuideAnswer* a, const void* graphics, const void* palette, uint32_t paletteRows) {
    const u8* packed = Raw(graphics);
    Add(a, packed, Lz77Size(packed));
    Add(a, Raw(palette), paletteRows * 32);
}

static bool AddIcons(WebGuideAnswer* a) {
    AddSprite(a, sTankIconsGfx, sTankIconsPal, 7);
    Add(a, Raw(sAnimatedTankGfx), sizeof(sAnimatedTankGfx));
    Add(a, Raw(sCommonTilesPal), 32);
    AddSprite(a, sGunshipGfx, sGunshipPal, 2);
    AddSprite(a, sMorphBallGfx, sMorphBallPal, 1);
    AddSprite(a, sPowerGripGfx, sPowerGripPal, 1);
    AddSprite(a, sChargeBeamGfx, sChargeBeamPal, 1);
    AddSprite(a, sChozoStatueLongBeamGfx, sChozoStatueLongBeamPal, 1);
    AddSprite(a, sChozoStatueIceBeamGfx, sChozoStatueIceBeamPal, 1);
    AddSprite(a, sChozoStatueWaveBeamGfx, sChozoStatueWaveBeamPal, 1);
    AddSprite(a, sChozoStatueBombsGfx, sChozoStatueBombsPal, 1);
    AddSprite(a, sChozoStatueSpeedboosterGfx, sChozoStatueSpeedboosterPal, 1);
    AddSprite(a, sChozoStatueHighJumpGfx, sChozoStatueHighJumpPal, 1);
    AddSprite(a, sChozoStatueScrewAttackGfx, sChozoStatueScrewAttackPal, 1);
    AddSprite(a, sChozoStatueVariaGfx, sChozoStatueVariaPal, 1);
    AddSprite(a, sChozoStatuePlasmaBeamGfx, sChozoStatuePlasmaBeamPal, 1);
    AddSprite(a, sChozoStatueSpaceJumpGfx, sChozoStatueSpaceJumpPal, 1);
    AddSprite(a, sChozoStatueGravitySuitGfx, sChozoStatueGravitySuitPal, 1);
    return true;
}

bool WebGuideGame_RoomGraphics(const char* path, WebGuideAnswer* answer) {
    unsigned a, b;
    char end;
    answer->count = 1; /* the first is the list of sizes */
    bool found = false;
    if (!strcmp(path, "/common")) found = AddCommon(answer);
    else if (!strcmp(path, "/icons")) found = AddIcons(answer);
    else if (sscanf(path, "/tiles/%u%c", &a, &end) == 1) found = AddTileset(answer, a);
    else if (sscanf(path, "/room/%u/%u%c", &a, &b, &end) == 2) found = AddRoom(answer, a, b);
    answer->sizes[0] = LittleEndian(answer->count - 1);
    answer->pieces[0] = (WebGuidePiece){ (const uint8_t*)answer->sizes, answer->count * sizeof(answer->sizes[0]) };
    return found;
}
