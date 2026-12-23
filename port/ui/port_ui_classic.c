/* The CLASSIC theme of the bottom screen; see port_ui_classic.h. */
#include "port_ui_classic.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "port_draw2d.h"
#ifdef __3DS__
#include "platform_gpu_3ds.h"
#endif

bool gUiClassic = false;

/* --- The pause screen's art, from the ROM ---------------------------------------------------- */

void LZ77UncompWram(const void* src, void* dst); /* port/port_bios.c */
const void* PortUi_EquipmentNamesGfx(int lang);  /* port_ui_game.c */
void PortUi_PatchEquipmentNames(int lang, uint8_t* gfx);

/* port/generated/menus_pause_screen_data_rom.c */
extern const uint16_t (*p_sPauseScreen_3fcef0)[11 * 16];
extern const uint16_t (*p_sMinimapTilesPal)[5 * 16];
extern const uint16_t (*p_sSamusWireframePal)[4 * 16];
extern const unsigned int (*p_sMotifBehindWireframeSamusGfx)[278];
extern const unsigned int (*p_sPauseScreenHudGfx)[1404];
extern const unsigned int (*p_sTankIconsGfx)[1786];
extern const unsigned int (*p_sMapScreenOverlayTilemap)[125];
extern const unsigned int (*p_sStatusScreenTilemap)[264];
extern const unsigned int (*p_sStatusScreenBackgroundTilemap)[169];

enum {
    BG_CHARS = 0x8000,   /* the pause screen's BG graphics, at the offsets the game loads them to */
    HUD_AT = 0x1000,
    NAMES_AT = 0x6000,
    OBJ_CHARS = 0x5000,  /* sTankIconsGfx, from OBJ tile 0x180 on */
    OBJ_FIRST_TILE = 0x180,
    MAP_SIZE = 0x800,
};
enum { MAP_STATUS, MAP_SUITLESS, MAP_FRAME, MAP_COUNT };

typedef struct {
    uint8_t bg[BG_CHARS];
    uint8_t obj[OBJ_CHARS];
    uint8_t maps[MAP_COUNT][MAP_SIZE];
} ClassicArt;

static ClassicArt* sArt;
static int sArtLang = -1;

static uint32_t Lz77Size(const void* src) {
    const uint8_t* s = (const uint8_t*)src;
    return (uint32_t)s[1] | ((uint32_t)s[2] << 8) | ((uint32_t)s[3] << 16);
}

static bool Unpack(const void* src, uint8_t* dst, uint32_t room) {
    if (!src || *(const uint8_t*)src != 0x10 || Lz77Size(src) > room) return false;
    LZ77UncompWram(src, dst);
    return true;
}

static bool LoadArt(int lang) {
    if (sArt && sArtLang == lang) return true;
    if (!p_sPauseScreen_3fcef0 || !p_sMinimapTilesPal || !p_sSamusWireframePal ||
        !p_sMotifBehindWireframeSamusGfx || !p_sPauseScreenHudGfx || !p_sTankIconsGfx ||
        !p_sMapScreenOverlayTilemap || !p_sStatusScreenTilemap ||
        !p_sStatusScreenBackgroundTilemap)
        return false;
    ClassicArt* art = sArt ? sArt : (ClassicArt*)malloc(sizeof(*art));
    if (!art) return false;
    memset(art, 0, sizeof(*art));
    const bool ok = Unpack(*p_sMotifBehindWireframeSamusGfx, art->bg, HUD_AT) &&
                    Unpack(*p_sPauseScreenHudGfx, art->bg + HUD_AT, NAMES_AT - HUD_AT) &&
                    Unpack(PortUi_EquipmentNamesGfx(lang), art->bg + NAMES_AT, BG_CHARS - NAMES_AT) &&
                    Unpack(*p_sTankIconsGfx, art->obj, OBJ_CHARS) &&
                    Unpack(*p_sStatusScreenTilemap, art->maps[MAP_STATUS], MAP_SIZE) &&
                    Unpack(*p_sStatusScreenBackgroundTilemap, art->maps[MAP_SUITLESS], MAP_SIZE) &&
                    Unpack(*p_sMapScreenOverlayTilemap, art->maps[MAP_FRAME], MAP_SIZE);
    if (!ok) {
        free(art);
        sArt = NULL;
        return false;
    }
    PortUi_PatchEquipmentNames(lang, art->bg + NAMES_AT);
    sArt = art;
    sArtLang = lang;
    return true;
}

/* A tilemap entry; the maps are kept in the GBA's byte order. */
static uint16_t MapAt(int map, int col, int row) {
    const uint8_t* p = sArt->maps[map] + (row * 32 + col) * 2;
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint16_t BgColor(int pal, int index) {
    return pal < 5 ? (*p_sMinimapTilesPal)[pal * 16 + index] : (*p_sPauseScreen_3fcef0)[(pal - 5) * 16 + index];
}

static int TilePixel(const uint8_t* tile, int x, int y) {
    const uint8_t v = tile[y * 4 + x / 2];
    return (x & 1) ? v >> 4 : v & 15;
}

/* --- The picture ------------------------------------------------------------------------------- */

#define PIC_W 320
#define PIC_H 240

/* A pixel is RGBA5551 (the 3DS's texture format), 0 for see-through. */
#ifdef __3DS__
#define TEX_W 512
#define TEX_H 256
static C3D_Tex sTex;
static bool sTexReady, sTexInVram;
/* What is being written, in the PICA's order (8x8 tiles, Morton inside). The texture is in VRAM, so
 * its 256 KB do not come out of the linear heap, which the Old 3DS has little of: the picture is
 * made in linear memory, copied and freed a few redraws later, once the GPU is done with it. */
static uint16_t* sPic;
static int sPicAge;

static bool PicReady(void) {
    if (!sTexReady) {
        sTexInVram = C3D_TexInitVRAM(&sTex, TEX_W, TEX_H, GPU_RGBA5551);
        if (!sTexInVram && !C3D_TexInit(&sTex, TEX_W, TEX_H, GPU_RGBA5551)) return false;
        C3D_TexSetFilter(&sTex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&sTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        sTexReady = true;
    }
    if (!sTexInVram) sPic = (uint16_t*)sTex.data;
    else if (!sPic) sPic = (uint16_t*)linearAlloc(sTex.size);
    return sPic != NULL;
}

static void PicDone(void) {
    if (!sTexInVram) {
        C3D_TexFlush(&sTex);
        return;
    }
    GSPGPU_FlushDataCache(sPic, sTex.size);
    C3D_SyncTextureCopy((u32*)sPic, 0, (u32*)sTex.data, 0, sTex.size, 8);
    sPicAge = 0;
}

/* Every redraw: the copy is queued with the frame, so its source is kept for some more. */
static void PicTick(void) {
    if (!sTexInVram || !sPic || ++sPicAge < 4) return;
    linearFree(sPic);
    sPic = NULL;
}

static uint16_t* PicAt(int x, int y) {
    static const uint8_t kSpread[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };
    return &sPic[(y & ~7) * TEX_W + (x & ~7) * 8 + kSpread[x & 7] + 2 * kSpread[y & 7]];
}
#else
static uint16_t* sPic;

static bool PicReady(void) {
    if (!sPic) sPic = (uint16_t*)malloc(PIC_W * PIC_H * sizeof(uint16_t));
    return sPic != NULL;
}
static void PicDone(void) {}
static void PicTick(void) {}

static uint16_t* PicAt(int x, int y) { return &sPic[y * PIC_W + x]; }
#endif

static uint16_t FromBgr555(uint16_t c) {
    return (uint16_t)(((c & 31) << 11) | (((c >> 5) & 31) << 6) | (((c >> 10) & 31) << 1) | 1);
}
static uint32_t To32(uint16_t c) {
    return UI_RAW32((c & 31) * 255 / 31, ((c >> 5) & 31) * 255 / 31, ((c >> 10) & 31) * 255 / 31, 255);
}
static uint16_t From32(uint32_t c) {
    return (uint16_t)((((c >> 3) & 31) << 11) | (((c >> 11) & 31) << 6) | (((c >> 19) & 31) << 1) | 1);
}

static void Put(int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < PIC_W && y < PIC_H) *PicAt(x, y) = c;
}

static void Fill(int x, int y, int w, int h, uint16_t c) {
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i) Put(i, j, c);
}

/* One BG tile, as its tilemap entry says; `pal` >= 0 replaces the entry's palette. */
static void PutTile(int x, int y, uint16_t entry, int pal) {
    const uint8_t* tile = sArt->bg + (entry & 0x3FF) * 32;
    if (pal < 0) pal = entry >> 12;
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) {
            const int c = TilePixel(tile, (entry & 0x400) ? 7 - i : i, (entry & 0x800) ? 7 - j : j);
            if (c) Put(x + i, y + j, FromBgr555(BgColor(pal, c)));
        }
}

/* w x h tiles of tilemap `map` from (col, row). */
static void PutTiles(int x, int y, int map, int col, int row, int w, int h) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) PutTile(x + i * 8, y + j * 8, MapAt(map, col + i, row + j), -1);
}

/* The pause screen's tiles used on their own (tiles of sPauseScreenHudGfx, palette 11). */
enum {
    T_GRID = 0xB2E0, T_HEAD_L = 0xB2E1, T_HEAD = 0xB2E2, T_HEAD_R0 = 0xB2E3, T_HEAD_R1 = 0xB2E4, T_SIDE_L = 0xB2E5,
    T_FOOT_L = 0xB2E6, T_FOOT_0 = 0xB2E7, T_FOOT_1 = 0xB2E8, T_FOOT_R = 0xB2E9, T_SIDE_R = 0xB2EA,
    T_STRIP_0 = 0xB16D, T_STRIP_1 = 0xB18D, T_DIGIT_0 = 0x080,
};

/* An empty panel like the ones of the status screen, w tiles wide and h pixels high (24 or more). */
static void PutPanel(int x, int y, int w, int h) {
    PutTile(x, y, T_HEAD_L, -1);
    for (int i = 1; i < w - 2; ++i) PutTile(x + i * 8, y, T_HEAD, -1);
    PutTile(x + (w - 2) * 8, y, T_HEAD_R0, -1);
    PutTile(x + (w - 1) * 8, y, T_HEAD_R1, -1);
    Fill(x + 8, y + 8, (w - 2) * 8, h - 16, From32(UIC_BLACK));
    for (int j = 8; j < h - 8; j += 8) {
        const int at = j > h - 16 ? h - 16 : j;
        PutTile(x, y + at, T_SIDE_L, -1);
        PutTile(x + (w - 1) * 8, y + at, T_SIDE_R, -1);
    }
    PutTile(x, y + h - 8, T_FOOT_L, -1);
    for (int i = 1; i < w - 1; ++i) PutTile(x + i * 8, y + h - 8, i < w / 2 ? T_FOOT_0 : T_FOOT_1, -1);
    PutTile(x + (w - 1) * 8, y + h - 8, T_FOOT_R, -1);
}

/* The bar behind the tabs: the dark strip under the status screen's panels, on a steel rail. */
static void PutTabBar(void) {
    Fill(0, 0, PIC_W, 25, From32(UIC_BLACK));
    for (int x = 0; x < PIC_W; x += 8) {
        PutTile(x, 4, T_STRIP_0, -1);
        PutTile(x, 12, T_STRIP_1, -1);
    }
    Fill(0, 23, PIC_W, 1, From32(UIC_WHITE));
    Fill(0, 24, PIC_W, 1, From32(UIC_STEEL_L));
}

/* --- STATUS ------------------------------------------------------------------------------------ */

/* The status screen's panels, spread over 320 pixels: BEAM and MISSILE on the left, Samus in the
 * middle, BOMB, SUIT and MISC on the right. `col` / `head` / `foot`: where the panel's tiles are in
 * the status screen's tilemap; `shut`: the row it has there while nothing in it is owned. */
typedef struct { int x, y, w, col, head, foot, shut, shutCol; } Group;
enum { G_BEAM, G_MISSILE, G_BOMB, G_SUIT, G_MISC, G_COUNT };
static const Group kGroups[G_COUNT] = {
    [G_BEAM]    = { 0,   48,  8,  0,  4,  25, 4,  0 },
    [G_MISSILE] = { 0,   112, 9,  0,  26, 31, 11, 0 },
    [G_BOMB]    = { 224, 28,  12, 8,  20, 22, 2,  18 },
    [G_SUIT]    = { 240, 64,  10, 10, 24, 27, 5,  20 },
    [G_MISC]    = { 240, 100, 10, 20, 24, 31, 9,  20 },
};

/* An item's row in the tilemap. `hidden` / `hiddenCol`: the row in Chozo letters it has until the
 * suit is fully powered, 0 for none. */
typedef struct { uint8_t group, flag, row, hidden, hiddenCol; bool misc; } Item;
static const Item kItems[] = {
    { G_BEAM, 1 << 0, 20, 0, 0, false },   /* long */
    { G_BEAM, 1 << 4, 21, 0, 0, false },   /* charge */
    { G_BEAM, 1 << 1, 22, 0, 0, false },   /* ice */
    { G_BEAM, 1 << 2, 23, 0, 0, false },   /* wave */
    { G_BEAM, 1 << 3, 24, 29, 10, false }, /* plasma */
    { G_SUIT, 1 << 4, 25, 0, 0, true },    /* varia */
    { G_SUIT, 1 << 5, 26, 28, 10, true },  /* gravity */
    { G_MISC, 1 << 6, 25, 0, 0, true },    /* morph ball */
    { G_MISC, 1 << 7, 26, 0, 0, true },    /* power grip */
    { G_MISC, 1 << 1, 27, 0, 0, true },    /* speed booster */
    { G_MISC, 1 << 0, 28, 0, 0, true },    /* hi-jump */
    { G_MISC, 1 << 3, 29, 0, 0, true },    /* screw attack */
    { G_MISC, 1 << 2, 30, 23, 20, true },  /* space jump */
};
#define ITEM_COUNT ((int)(sizeof(kItems) / sizeof(kItems[0])))
#define BOMB_FLAG (1 << 7)

static bool ItemOwned(const UiClassicStatus* st, const Item* it) {
    return ((it->misc ? st->suitMisc : st->beamBombs) & it->flag) != 0;
}
/* Suitless, the panels are shut but for the pistol. */
static bool ItemShown(const UiClassicStatus* st, const Item* it) {
    return !st->suitless && (st->showAll || ItemOwned(st, it));
}

/* A panel's row `row`. The left edge is the plain one: BOMB's own tiles there also carry the
 * hexagons it overlaps on the original screen. */
static void PutPanelTiles(const Group* g, int y, int row, uint16_t left) {
    PutTiles(g->x, y, MAP_STATUS, g->col, row, g->w, 1);
    PutTile(g->x, y, T_GRID, -1);
    PutTile(g->x, y, left, -1);
}

/* A row's own palette is 11; the game shows the ones turned off in 12 (never the panel's sides). */
static void PutRow(const Group* g, int y, int row, int col, bool on) {
    for (int i = 0; i < g->w; ++i) {
        const uint16_t e = i == 0 ? T_SIDE_L : MapAt(MAP_STATUS, col + i, row);
        PutTile(g->x + i * 8, y, e, (i > 0 && i < g->w - 1) ? (on ? 11 : 12) : -1);
    }
}

static void Dim(int x, int y, int w, int h) {
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i) *PicAt(i, j) = (uint16_t)(((*PicAt(i, j) >> 1) & 0x7BDE) | 1);
}

static void PutShut(const UiClassicStatus* st, int group) {
    const Group* g = &kGroups[group];
    const int map = st->suitless ? MAP_SUITLESS : MAP_STATUS;
    PutTiles(g->x, g->y, map, g->shutCol, g->shut, g->w, 2);
    if (group == G_BOMB) /* its row 3 starts under the hexagons' last tile */
        PutTile(g->x, g->y + 8, 0xB2DB, -1);
}

static bool MissilesShown(const UiClassicStatus* st) {
    return !st->suitless && (st->maxMissiles > 0 || st->maxSupers > 0);
}
static bool BombShown(const UiClassicStatus* st) {
    return !st->suitless && (st->showAll || (st->beamBombs & BOMB_FLAG));
}

/* Samus's wireframe, the sprites of the pause screen's OAM: tile, size and place in 48x88. */
typedef struct { uint16_t tile; uint8_t x, y, w, h; } Piece;
static const Piece kSamusPower[] = { { 0x2A6, 0, 0, 4, 8 }, { 0x2AA, 32, 0, 2, 4 }, { 0x32A, 32, 32, 2, 4 },
                                     { 0x25A, 0, 64, 4, 2 }, { 0x25E, 32, 64, 2, 2 }, { 0x29A, 0, 80, 4, 1 },
                                     { 0x29E, 32, 80, 2, 1 }, { 0, 0, 0, 0, 0 } };
static const Piece kSamusFull[] = { { 0x2A0, 0, 0, 4, 4 }, { 0x2A4, 32, 0, 2, 4 }, { 0x320, 0, 32, 4, 4 },
                                    { 0x324, 32, 32, 2, 4 }, { 0x3A0, 0, 64, 4, 2 }, { 0x3A4, 32, 64, 2, 2 },
                                    { 0x294, 0, 80, 4, 1 }, { 0x298, 32, 80, 2, 1 }, { 0, 0, 0, 0, 0 } };
static const Piece kSamusSuitless[] = { { 0x180, 0, 0, 4, 4 }, { 0x184, 32, 0, 2, 4 }, { 0x186, 0, 32, 4, 4 },
                                        { 0x18A, 32, 32, 2, 4 }, { 0x1AC, 0, 64, 4, 2 }, { 0x1B0, 32, 64, 2, 2 },
                                        { 0x1EC, 0, 80, 4, 1 }, { 0x1F0, 32, 80, 2, 1 }, { 0, 0, 0, 0, 0 } };
#define SAMUS_X 136
#define SAMUS_Y 56

static void PutSamus(const UiClassicStatus* st) {
    const Piece* p = st->suitless ? kSamusSuitless : st->fullyPowered ? kSamusFull : kSamusPower;
    const int pal = st->suitless                             ? 3
                    : (st->suitMiscActivation & (1 << 5))    ? 2
                    : (st->suitMiscActivation & (1 << 4))    ? 1
                                                             : 0;
    for (; p->w; ++p)
        for (int j = 0; j < p->h * 8; ++j)
            for (int i = 0; i < p->w * 8; ++i) {
                const int t = p->tile + (j / 8) * 32 + i / 8 - OBJ_FIRST_TILE;
                if (t < 0 || (t + 1) * 32 > OBJ_CHARS) continue;
                const int c = TilePixel(sArt->obj + t * 32, i & 7, j & 7);
                if (c) Put(SAMUS_X + p->x + i, SAMUS_Y + p->y + j, FromBgr555((*p_sSamusWireframePal)[pal * 16 + c]));
            }
}

/* The line from a panel to its place on Samus: across, up or down, and across, over her drawing,
 * which is whole under it. */
static void PutLink(int x0, int y0, int bendX, int x1, int y1) {
    const uint16_t c = From32(UIC_MINT);
    Fill(x0 < bendX ? x0 : bendX, y0, abs(bendX - x0) + 1, 1, c);
    Fill(bendX, y0 < y1 ? y0 : y1, 1, abs(y1 - y0) + 1, c);
    Fill(x1 < bendX ? x1 : bendX, y1, abs(bendX - x1) + 1, 1, c);
    Fill(x1 - 1, y1 - 1, 3, 3, c);
}

/* Low energy: the lines of the grid behind everything, which have two colours, in amber or red. */
static void TintGrid(int danger) {
    const uint8_t* tile = sArt->bg + (T_GRID & 0x3FF) * 32;
    const uint16_t first = FromBgr555(BgColor(11, TilePixel(tile, 0, 0)));
    uint16_t second = first;
    for (int x = 1; x < 8 && second == first; ++x) second = FromBgr555(BgColor(11, TilePixel(tile, x, 0)));
    const bool swap = ((second >> 6) & 31) > ((first >> 6) & 31);
    const uint16_t light = swap ? second : first, dark = swap ? first : second;
    const uint16_t newLight = From32(danger == 2 ? UI_RAW32(132, 24, 24, 255) : UI_RAW32(123, 90, 8, 255));
    const uint16_t newDark = From32(danger == 2 ? UI_RAW32(57, 8, 8, 255) : UI_RAW32(49, 33, 0, 255));
    for (int y = 25; y < PIC_H; ++y)
        for (int x = 0; x < PIC_W; ++x) {
            uint16_t* p = PicAt(x, y);
            if (*p == light) *p = newLight;
            else if (*p == dark) *p = newDark;
        }
}

/* The panel of the downloaded maps; its boxes, title and button are drawn by RenderStatusView. */
#define MAPS_PANEL_Y 168

static void ComposeStatus(const UiClassicStatus* st) {
    /* ENERGY, and the hexagons behind Samus. */
    PutTiles(0, 24, MAP_STATUS, 0, 1, 8, 3);
    PutTile(96, 32, MapAt(MAP_STATUS, 12, 2), -1); /* the slash between its numbers */
    for (int x = 64; x < 120; x += 8) PutTile(x, 40, MapAt(MAP_STATUS, 8, 3), -1);
    PutTiles(120, 40, MAP_STATUS, 9, 3, 10, 14);
    /* The last tile of their first row has the corner of the shut BOMB panel, in black. */
    for (int y = 40; y < 48; ++y)
        for (int x = 192; x < 200; ++x)
            if (*PicAt(x, y) == From32(UIC_BLACK)) *PicAt(x, y) = *PicAt(x + 8, y);

    int rows[G_COUNT] = { 0 };
    for (int i = 0; i < ITEM_COUNT; ++i) {
        const Item* it = &kItems[i];
        const Group* g = &kGroups[it->group];
        if (!ItemShown(st, it)) continue;
        const bool owned = ItemOwned(st, it);
        const bool hidden = it->hidden && !st->fullyPowered;
        const int y = g->y + 8 + rows[it->group]++ * 8;
        PutRow(g, y, hidden ? it->hidden : it->row, hidden ? it->hiddenCol : g->col,
               owned && !hidden && ((it->misc ? st->suitMiscActivation : st->beamBombsActivation) & it->flag));
        if (!owned) Dim(g->x + 8, y, g->w * 8 - 16, 8);
    }
    if (st->suitless) {
        PutTiles(0, kGroups[G_BEAM].y, MAP_SUITLESS, 0, 4, 8, 1);
        PutTiles(0, kGroups[G_BEAM].y + 8, MAP_SUITLESS, 0, 20, 8, 2);
    }
    if (MissilesShown(st)) {
        const Group* g = &kGroups[G_MISSILE];
        PutRow(g, g->y + 8, 27, 0, st->missiles > 0);
        PutTiles(g->x, g->y + 16, MAP_STATUS, 0, 28, g->w, 1);
        rows[G_MISSILE] = 2;
        if (st->maxSupers > 0) {
            PutRow(g, g->y + 24, 29, 0, st->supers > 0);
            PutTiles(g->x, g->y + 32, MAP_STATUS, 0, 30, g->w, 1);
            rows[G_MISSILE] = 4;
        }
    }
    if (BombShown(st)) {
        const Group* g = &kGroups[G_BOMB];
        const bool ball = (st->beamBombsActivation & BOMB_FLAG) && (st->suitMiscActivation & (1 << 6));
        PutRow(g, g->y + 8, 21, g->col, ball);
        if (!(st->beamBombs & BOMB_FLAG)) Dim(g->x + 8, g->y + 8, g->w * 8 - 16, 8);
        rows[G_BOMB] = 1;
        if (st->maxPowerBombs > 0) {
            PutRow(g, g->y + 16, 23, g->col, ball && st->powerBombs > 0);
            rows[G_BOMB] = 2;
        }
    }
    for (int i = 0; i < G_COUNT; ++i) {
        const Group* g = &kGroups[i];
        if (i == G_BEAM && st->suitless) continue;
        if (!rows[i]) {
            PutShut(st, i);
            continue;
        }
        PutPanelTiles(g, g->y, g->head, T_HEAD_L);
        PutPanelTiles(g, g->y + 8 + rows[i] * 8, g->foot, T_FOOT_L);
    }

    PutSamus(st);
    PutLink(62, 52, 84, 141, 95);
    if (rows[G_MISSILE]) PutLink(70, 116, 92, 141, 98);
    if (rows[G_BOMB]) PutLink(227, 32, 212, 160, 71);
    if (!st->suitless) PutLink(243, 68, 218, 159, 75);
    if (rows[G_MISC]) PutLink(243, 104, 212, 161, 85);

    PutPanel(0, MAPS_PANEL_Y, 40, 71);
}

/* --- MAP --------------------------------------------------------------------------------------- */

#define MAP_X 4
#define MAP_Y 48
#define MAP_W 312
#define MAP_H 188

/* The pause map's teal sides, over the map: the left one, stretched in its straight part, and its
 * mirror image on the right (the original's right side makes room for the small world map). The rest
 * of the picture under the bars is see-through. */
static void ComposeMap(void) {
    enum { TOP_ROWS = 9, FIRST = 1, LAST = 19 };
    Fill(MAP_X, MAP_Y, MAP_W, MAP_H, 0);
    int y = MAP_Y - 2, row = FIRST, extra = 0;
    while (y < PIC_H) {
        for (int col = 0; col < 4; ++col) {
            const uint16_t e = MapAt(MAP_FRAME, col, row);
            PutTile(col * 8, y, e, -1);
            PutTile(PIC_W - 8 - col * 8, y, (uint16_t)(e ^ 0x400), -1);
        }
        y += 8;
        if (row == TOP_ROWS && extra < 5) ++extra;
        else ++row;
        if (row > LAST) break;
    }
}

/* --- Drawing it -------------------------------------------------------------------------------- */

typedef struct {
    int page, lang;
    uint32_t items, flags;
} PicKey;
static PicKey sKey = { -1, 0, 0, 0 };
static bool sPicOk;

void UiClassic_DrawPage(int page, const UiClassicStatus* st) {
    PicTick();
    PicKey key = { page, -1, 0, (uint32_t)st->danger << 9 };
    if (page == UIC_PAGE_STATUS) {
        key.lang = st->lang;
        key.items = (uint32_t)st->beamBombs | ((uint32_t)st->beamBombsActivation << 8) | ((uint32_t)st->suitMisc << 16) |
                    ((uint32_t)st->suitMiscActivation << 24);
        key.flags |= (st->suitless ? 1u : 0u) | (st->fullyPowered ? 2u : 0u) | (st->showAll ? 4u : 0u) |
                    (st->maxMissiles ? 8u : 0u) | (st->missiles ? 16u : 0u) | (st->maxSupers ? 32u : 0u) |
                    (st->supers ? 64u : 0u) | (st->maxPowerBombs ? 128u : 0u) | (st->powerBombs ? 256u : 0u);
    }
    if (!sPicOk || memcmp(&key, &sKey, sizeof(key)) != 0) {
        /* The other pages take the art in whatever language it is in. */
        const int lang = page == UIC_PAGE_STATUS ? st->lang : sArtLang >= 0 ? sArtLang : 2;
        sPicOk = PicReady() && LoadArt(lang);
        if (sPicOk) {
            for (int y = 0; y < PIC_H; y += 8)
                for (int x = 0; x < PIC_W; x += 8) PutTile(x, y, T_GRID, -1);
            PutTabBar();
            if (page == UIC_PAGE_STATUS) ComposeStatus(st);
            else if (page == UIC_PAGE_MAP) ComposeMap();
            if (st->danger) TintGrid(st->danger);
            PicDone();
            sKey = key;
        }
    }
    if (page == UIC_PAGE_MAP) UiClassic_DrawRows(0, MAP_Y - 2, 0.2f); /* the rest goes over the map */
    else UiClassic_DrawRows(0, PIC_H, 0.2f);
}

void UiClassic_DrawRows(int y0, int y1, float depth) {
    if (!sPicOk) {
        if (depth < 0.3f) Draw2D_Rect(0.0f, (float)y0, depth, (float)PIC_W, (float)(y1 - y0), UIC_NAVY);
        return;
    }
#ifdef __3DS__
    Tex3DS_SubTexture sub = { .width = PIC_W, .height = (uint16_t)(y1 - y0), .left = 0.0f, .right = (float)PIC_W / TEX_W,
                              .top = 1.0f - (float)y0 / TEX_H, .bottom = 1.0f - (float)y1 / TEX_H };
    const C2D_Image img = { .tex = &sTex, .subtex = &sub };
    const C2D_DrawParams params = { .pos = { 0.0f, (float)y0, (float)PIC_W, (float)(y1 - y0) }, .depth = depth };
    /* The same bracket as the save states' picture (port_state_thumb.c). */
    C2D_Flush();
    PlatformGpu3DS_ResetSolidTexEnv();
    C2D_DrawImage(img, &params, NULL);
    C2D_Flush();
    PlatformGpu3DS_ResetSolidTexEnv();
#else
    (void)depth;
    Draw2D_SoftImage5551(sPic + y0 * PIC_W, PIC_W, y1 - y0, 0, y0);
#endif
}

/* One of the status screen's digits, drawn as runs of one colour. */
static void DrawDigit(int digit, int x, int y) {
    const uint8_t* tile = sArt->bg + (T_DIGIT_0 + digit) * 32;
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8;) {
            const int c = TilePixel(tile, i, j);
            int end = i + 1;
            while (end < 8 && TilePixel(tile, end, j) == c) ++end;
            if (c) Draw2D_Rect((float)(x + i), (float)(y + j), 0.45f, (float)(end - i), 1.0f, To32(BgColor(11, c)));
            i = end;
        }
}

/* `current` against the slash at `slashX`, `max` right after it, as the game does. */
static void DrawAmount(int slashX, int y, unsigned current, unsigned max) {
    int x = slashX - 8;
    do {
        DrawDigit((int)(current % 10), x, y);
        current /= 10;
        x -= 8;
    } while (current);
    unsigned pow = 1;
    while (max / pow >= 10) pow *= 10;
    for (x = slashX + 8; pow; pow /= 10, x += 8) DrawDigit((int)(max / pow % 10), x, y);
}

static void DrawFrame(int x, int y, int w, int h, uint32_t c) {
    Draw2D_Rect((float)x, (float)y, 0.46f, (float)w, 1.0f, c);
    Draw2D_Rect((float)x, (float)(y + h - 1), 0.46f, (float)w, 1.0f, c);
    Draw2D_Rect((float)x, (float)y, 0.46f, 1.0f, (float)h, c);
    Draw2D_Rect((float)(x + w - 1), (float)y, 0.46f, 1.0f, (float)h, c);
}

void UiClassic_DrawStatusNumbers(const UiClassicStatus* st) {
    if (!sPicOk || !sArt) return;
    DrawAmount(96, 32, st->energy, st->maxEnergy);
    const Group* m = &kGroups[G_MISSILE];
    if (MissilesShown(st)) {
        DrawAmount(m->x + 32, m->y + 16, st->missiles, st->maxMissiles);
        if (st->maxSupers > 0) {
            DrawAmount(m->x + 32, m->y + 32, st->supers, st->maxSupers);
            DrawFrame(m->x + 7, m->y + (st->ammoSelected ? 24 : 8), m->w * 8 - 14, 8, UIC_YELLOW);
        }
    }
    if (BombShown(st) && st->maxPowerBombs > 0)
        DrawAmount(kGroups[G_BOMB].x + 64, kGroups[G_BOMB].y + 16, st->powerBombs, st->maxPowerBombs);
}

int UiClassic_AmmoAt(const UiClassicStatus* st, int x, int y) {
    const Group* m = &kGroups[G_MISSILE];
    if (!MissilesShown(st) || x < m->x || x >= m->x + m->w * 8) return -1;
    if (y >= m->y + 4 && y < m->y + 24) return st->maxMissiles > 0 ? 0 : -1;
    if (y >= m->y + 24 && y < m->y + 44) return st->maxSupers > 0 ? 1 : -1;
    return -1;
}

/* The next item row shown, from item *i on (BOMB comes last): its place, and its bit. */
static bool NextItemRow(const UiClassicStatus* st, int* i, int rows[G_COUNT], int* x, int* y, int* w, bool* misc,
                        uint8_t* flag) {
    while (*i < ITEM_COUNT) {
        const Item* it = &kItems[(*i)++];
        const Group* g = &kGroups[it->group];
        if (!ItemShown(st, it)) continue;
        *x = g->x, *w = g->w * 8;
        *y = g->y + 8 + rows[it->group]++ * 8;
        *misc = it->misc;
        *flag = it->flag;
        return true;
    }
    if ((*i)++ > ITEM_COUNT || !BombShown(st)) return false;
    const Group* b = &kGroups[G_BOMB];
    *x = b->x, *w = b->w * 8, *y = b->y + 8;
    *misc = false;
    *flag = BOMB_FLAG;
    return true;
}

bool UiClassic_ItemAt(const UiClassicStatus* st, int x, int y, bool* misc, uint8_t* flag) {
    int rows[G_COUNT] = { 0 }, i = 0, rx, ry, rw;
    while (NextItemRow(st, &i, rows, &rx, &ry, &rw, misc, flag))
        if (x >= rx && x < rx + rw && y >= ry && y < ry + 8) return true;
    return false;
}

bool UiClassic_ItemRect(const UiClassicStatus* st, bool misc, uint8_t flag, int* x, int* y, int* w) {
    int rows[G_COUNT] = { 0 }, i = 0;
    bool m;
    uint8_t f;
    while (NextItemRow(st, &i, rows, x, y, w, &m, &f))
        if (m == misc && f == flag) {
            *x += 8, *w -= 16; /* inside the panel's sides */
            return true;
        }
    return false;
}

void UiClassic_DrawMapGrid(float x, float y, float w, float h, float originX, float originY, float tileSize,
                           float depth) {
    /* The tile is a frame of colour 4, one pixel thick, around colour 5; side by side they make
     * lines two pixels wide. */
    uint32_t line = UI_RAW32(8, 90, 16, 255), fill = UI_RAW32(32, 41, 32, 255);
    if (p_sMinimapTilesPal) {
        line = To32((*p_sMinimapTilesPal)[4]);
        fill = To32((*p_sMinimapTilesPal)[5]);
    }
    const float px = tileSize / 8.0f;
    Draw2D_Rect(x, y, depth, w, h, fill);
    for (int horizontal = 0; horizontal < 2; ++horizontal) {
        const float start = horizontal ? y : x, end = start + (horizontal ? h : w);
        const float origin = horizontal ? originY : originX;
        for (int cell = (int)floorf((start - origin) / tileSize); ; ++cell) {
            float a = origin + (float)cell * tileSize - px, b = a + 2.0f * px;
            if (a >= end) break;
            if (a < start) a = start;
            if (b > end) b = end;
            if (b <= a) continue;
            if (horizontal) Draw2D_Rect(x, a, depth + 0.01f, w, b - a, line);
            else Draw2D_Rect(a, y, depth + 0.01f, b - a, h, line);
        }
    }
}
