/*
 * The common half of the GPU renderer (docs/gpu-renderer-common.md): from
 * the GBA's VRAM, palettes, OAM and registers, works out what a frame draws
 * -- the tile atlas and its staged slots, the layer-map cells to redraw, the
 * sorted draw items, the haze, the WIDE view -- and leaves it for a backend
 * (port_gpu_internal.h). No graphics API in here.
 *
 * Split out of platform/3ds/source/port_gpu_renderer.c, the 3DS backend; the
 * history of everything below is in that file's log.
 */
#include "port_gpu_renderer.h"
#include "port_gpu_internal.h"
#include "port_gpu_vram.h"
#include "port_gpu_platform.h"
#include "port_stereo_depth.h"
#include "port_cutscene_depth.h"
#include "port_affine_subtile.h"   /* shared with tools/affine_probe */
#include "port_layer_fixes.h"
#include "port_sprite_depth_oam.h"
#include "port_haze.h"
#include "port_wide_view.h"
#include "port_scene_pictures.h"
#include "port_scene_sprites.h"
#include "port_debug_tools.h" /* PORT_DEBUG_TOOLS_ACTIVE */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef PORT_DEBUG_TOOLS_ACTIVE
#include <stdio.h>
/* Route every diagnostic line in this file through the GPU log stream (see
 * the same block in platform/3ds/source/port_gpu_renderer.c). */
#include "port_debug_log.h"
#define Port_DebugLog Port_DebugLog_Gpu
#endif

const PortGpuTex* gPortGpuAtlasTex;
const PortGpuTex* gPortGpuLayerTex[4];
const PortGpuTex* gPortGpuAffineBg2Tex;

/* Emulated GBA memory buffers (port/port_gba_mem.c). */
extern uint8_t gIoMem[];
extern uint8_t gVram[];
extern uint8_t gBgPltt[];
extern uint8_t gObjPltt[];
extern uint8_t gOamMem[];

/* Power-bomb explosion state, for the issue #28 circular-flash pass below.
 * Declared as raw bytes rather than via structs/power_bomb_explosion.h so
 * this file keeps not including any GBA-port header that would drag in the
 * conflicting uint32_t typedef alongside <3ds.h> (see port_ppu_mzm.c's header
 * note). Field offsets mirror struct PowerBomb
 * (include/structs/power_bomb_explosion.h):
 *   [0] uint8_t  animationState (PB_STATE_EXPLODING=3, PB_STATE_IMPLODING=4)
 *   [2] uint8_t  semiMinorAxis  (grows 4..159 while expanding, in screen px)
 *   [4] uint16_t xPosition      (sub-pixel world X of the epicentre)
 *   [6] uint16_t yPosition      (sub-pixel world Y) */
extern uint8_t gCurrentPowerBomb[];
extern uint16_t gBg1XPosition;
extern uint16_t gBg1YPosition;

bool sGpuRendererActive = false;
bool sInitialized = false;

/* BLDCNT effect applied at decode time for brighten/darken (effect 1, alpha
 * blend, is applied later at draw time via GPU blending instead -- see
 * kBlendAlpha in DrawItem). NONE/BRIGHTEN/DARKEN affect the palette-to-RGBA
 * conversion itself, so they're part of what makes a decoded tile unique.
 * BG layers are the exception: their tiles are decoded plain and the effect
 * is applied on the GPU when they are drawn (ConfigureFxTextureEnv). */
typedef enum { BRIGHT_ADJUST_NONE, BRIGHT_ADJUST_BRIGHTEN, BRIGHT_ADJUST_DARKEN } BrightAdjust;
TileCacheKey sCacheKeys[ATLAS_MAX_SLOTS];
int sCacheCount;
DrawItem sDrawItems[MAX_DRAW_ITEMS];
/* Added to every BG item's position while one layer is collected: the part of
 * the view's slide that layer does NOT take (see WideLayerShift). Zero for
 * sprites and whenever WIDE is off. */
static float sCollectOffX, sCollectOffY;
static int sDrawItemCount;
bool sAnyDirtySlot;
static int sLastObjItemCount;
static bool     sAffineBg2Active;         /* this frame is the supported case */
bool     sAffineBg2ComposePending; /* ComposeAffineBg2 due in the draw half */
static float    sAffineBg2InvScale;       /* screen px per texture px (256/PA) */
static float    sAffineBg2RefX, sAffineBg2RefY;      /* BG2X/BG2Y, texture px */
uint32_t sAffineBg2CharBase, sAffineBg2ScreenBase; /* gVram byte offsets */
bool sHazeActive; /* recomputed per frame in Port_GpuRenderer_RenderFrame */
int16_t sHazeRowDelta[HAZE_RT_H];
int sHazeRows = 160;
int sHazeMarginX, sHazeMarginY;
/* This frame's BG3 comes from its layer map (sLmTex[3]) instead of the
 * per-tile bake, and where in it: the scroll the strips start from and how
 * far the bake reaches past the GBA frame on the left / top. */
bool sHazeFromMap;
int sHazeMapScrollX, sHazeMapScrollY, sHazeMapEL, sHazeMapET;
static int16_t sHazeBakeHofs;

/* Set by Port_GpuRenderer_InvalidateAll (save-state load); forces the
 * RenderFrame settle window even with area/room/mode unchanged. */
static int sForcedSettleFrames;
/* Set by a settle-window frame, which empties the tile cache: the next frame
 * does it again, so it must wait for the GPU (Port_GpuRenderer_CollectNeedsIdleGpu). */
static bool sSettleResetPending;
typedef struct {
    uint32_t stamp;  /* frame it was drawn in (full width: a wrapped 16-bit
                      * stamp reads as "changed since" for half its cycle) */
    uint16_t entry;  /* tilemap entry drawn into the cell */
    uint16_t flags;  /* LM_CELL_* */
    int16_t slot;    /* atlas slot its tile was drawn from ... */
    uint16_t slotGen; /* ... under this sAtlasGen (a cache reset reassigns slots) */
    uint16_t used;   /* colour indices that tile uses (see sCacheUsedMask) */
    uint16_t pad;
} LayerMapCell;
/* Bumped whenever the tile cache is emptied, which reassigns every slot. */
static uint16_t sAtlasGen = 1;
/* Tile slots already known current this frame (bit per slot, cleared at the
 * start of each collection): a palette step reaches every cell of its bank,
 * and the slot only needs checking -- and redecoding -- for the first one. */
static uint32_t sSlotFreshThisFrame[ATLAS_MAX_SLOTS / 32];
typedef struct {
    uint32_t charBase;
    uint8_t bpp8;
} LayerMapState;
static LayerMapCell sLmCells[4][LM_ROWS][LM_COLS];
/* Frame the layer's tile data base or brightness last changed in: anything
 * drawn before it is stale. (Also a stamp rather than a counter, so it
 * cannot wrap around onto an old value.) */
static uint32_t sLmStateStamp[4];
static LayerMapState sLmState[4];
static uint32_t sLmBankHash[4][17];      /* per bank as last seen; [16] = full palette */
/* Low 16 bits of the frame each bank last changed colour in. A stamp, not a
 * per-frame "changed" flag: a cell that is out of view when its bank changes
 * (a room fading in from black) must still see the change when it scrolls
 * back in, or it keeps the old colours -- black tiles, until something else
 * redraws them. */
static uint32_t sLmBankStamp[4][17];
uint16_t sLmOps[4][LM_MAX_OPS];   /* cells to redraw: row * LM_COLS + col */
int16_t sLmOpSlot[4][LM_MAX_OPS]; /* atlas slot for each */
int sLmOpCount[4];
/* What the layer map looked at last frame, so the next one only has to look
 * at what can have changed (see CollectBgLayer). */
typedef struct {
    bool valid;
    uint32_t key;              /* everything that forces a full look when it changes */
    int startTileX, startTileY;
    int txLo, txHi, tyLo, tyHi; /* visible tile rect, screen tile coordinates */
    int rollRow;               /* next row of the rolling full re-check */
    uint32_t frame;            /* frame stamp it was taken on: must be the previous
                                * one, or changes in between went unseen */
} LayerMapScan;
static LayerMapScan sLmScan[4];
static PortGpuSubtex sLmSubtex[4];

/* Per-frame bookkeeping before a layer's cells are checked: stamp the layer
 * when its tile data base or brightness changed (nothing drawn under the old
 * one holds), and each palette bank that changed colour. */
typedef struct { uint32_t stampNow; int ops; } LayerMapPass;

static uint32_t sBgPalBankHash[16], sObjPalBankHash[16];
static uint32_t sBgPalFullHash, sObjPalFullHash;
static uint32_t sFrameStamp;

static LayerMapPass LayerMapBegin(int bg, uint32_t charBase, bool bpp8) {
    /* memset first: the struct has a padding byte, and memcmp compares it --
     * left as stack garbage it made the state "change" at random, redrawing
     * the whole map every few frames. */
    LayerMapState st;
    memset(&st, 0, sizeof(st));
    st.charBase = charBase;
    st.bpp8 = (uint8_t)bpp8;
    if (memcmp(&st, &sLmState[bg], sizeof(st)) != 0 || sLmStateStamp[bg] == 0) {
        sLmState[bg] = st;
        sLmStateStamp[bg] = sFrameStamp;
    }
    LayerMapPass pass = { sFrameStamp, 0 };
    for (int b = 0; b < 16; ++b) {
        if (sLmBankHash[bg][b] != sBgPalBankHash[b]) {
            sLmBankHash[bg][b] = sBgPalBankHash[b];
            sLmBankStamp[bg][b] = pass.stampNow;
        }
    }
    if (sLmBankHash[bg][16] != sBgPalFullHash) {
        sLmBankHash[bg][16] = sBgPalFullHash;
        sLmBankStamp[bg][16] = pass.stampNow;
    }
    return pass;
}

/* The BG3 haze pass (issue #29): measured 2026-09-05 at 8,45 ms of a 16,91 ms
 * frame when it composed 640-660 tiles into an offscreen target every frame
 * and blitted it back as one quad per scanline. What stayed: BG3 ripples once
 * into a target (sHazeRippleRT) and each eye draws one quad (17,77 -> 11,26
 * ms), and with the layer maps BG3's rows come straight from its map. The
 * per-tile bake into sHazeTex is the fallback for when the ripple target or
 * BG3's map could not be allocated: without the ripple target it is blitted
 * a scanline strip at a time. (The measurement modes -- no compose, pass off
 * -- were debug-menu switches and are gone.) */

#ifdef PORT_DEBUG_TOOLS_ACTIVE
int sDiagAffineDrawn[2], sDiagBlendDrawn[2];
static int sDiagSemiTransColl, sDiagAffineColl, sDiagMosaicColl, sDiagSemiTransX, sDiagSemiTransOam;
#endif
/* How many layer maps had cells redrawn this frame. Recorded per perf
 * sample. */
unsigned sLastLayerComposes;
/* Device pixels covered by the frame's quads, summed over every eye. See
 * where it is accumulated for why it exists. */
uint32_t sLastDrawnPixels;
HazeTile sHazeTiles[HAZE_MAX_TILES];
int sHazeTileCount;

/* O(1)-amortized tile cache lookup, replacing a linear scan over
 * sCacheKeys[0..sCacheCount) that used to run once per tile REFERENCE (not
 * per unique tile) -- up to ~2500-2700 references/frame in real gameplay,
 * each scanning up to a few hundred cache entries: the single largest CPU
 * cost in this renderer, confirmed the top suspect once correctness bugs
 * were fixed (see docs/3ds-port-gpu-renderer-status-2026-08-20.md section
 * 5.9). Open-chaining hash table. Unlike an earlier version of this cache,
 * the table (and the decoded atlas contents it points at) now PERSISTS
 * across frames instead of being wiped every frame -- see the big comment
 * on GetOrDecodeTileSlot below for why: resetting sCacheCount to 0 every
 * frame meant every one of a frame's few hundred *unique* tiles got
 * fully re-decoded (palette lookup + branch per pixel, 64 pixels/tile) on
 * every single frame even when the underlying VRAM tile data was identical
 * to the previous frame -- which is the common case (most tiles don't
 * animate frame-to-frame; only scroll registers change during normal
 * scrolling). That redundant redecoding, not draw-call count or atlas
 * upload size (see sections 7.1-7.3 of the doc), turned out to be the
 * dominant remaining CPU cost once those were fixed. */
enum { HASH_BUCKETS = 8192, HASH_MASK = HASH_BUCKETS - 1 };
static int32_t sHashBucketHead[HASH_BUCKETS];
static int32_t sHashChainNext[ATLAS_MAX_SLOTS];
/* ---- VRAM change stamps -------------------------------------------------
 * Whether a cached slot still matches VRAM used to be a memcmp of the tile's
 * bytes against a copy kept per slot, on every tile REFERENCE -- thousands a
 * frame, each touching two cold 32-byte lines (the tile and the copy), and
 * TileHasOpaquePixel read the tile a third time. On an Old 3DS, with no L2
 * cache, that memory traffic was most of the collection time.
 *
 * Now VRAM is compared against a shadow copy ONCE per frame, 32 bytes (one
 * 4bpp tile) at a time, in one linear pass. Each 32-byte chunk records the
 * frame it last changed in and whether it has any non-zero byte; a slot
 * records the frame it was decoded in. "Unchanged since decode" is then two
 * integer reads from small, hot arrays. Exactly as strict as the memcmp was:
 * a chunk's stamp moves whenever any of its bytes differ from the last frame,
 * and collection never runs while game code is writing VRAM. */
enum { VRAM_BYTES = 0x18000, VRAM_CHUNK_BYTES = 32, VRAM_CHUNKS = VRAM_BYTES / VRAM_CHUNK_BYTES };
/* Samus's close-up (issue #35) decompresses its graphics over the room's BG tiles at VRAM
 * 0x9000-0xAFFF and keeps the room's in EWRAM 0x1E000 until it puts them back. While it shows,
 * BG1 and BG2 read those tiles from the copy (BgTileOffset), so the WIDE margins show the room and
 * not the close-up's pixels. The copy gets chunks of its own past VRAM, diffed like VRAM. */
enum {
    CLOSE_UP_VRAM = 0x9000, CLOSE_UP_BYTES = 0x2000, CLOSE_UP_EWRAM = 0x1E000,
    CLOSE_UP_GFX_END = 0xE000, /* where its graphics end; the room's tiles from 0xB000 are not kept */
    TILE_CHUNKS = VRAM_CHUNKS + CLOSE_UP_BYTES / VRAM_CHUNK_BYTES,
    TILE_GONE = 0x7FFFFFE0, /* an offset that reads as a transparent tile */
};
static uint32_t sVramShadow[(VRAM_BYTES + CLOSE_UP_BYTES) / 4];
static uint32_t sChunkStamp[TILE_CHUNKS];   /* frame the chunk last changed in */
static uint8_t sChunkOpaque[TILE_CHUNKS];   /* any non-zero byte (colour index) */
/* The BGs (bits) whose close-up tiles come from the copy this frame. */
static unsigned sCloseUpTileBgs;
/* sFrameStamp (current frame; 0 = never diffed) is declared with the layer maps. */
/* BG-region chunks (the first 64KB: tile data and tilemaps) whose stamp is
 * this frame. OBJ tiles are left out: Samus's graphics are copied into OBJ
 * VRAM every frame, which would make every frame look like a BG change. */
static int sChunksChangedNow;
enum { VRAM_BG_CHUNKS = 0x10000 / 32 };

static void VramDiffBeginFrame(void) {
    const bool first = (sFrameStamp == 0);
    ++sFrameStamp;
    sChunksChangedNow = 0;
    const uint32_t* cur = (const uint32_t*)gVram;
    uint32_t* old = sVramShadow;
    for (int c = 0; c < VRAM_CHUNKS; ++c, cur += 8, old += 8) {
        /* Ask for the lines a few chunks ahead: a straight 192KB read is what
         * this pass is, and without a hint the Old 3DS (no L2) stalls on
         * every line in turn. */
        __builtin_prefetch(cur + 32);
        __builtin_prefetch(old + 32);
        const uint32_t diff = (cur[0] ^ old[0]) | (cur[1] ^ old[1]) | (cur[2] ^ old[2]) | (cur[3] ^ old[3]) |
                              (cur[4] ^ old[4]) | (cur[5] ^ old[5]) | (cur[6] ^ old[6]) | (cur[7] ^ old[7]);
        if (diff == 0 && !first) continue;
        memcpy(old, cur, VRAM_CHUNK_BYTES);
        sChunkStamp[c] = sFrameStamp;
        if (c < VRAM_BG_CHUNKS) ++sChunksChangedNow;
        sChunkOpaque[c] = (cur[0] | cur[1] | cur[2] | cur[3] | cur[4] | cur[5] | cur[6] | cur[7]) != 0;
    }
    /* The close-up's copy of the room's tiles: only while it is read. Its changes are not counted
     * in sChunksChangedNow, they always come with the VRAM writes of the close-up's load. */
    extern uint8_t gEwram[];
    extern int PortPpuMzm_CloseUpRoomTilesSaved(void);
    const unsigned bgsBefore = sCloseUpTileBgs;
    sCloseUpTileBgs = PortPpuMzm_CloseUpRoomTilesSaved() ? (1u << 1) | (1u << 2) : 0u;
    if (sCloseUpTileBgs != bgsBefore) {
        /* Every cell of those layers may show a tile from the other source now. */
        for (int bg = 1; bg <= 2; ++bg) sLmStateStamp[bg] = sFrameStamp;
    }
    if (!sCloseUpTileBgs) return;
    cur = (const uint32_t*)(gEwram + CLOSE_UP_EWRAM);
    for (int c = VRAM_CHUNKS; c < TILE_CHUNKS; ++c, cur += 8, old += 8) {
        const uint32_t diff = (cur[0] ^ old[0]) | (cur[1] ^ old[1]) | (cur[2] ^ old[2]) | (cur[3] ^ old[3]) |
                              (cur[4] ^ old[4]) | (cur[5] ^ old[5]) | (cur[6] ^ old[6]) | (cur[7] ^ old[7]);
        if (diff == 0 && sChunkStamp[c] != 0) continue;
        memcpy(old, cur, VRAM_CHUNK_BYTES);
        sChunkStamp[c] = sFrameStamp;
        sChunkOpaque[c] = (cur[0] | cur[1] | cur[2] | cur[3] | cur[4] | cur[5] | cur[6] | cur[7]) != 0;
    }
}

/* Where BG `bg`'s tile at VRAM `byteOffset` is read from: VRAM, or during the close-up the
 * room's copy of it (an offset past VRAM), or nowhere (TILE_GONE, transparent). */
static inline uint32_t BgTileOffset(int bg, uint32_t byteOffset) {
    if (!((sCloseUpTileBgs >> bg) & 1u) || byteOffset < CLOSE_UP_VRAM || byteOffset >= CLOSE_UP_GFX_END)
        return byteOffset;
    if (byteOffset < CLOSE_UP_VRAM + CLOSE_UP_BYTES) return byteOffset - CLOSE_UP_VRAM + VRAM_BYTES;
    return TILE_GONE;
}

/* The bytes of the tile at `byteOffset` (from BgTileOffset, or a plain VRAM offset). */
static inline const uint8_t* TileBytes(uint32_t byteOffset) {
    extern uint8_t gEwram[];
    if (byteOffset < VRAM_BYTES) return gVram + byteOffset;
    return gEwram + CLOSE_UP_EWRAM + (byteOffset - VRAM_BYTES);
}

/* Latest change stamp over the chunks a tile at byteOffset spans (two for an
 * 8bpp tile). Offsets past VRAM (an 8bpp tile index running off the end)
 * read as never changed. */
static inline uint32_t TileChangeStamp(uint32_t byteOffset, bool bpp8) {
    const uint32_t c = byteOffset / VRAM_CHUNK_BYTES;
    uint32_t stamp = (c < TILE_CHUNKS) ? sChunkStamp[c] : 0u;
    if (bpp8 && c + 1 < TILE_CHUNKS && sChunkStamp[c + 1] > stamp) stamp = sChunkStamp[c + 1];
    return stamp;
}

/* Frame each tile slot was last decoded in (see VramDiffBeginFrame). */
static uint32_t sCacheDecodeStamp[ATLAS_MAX_SLOTS];
/* Colour indices a 4bpp slot's tile actually uses (bit per index; 0xFFFF for
 * 8bpp, where it is not tracked). A palette step that only changes colours a
 * tile does not use leaves that tile exactly as it was. */
static uint16_t sCacheUsedMask[ATLAS_MAX_SLOTS];

/* ---- BG palette colour stamps ---------------------------------------------
 * The frame each of the 256 BG palette entries last changed in, from a
 * per-frame compare against last frame's palette. Palette animations change
 * a few entries of one bank (a glow, a light); with these a layer-map cell or
 * atlas slot is stale only if a colour its tile uses changed, not whenever
 * anything in its bank did. */
/* The BG palette every BG tile is decoded from, and the one the change
 * stamps and hashes follow: the palette itself, except the banks a palette
 * fade is being applied on the GPU for, which hold the game's source copy
 * (see PalFadeBeginFrame). */
static uint16_t sBgPalEff[256];
static uint16_t sBgPalPrev[256];
static uint32_t sBgPalColorStamp[256];

static void BgPaletteStampsBeginFrame(void) {
    const uint16_t* pal = sBgPalEff;
    for (int i = 0; i < 256; ++i) {
        if (pal[i] != sBgPalPrev[i] || sBgPalColorStamp[i] == 0) {
            sBgPalPrev[i] = pal[i];
            sBgPalColorStamp[i] = sFrameStamp;
        }
    }
}

/* Whether any colour in `used` (bits of bank `bank`; bit 0, transparent, is
 * ignored) changed after frame `since`. */
static inline bool BgColorsChangedSince(int bank, uint16_t used, uint32_t since) {
    const uint32_t* stamps = &sBgPalColorStamp[bank * 16];
    for (uint32_t m = used & 0xFFFEu; m != 0; m &= m - 1) {
        if (stamps[__builtin_ctz(m)] > since) return true;
    }
    return false;
}
/* Hash of the palette bytes actually sampled for this slot's last decode --
 * the bank's 32 bytes (16 colors) for a 4bpp tile, or the full 512-byte
 * palette (256 colors) for an 8bpp tile (which indexes the whole palette
 * directly, no banking). MISSING from an earlier version of this cache:
 * TileCacheKey only stores `palBank`, a numeric index, never the actual
 * RGB content living at that bank -- so a hash hit only proved the same
 * VRAM tile GRAPHIC (pixel indices) was being reused with the same bank
 * NUMBER, never that the bank still held the same COLORS. GBA games
 * routinely reuse the same generic tile shapes across many rooms while
 * loading a different palette per room into the same bank slots -- exactly
 * this project's case (confirmed on hardware: after the cache was made
 * persistent, only the room just re-entered showed correctly, forcing a
 * fresh decode with its own palette; every other already-visited room
 * stayed rendered with whichever room's palette had been cached first for
 * that tile+bank combination, appearing black when that first cached
 * palette happened to be a dark one).
 *
 * A first fix stored and memcmp'd the raw palette bytes per slot (up to
 * 512 bytes) on EVERY tile reference (not just unique tiles -- up to
 * ~2500+ references/frame), which showed up as real cost in
 * GPUTIME collectMs on hardware. The palette bytes being compared are the
 * same for every reference sharing a (bpp, bank) this frame (gBgPltt/
 * gObjPltt don't change mid-frame), so hashing each relevant bank ONCE per
 * frame (see sBgPalBankHash/sBgPalFullHash/sObjPalBankHash/sObjPalFullHash
 * in Port_GpuRenderer_RenderFrame) and comparing that 4-byte hash per
 * reference instead is far cheaper while catching the exact same staleness
 * condition -- a 32-bit FNV-1a hash collision between two genuinely
 * different palettes is astronomically unlikely for this program's actual
 * palette value space, an accepted tradeoff (same one any hash-based cache
 * makes) for cutting a >100KB/frame memcmp bill down to a few thousand
 * integer compares. */
uint32_t sCachePalHash[ATLAS_MAX_SLOTS];
/* evy (0..16) used the last time this slot was decoded, only meaningful
 * when the slot's brightAdjust != NONE. NOT part of the hash key (see
 * TileCacheKey's comment) -- checked as a second staleness condition
 * alongside the source-bytes memcmp in GetOrDecodeTileSlot, redecoding the
 * SAME slot in place when it no longer matches instead of minting a new
 * one, so a fade (evy changing every frame) can't exhaust the atlas. */
uint8_t sCacheEvy[ATLAS_MAX_SLOTS];
/* Bitmask of tile-rows actually written to the atlas THIS frame (a cache
 * hit with unchanged source bytes writes nothing) -- ATLAS_MAX_SLOTS/
 * ATLAS_TILES_PER_ROW is exactly 64 rows, so one bit per row fits a single
 * uint64_t. Lets the upload at the end of RenderFrame transfer only the
 * rows that actually changed. A single min..max CONTIGUOUS RANGE (an
 * earlier version of this) looked sufficient but wasn't: once the cache
 * persists across frames, a frame can touch a low-numbered row (an
 * in-place redecode of some old, still-referenced slot -- an animated
 * tile, or a stale palette/evy) and a high-numbered row (a genuinely new
 * tile, appended at the current sCacheCount) in the SAME frame, and a
 * min..max range covering both ends up spanning nearly the WHOLE atlas
 * even though only two 8px rows actually changed. Confirmed on hardware:
 * GPUTIME's new tile/upload split (see PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC's
 * comment) showed the tile-collection work itself costing ~1ms/frame while
 * the "only transfer the dirty rows" atlas upload still cost ~20ms/frame --
 * the range-based version wasn't actually narrow in practice. A bitmask +
 * transferring each contiguous RUN of set bits separately fixes this
 * properly instead of guessing at a better single range. */
uint64_t sDirtyRowMask[(ATLAS_SLOT_ROWS + 63) / 64];

static inline void MarkAtlasRowDirty(int row) {
    sDirtyRowMask[row >> 6] |= (1ull << (row & 63));
}

/* Tiles decoded during collection are staged here, not written to the atlas:
 * collection runs before C3D_FrameBegin, overlapping the GPU still drawing
 * the previous frame, and a slot redecoded in place (an OBJ tile the game
 * reloaded with other graphics, an animated tile) would change under that
 * frame's feet. The right eye is drawn last, so it was the one that showed
 * the next frame's -- or another sprite's -- graphics for a frame: the 3D
 * "flashes". AtlasApplyStaged copies them in once the GPU is done. One entry
 * per slot (a slot decoded twice keeps the last), so it never overflows. */
AtlasTexel sStageTexels[ATLAS_MAX_SLOTS][64];
int16_t sStageSlot[ATLAS_MAX_SLOTS];
int16_t sStageIndex[ATLAS_MAX_SLOTS]; /* per slot: its entry, or -1 */
int sStageCount;

static inline AtlasTexel* StageSlot(int slot) {
    int i = sStageIndex[slot];
    if (i < 0) {
        i = sStageCount++;
        sStageIndex[slot] = (int16_t)i;
        sStageSlot[i] = (int16_t)slot;
    }
    return sStageTexels[i];
}


/* Work counters for the perf recorder (PERF_COUNT_*, platform_gpu_3ds.h),
 * handed over once per frame at the end of Port_GpuRenderer_CollectFrame. */
static uint32_t sPerfCount[8];
static inline uint32_t TicksToUs(uint64_t ticks) { return PortGpu_TicksToUs(ticks); }



/* Per-frame palette hashes (see sCachePalHash's comment): computed ONCE per
 * frame in Port_GpuRenderer_RenderFrame from gBgPltt/gObjPltt, then reused
 * by every tile reference that frame instead of re-hashing/re-comparing
 * palette bytes per reference. Bank hashes cover the 16 four-bit banks (32
 * bytes/16 colors each); full hashes cover the whole 512-byte/256-color
 * palette (what an 8bpp tile, which doesn't bank, actually samples from). */
static inline uint32_t HashBytes(const uint8_t* data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) h = (h ^ data[i]) * 16777619u;
    return h;
}

static inline uint32_t HashTileCacheKey(const TileCacheKey* k) {
    uint32_t h = k->byteOffset;
    h = h * 2654435761u + ((uint32_t)k->bpp8 | ((uint32_t)k->palBank << 1) | ((uint32_t)k->hflip << 9) |
                            ((uint32_t)k->vflip << 10) | ((uint32_t)k->isObj << 11) |
                            ((uint32_t)k->brightAdjust << 12));
    h ^= h >> 15;
    return h & HASH_MASK;
}

static inline bool TileCacheKeyEqual(const TileCacheKey* a, const TileCacheKey* b) {
    return a->byteOffset == b->byteOffset && a->bpp8 == b->bpp8 && a->palBank == b->palBank &&
           a->hflip == b->hflip && a->vflip == b->vflip && a->isObj == b->isObj &&
           a->brightAdjust == b->brightAdjust;
}

/* Counting/bucket sort replacing qsort() for draw-order. sortKey only ever
 * takes values in [0, 34] ((3-priority)*10 + tiebreak, tiebreak in [0,4] --
 * see CollectBgLayer/CollectSprite), so an O(n) bucket pass beats qsort's
 * O(n log n) with its per-comparison indirect call, and -- unlike qsort,
 * which never guaranteed stability -- this preserves insertion order within
 * a bucket, which OBJ same-priority draw order actually depends on (lower
 * OAM index on top, via back-to-front iteration order -- see CollectSprite's
 * comment). */
enum { SORT_KEY_BUCKETS = 35 };
static int32_t sBucketHead[SORT_KEY_BUCKETS];
static int32_t sBucketTail[SORT_KEY_BUCKETS];
static int32_t sBucketNext[MAX_DRAW_ITEMS];
static int32_t sOpaqueOrder[MAX_DRAW_ITEMS];
static int sOpaqueCount;
static int32_t sBlendOrder[MAX_DRAW_ITEMS];
static int sBlendCount;
/* True back-to-front draw sequence across BOTH opaque and blend items
 * together, in real GBA sortKey order -- see the single merged draw loop in
 * Port_GpuRenderer_RenderFrame for why this exists instead of the old
 * opaque-pass-then-blend-pass split. */
int32_t sDrawOrder[MAX_DRAW_ITEMS];
int sDrawOrderCount;

/* GBA sprite shape/size -> pixel dimensions (attr0 bits14-15 = shape,
 * attr1 bits14-15 = size). Same table as port/ppu/src/mode1.c's
 * mode1_obj_widths/heights -- duplicated here rather than shared because
 * that file's tables are static/internal to the CPU renderer and this
 * module intentionally doesn't reach into it (independent, swappable
 * renderer backends behind the same PPU memory). */
static const uint8_t kObjWidths[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const uint8_t kObjHeights[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

/* Stereo depth lives in port_stereo_depth.c as a pure function of register
 * state, so platform/3ds/tests/stereo_depth_test.c can enumerate the whole
 * input space on the host -- no GPU, no 3DS, no ROM. Every past depth bug
 * (the split crate, the torn ramp, the column in front of Samus) is a
 * property of that mapping, not of the drawing, so that is where new rules
 * belong. Building the state here once per frame is all this file does. */
PortStereoDepthState sDepthState;

/* True for the current frame when a door footprint (see port_ppu_mzm.c) is
 * within the view box, so the per-tile path must run to pull the doorway onto
 * one plane. Cleared otherwise, leaving every position to the layer map. */
static bool sDoorDepthOnScreen = false;

extern int Port_Hud_GetOamCount(void);

/* The game's gBgPointersAndDimensions: the room's decompressed block maps and
 * clipdata size. Declared by hand -- this file stays out of the game headers --
 * once, for every user below. */
extern struct {
    struct { uint16_t* pDecomp; uint16_t width; uint16_t height; } backgrounds[3];
    uint16_t* pClipDecomp;
    uint16_t clipdataWidth;
    uint16_t clipdataHeight;
} gBgPointersAndDimensions;

/* Room the correction list was last selected for. Re-selecting on every frame
 * would rescan the whole list for nothing; the room only changes on a door. */
static int sFixArea = -1, sFixRoom = -1;

/* Same, for the door-footprint rects. Kept separate from sFixArea/sFixRoom so
 * it still refreshes on a stock build with no correction list compiled in. */
static int sDoorArea = -1, sDoorRoom = -1;

static void UpdateDoorDepthRoom(void) {
    extern uint8_t gCurrentArea;
    extern uint8_t gCurrentRoom;
    if ((int)gCurrentArea == sDoorArea && (int)gCurrentRoom == sDoorRoom) return;
    sDoorArea = (int)gCurrentArea;
    sDoorRoom = (int)gCurrentRoom;
    extern void PortPpuMzm_SetDoorDepthRoom(int area, int room);
    PortPpuMzm_SetDoorDepthRoom(sDoorArea, sDoorRoom);
}

static void UpdateLayerFixRoom(void) {
    if (!PortLayerFix_Present()) return;

    extern uint8_t gCurrentArea;
    extern uint8_t gCurrentRoom;
    if ((int)gCurrentArea == sFixArea && (int)gCurrentRoom == sFixRoom) return;
    sFixArea = (int)gCurrentArea;
    sFixRoom = (int)gCurrentRoom;

    /* The room's decompressed block maps, which is what each correction's
     * checksum is validated against. Only BG0..BG2 exist here -- BG3 is a
     * separate LZ77 backdrop and has no block map (src/room.c:454). */

    const uint16_t* data[4];
    uint16_t w[4], h[4];
    for (int bg = 0; bg < 4; ++bg) {
        if (bg < 3) {
            data[bg] = (const uint16_t*)gBgPointersAndDimensions.backgrounds[bg].pDecomp;
            w[bg] = gBgPointersAndDimensions.backgrounds[bg].width;
            h[bg] = gBgPointersAndDimensions.backgrounds[bg].height;
        } else {
            data[bg] = NULL; w[bg] = 0; h[bg] = 0;
        }
    }
    PortLayerFix_SetRoom(sFixArea, sFixRoom, data, w, h);
}

static void ComputeDepthState(uint16_t dispcnt) {
    extern int16_t gMainGameMode;
    extern uint8_t gSamusOnTopOfBackgrounds;
    /* Cutscene enum (include/constants/cutscene.h: MAKE_ENUM(int8_t, Cutscene)),
     * valid while GM_CUTSCENE renders. Declared by hand -- this file keeps out
     * of the game struct headers, same as gMainGameMode above. */
    extern signed char gCurrentCutscene;
    /* GM_DEMO (11): the title screen's demos run the same in-game frame. */
    sDepthState.inGameplay = (gMainGameMode == 4 || gMainGameMode == 11);
    sDepthState.samusOnTopOfBackgrounds =
        sDepthState.inGameplay && gSamusOnTopOfBackgrounds != 0;
    /* BG0 is the pop-forward overlay layer for menus / dialogs / the pause
     * map -- i.e. everywhere outside gameplay EXCEPT the scene-art cutscenes,
     * which draw full-screen artwork on their BGs while the caption is OBJ:
     *   1  GM_INTRO            (opening story: portraits + Zero-Suit scene
     *                           on BG0/BG1, story text and ship are OBJ)
     *   7  GM_CHOZODIA_ESCAPE  ("mission accomplished" over the blue ship)
     *   9  GM_TOURIAN_ESCAPE   (post-escape montage: rooms exploding, the
     *                           ship leaving, and the closing story text)
     *   10 GM_CUTSCENE         (in-game story cutscenes: Kraid rising, ...)
     * Those get the cutsceneArt mapping instead: BGs spread by raw priority
     * (no 0/1 merge -- that merge is a gameplay-room rule and here it just
     * flattens the parallax), caption OBJ pops forward, actor OBJ on the
     * play plane. See PortStereoDepth_BgTierForPriority / _ObjTier. */
    switch (gMainGameMode) {
        case 1:
        case 7:
        case 9:
        case 10:
            sDepthState.bg0IsOverlayText = false;
            sDepthState.cutsceneArt = true;
            /* Scene id for the optional per-cutscene override list
             * (port_cutscene_depth.h). gCurrentCutscene is only meaningful for
             * GM_CUTSCENE (10); SceneFromGame ignores it for 1/7/9. */
            sDepthState.cutsceneScene = (uint8_t)PortCutsceneDepth_SceneFromGame(
                gMainGameMode, (int)gCurrentCutscene);
            {
                /* Montage page index -- lives behind port_ppu_mzm.c's game
                 * headers, same hand-declared extern style as gCurrentCutscene. */
                extern int PortPpuMzm_CutsceneStage(void);
                sDepthState.cutsceneStage = (uint8_t)PortPpuMzm_CutsceneStage();
            }
            break;
        default:
            sDepthState.bg0IsOverlayText = !sDepthState.inGameplay;
            sDepthState.cutsceneArt = false;
            sDepthState.cutsceneScene = 0;
            sDepthState.cutsceneStage = 0;
            break;
    }
    /* Two-plane flatten for depthless screens (see flatMenu): content
     * forward, backdrop back. GM_FILE_SELECT (3): backdrop is BG3 only, so
     * the split is at priority 3. GM_CREDITS (8): the crew text alternates
     * BG0/BG1 while the Chozo wall is BG2/BG3, so the split is at priority
     * 2 -- all text forward, all wall back. */
    if (gMainGameMode == 3) {
        sDepthState.flatMenu = true;
        sDepthState.flatMenuBackdropPrio = 3;
    } else if (gMainGameMode == 0) {
        /* GM_SOFT_RESET: the EU language select is BG3 alone at priority 3,
         * which the priority tiers send to the far plane (the list sank into
         * the screen and its shifted edges showed). Nothing here is a
         * backdrop, so a split above every priority keeps all of it on the
         * content plane, like the file select's text. */
        sDepthState.flatMenu = true;
        sDepthState.flatMenuBackdropPrio = 4;
    } else if (gMainGameMode == 8) {
        sDepthState.flatMenu = true;
        sDepthState.flatMenuBackdropPrio = 2;
    } else {
        sDepthState.flatMenu = false;
        sDepthState.flatMenuBackdropPrio = 0;
    }
    for (int bg = 0; bg < 4; ++bg) {
        sDepthState.priority[bg] =
            (uint8_t)(((uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8))) & 3u);
    }
    /* Which sub-scene of a montage cutscene this frame is: BG enable + the
     * four priorities. Only used when cutsceneArt; harmless otherwise. */
    sDepthState.cutsceneLayout = sDepthState.cutsceneArt
        ? PortCutsceneDepth_LayerSignature(dispcnt, sDepthState.priority)
        : 0;
    UpdateLayerFixRoom();
    UpdateDoorDepthRoom();

    /* Invalidate the content caches on any room/area/mode change, and keep
     * them invalidated for a SETTLE WINDOW afterwards. A transition takes
     * several frames to fully land -- screenmap, then tile graphics, then
     * palettes, each its own DMA -- and any frame sampled mid-way lets stale
     * VRAM match a stale cache entry, so a cached layer bakes in the
     * previous screen (file-select text, the intro starfield over the whole
     * frame, another room's scenery -- confirmed from a hardware GPUDIAG log
     * where the compose ran with dec=0, i.e. trusting the atlas completely
     * while the atlas was still stale). One clean frame is not enough; a
     * dozen covers the whole multi-DMA settle and is invisible under the
     * transition fade. */
    {
        extern uint8_t gCurrentArea;
        extern uint8_t gCurrentRoom;
        static int sCacheRoomArea = -1, sCacheRoomNum = -1, sCacheGameMode = -1;
        static int sCacheSettleFrames;
        if ((int)gCurrentArea != sCacheRoomArea || (int)gCurrentRoom != sCacheRoomNum ||
            (int)gMainGameMode != sCacheGameMode) {
            sCacheRoomArea = (int)gCurrentArea;
            sCacheRoomNum = (int)gCurrentRoom;
            sCacheGameMode = (int)gMainGameMode;
            sCacheSettleFrames = 16;
        }
        if (sForcedSettleFrames > sCacheSettleFrames) sCacheSettleFrames = sForcedSettleFrames;
        if (sForcedSettleFrames > 0) --sForcedSettleFrames;
        if (sCacheSettleFrames > 0) {
            --sCacheSettleFrames;
            sSettleResetPending = true; /* the next frame resets again: see CollectNeedsIdleGpu */
            /* Per-tile cache too: it normally persists (OBJ + fallbacks) but
             * across a transition its stale entries are exactly the problem.
             * Clearing it costs one frame of redecode, hidden by the fade. */
            for (int i = 0; i < HASH_BUCKETS; ++i) sHashBucketHead[i] = -1;
            sCacheCount = 0;
            ++sAtlasGen;
        }
    }

    /* Whether a doorway is actually on screen this frame. Only then does the
     * per-tile path have to run for the door depth pull; walking away from
     * the door leaves the layer map to draw everything. */
    sDoorDepthOnScreen = false;
    {
        extern int PortPpuMzm_DoorDepthCount(void);
        if (sDepthState.inGameplay && PortPpuMzm_DoorDepthCount() > 0) {
            extern void PortPpuMzm_ScreenOrigin(int* outX, int* outY);
            extern bool PortPpuMzm_DoorDepthInView(int bx0, int by0, int bx1, int by1);
            int ox = 0, oy = 0;
            PortPpuMzm_ScreenOrigin(&ox, &oy);
            /* px -> 16px blocks; the 240x160 frame spans ~16x11 blocks. The
             * WIDE view reaches past it -- up to twice the margin on the side
             * it slides toward -- and a door out there needs the pull too. */
            const int mx = 2 * PortWide_MarginX(), my = 2 * PortWide_MarginY();
            sDoorDepthOnScreen = PortPpuMzm_DoorDepthInView(
                (ox - mx) >> 4, (oy - my) >> 4, (ox + 240 + mx) >> 4, (oy + 160 + my) >> 4);
        }
    }

    /* Visible item tanks are animated tiles with no BG block-map entry, so
     * they cannot go through the layer-fix list; the renderer lifts them to
     * Samus's plane directly (see the tank-tile branch below). Rescanned
     * every frame so a hidden tank revealed by a shot is picked up the frame
     * its clipdata flips -- the scan is a cheap block-grid walk. */
    extern void PortPpuMzm_ScanRoomTanks(void);
    PortPpuMzm_ScanRoomTanks();
}

/* Whole-machine save-state load (port_save_state.c) just replaced VRAM,
 * palettes and every other decode input under the renderer's feet. Force the
 * same multi-frame cache rebuild a room transition gets -- the settle check
 * in RenderFrame keys on area/room/mode and would not trip when a reload
 * lands back in the same room. */
void Port_GpuRenderer_InvalidateAll(void) { sForcedSettleFrames = 24; }




bool Port_GpuRenderer_IsActive(void) { return sGpuRendererActive; }
void Port_GpuRenderer_SetActive(bool active) { sGpuRendererActive = active; }

PortGpuSubtex sSlotSubtexTable[ATLAS_MAX_SLOTS];

static void InitSlotSubtexTable(void) {
    /* FULL-texel edges (sx .. sx+n), not the half-texel inset
     * (sx+0.5 .. sx+n-0.5) these tables used to carry.
     *
     * The inset samples a span of n-1 texels for n screen pixels. At 1:1
     * that still lands on texel centres and is exact, which is why it went
     * unnoticed for as long as everything was 8x8. It stops being exact the
     * moment a quad is SCALED, and worse, the error depends on the span: at
     * 1.5x a 16-texel quad picks
     *     0 1 2 2 3 3 4 5 5 6 7 7 8 8 9 10 10 11 12 12 13 13 14 15
     * where two 8-texel quads covering the same 24 pixels pick
     *     0 1 1 2 3 3 4 4 5 6 6 7 8 9 9 10 11 11 12 12 13 14 14 15.
     * So one 16x16 block quad and the four 8x8 tile quads it replaces draw
     * DIFFERENT IMAGES, which is exactly what turning the block pass on and
     * off looked like on hardware (reported 2026-09-05) -- a correctness
     * bug in step A that had nothing to do with the tiles it fetched: the
     * addressing was verified identical across 12285 groups of a real
     * gameplay recording.
     *
     * Full-texel edges sample n texels for n pixels, so the texel sequence
     * depends only on the scale and not on how wide the quad is, and the
     * two agree at every display style. It is also more regular when
     * scaled -- the doubled texels land on a fixed period instead of
     * clustering. Nothing bleeds: with GPU_NEAREST every sample sits at a
     * pixel centre, which is strictly inside the span, never on the edge. */
    const float invU = 1.0f / (float)ATLAS_W;
    const float invV = 1.0f / (float)ATLAS_H;
    const float sh = ATLAS_UV_TIE_SHIFT;
    for (int slot = 0; slot < ATLAS_MAX_SLOTS; ++slot) {
        int sx = (slot % ATLAS_TILES_PER_ROW) * 8;
        int sy = (slot / ATLAS_TILES_PER_ROW) * 8;
        sSlotSubtexTable[slot] = (PortGpuSubtex){
            .width = 8,
            .height = 8,
            .u0 = ((float)sx + sh) * invU,
            .v0 = ((float)sy + sh) * invV,
            .u1 = ((float)(sx + 8) + sh) * invU,
            .v1 = ((float)(sy + 8) + sh) * invV,
        };
    }
}

void PortGpuCollect_Init(void) {
    InitSlotSubtexTable();
    for (int i = 0; i < HASH_BUCKETS; ++i) sHashBucketHead[i] = -1;
    sCacheCount = 0;
    memset(sStageIndex, 0xFF, sizeof(sStageIndex));
    sStageCount = 0;
}

/* GBA brightness increase/decrease on 5-bit channels, the same formula as
 * port/ppu/src/mode1.c's mode1_brighten/mode1_darken (GBATEK:
 * I = I +- I(or 31-I)*evy/16, truncating; evy pre-clamped 0..16). The atlas
 * texel already holds 5-bit channels, so this is the hardware's own
 * arithmetic with nothing to convert. */
static inline AtlasTexel ApplyBrighten(AtlasTexel color, int evy) {
    if ((color & 1u) == 0u) return color; /* transparent stays transparent */
    int r = (color >> 11) & 0x1F, g = (color >> 6) & 0x1F, b = (color >> 1) & 0x1F;
    r += ((31 - r) * evy) >> 4;
    g += ((31 - g) * evy) >> 4;
    b += ((31 - b) * evy) >> 4;
    if (r > 31) r = 31;
    if (g > 31) g = 31;
    if (b > 31) b = 31;
    return (AtlasTexel)((r << 11) | (g << 6) | (b << 1) | 1);
}

static inline AtlasTexel ApplyDarken(AtlasTexel color, int evy) {
    if ((color & 1u) == 0u) return color;
    int r = (color >> 11) & 0x1F, g = (color >> 6) & 0x1F, b = (color >> 1) & 0x1F;
    r -= (r * evy) >> 4;
    g -= (g * evy) >> 4;
    b -= (b * evy) >> 4;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return (AtlasTexel)((r << 11) | (g << 6) | (b << 1) | 1);
}

/* Frame-global BLDCNT/BLDALPHA/BLDY state, computed once per frame in
 * Port_GpuRenderer_RenderFrame and consumed by CollectBgLayer/CollectSprite
 * (to decide whether their layer needs brighten/darken at decode time or
 * gets flagged for the alpha-blend second pass) and by the draw loop (EVA
 * for the GPU blend constant). */
uint8_t sBldEffect;     /* 0=none, 1=alpha blend, 2=brighten, 3=darken */
uint16_t sIoBldcnt;
int sBldEva, sBldEvb, sBldEvy;
static bool sPalFadeOn;
static uint16_t sPalFadeBanks;     /* banks drawn from the source copy */
float sPalFadeA, sPalFadeB; /* the fade as out = in * A + B */
/* gpuFx given to items as they are allocated (AllocDrawItemSubtex). */
static uint8_t sPushFx;

/* The game's palette fade on one colour (ApplySpecialBackgroundFadingColor,
 * same arithmetic and wrap). */
enum { PAL_FADE_IN, PAL_FADE_FLASH, PAL_FADE_OUT, PAL_FADE_TOWARD_WHITE, PAL_FADE_TYPES };
static inline uint16_t PalFadeColor(int type, uint16_t c, int k) {
    int ch[3] = { c & 31, (c >> 5) & 31, (c >> 10) & 31 };
    for (int i = 0; i < 3; ++i) {
        const int v = ch[i];
        switch (type) {
            case PAL_FADE_IN: ch[i] = ((v * k) >> 5) & 31; break;
            case PAL_FADE_FLASH: ch[i] = (31 - (((31 - v) * k) >> 5)) & 31; break;
            case PAL_FADE_OUT: ch[i] = (v - ((v * k) >> 5)) & 31; break;
            default: ch[i] = (v + ((k * (31 - v)) >> 5)) & 31; break;
        }
    }
    return (uint16_t)(ch[0] | (ch[1] << 5) | (ch[2] << 10));
}

/* Whether bank `b` of the palette is exactly the fade of the source's.
 * Colour 0 is skipped: transparent in a tile (the backdrop is drawn from the
 * palette itself), and the game pokes it on its own (src/haze.c). */
static inline bool PalFadeBankMatches(const uint16_t* pal, const uint16_t* src, int b, int type, int k) {
    for (int i = b * 16 + 1; i < b * 16 + 16; ++i)
        if ((pal[i] & 0x7FFFu) != PalFadeColor(type, src[i], k)) return false;
    return true;
}

/* Works out this frame's effective BG palette (sBgPalEff) and whether a
 * palette fade is taken on the GPU. `allowed` is false whenever a BG layer
 * would not go through a layer map / the per-tile pass (see the caller). */
static void PalFadeBeginFrame(bool allowed) {
    extern uint8_t gEwram[];
    const uint16_t* pal = (const uint16_t*)gBgPltt;
    const uint16_t* src = (const uint16_t*)(gEwram + 0x35000 + 0x400); /* COLOR_DATA_BG_EWRAM2 */
    memcpy(sBgPalEff, pal, sizeof(sBgPalEff));
    sPalFadeOn = false;
    if (!allowed) return;

    /* Banks that differ from the source at all: only those say anything
     * about a fade. None -> no fade (or the identity step at its end). */
    uint16_t differ = 0;
    for (int b = 0; b < 16; ++b)
        for (int i = b * 16 + 1; i < b * 16 + 16; ++i)
            if ((pal[i] & 0x7FFFu) != (src[i] & 0x7FFFu)) { differ |= (uint16_t)(1u << b); break; }
    if (differ == 0) return;

    /* The same (palette, source) as last frame gives the same answer. */
    static bool sLastValid;
    static uint32_t sLastPalHash, sLastSrcHash;
    static int sLastType = -1, sLastK;
    static uint16_t sLastBanks;
    const uint32_t palHash = HashBytes((const uint8_t*)pal, 512);
    const uint32_t srcHash = HashBytes((const uint8_t*)src, 512);
    int bestType = -1, bestK = 0;
    uint16_t bestBanks = 0;
    if (sLastValid && palHash == sLastPalHash && srcHash == sLastSrcHash) {
        bestType = sLastType; bestK = sLastK; bestBanks = sLastBanks;
    } else {
        /* The type and step that explain the most differing banks. The
         * candidates are the ones that reproduce a changed colour of the
         * first two differing banks -- at most one differing bank may go
         * unexplained (below), so one of the two is a faded bank.
         *
         * Taken only if it explains every differing bank but at most one,
         * and at least two: outside a fade the source copy can be stale,
         * and a lone bank that happens to match (all black against any
         * source is IN at step 0) would push every tile of the others out
         * of the layer maps for nothing. Rendering would still be right --
         * a bank that matches is drawn exactly -- just slower. */
        int differCount = 0;
        for (int b = 0; b < 16; ++b) differCount += (differ >> b) & 1u;
        uint64_t candidates[PAL_FADE_TYPES] = { 0 }; /* bit k */
        int probes = 0;
        for (int b = 0; b < 16 && probes < 2; ++b) {
            if (!((differ >> b) & 1u)) continue;
            int i = b * 16 + 1;
            while ((pal[i] & 0x7FFFu) == (src[i] & 0x7FFFu)) ++i; /* the bank differs somewhere */
            for (int type = 0; type < PAL_FADE_TYPES; ++type)
                for (int k = 0; k <= 32; ++k)
                    if (PalFadeColor(type, src[i], k) == (pal[i] & 0x7FFFu)) candidates[type] |= 1ull << k;
            ++probes;
        }
        int bestHits = 0;
        for (int type = 0; type < PAL_FADE_TYPES; ++type) {
            for (int k = 0; k <= 32; ++k) {
                if (!((candidates[type] >> k) & 1u)) continue;
                uint16_t banks = 0;
                int hits = 0;
                for (int b = 0; b < 16; ++b) {
                    if (!PalFadeBankMatches(pal, src, b, type, k)) continue;
                    banks |= (uint16_t)(1u << b);
                    if ((differ >> b) & 1u) ++hits;
                }
                if (hits > bestHits) { bestHits = hits; bestType = type; bestK = k; bestBanks = banks; }
            }
        }
        if (bestHits < 2 || bestHits + 1 < differCount) bestType = -1;
        sLastValid = true;
        sLastPalHash = palHash;
        sLastSrcHash = srcHash;
        sLastType = bestType; sLastK = bestK; sLastBanks = bestBanks;
    }
    if (bestType < 0) return;

    for (int b = 0; b < 16; ++b)
        if ((bestBanks >> b) & 1u) memcpy(&sBgPalEff[b * 16 + 1], &src[b * 16 + 1], 15 * sizeof(uint16_t));
    sPalFadeOn = true;
    sPalFadeBanks = bestBanks;
    const float t = (float)bestK / 32.0f;
    switch (bestType) {
        case PAL_FADE_IN: sPalFadeA = t; sPalFadeB = 0.0f; break;
        case PAL_FADE_FLASH: sPalFadeA = t; sPalFadeB = 1.0f - t; break;
        case PAL_FADE_OUT: sPalFadeA = 1.0f - t; sPalFadeB = 0.0f; break;
        default: sPalFadeA = 1.0f - t; sPalFadeB = t; break;
    }
}

/* Frame-global window-clip state (WIN0 xor WIN1 -- see
 * Port_GpuRenderer_CanRenderFrame's scope note: two simultaneously-clipping
 * windows still fall back to CPU, so at most one of WIN0/WIN1 is ever the
 * source here), computed once per frame in Port_GpuRenderer_RenderFrame and
 * consumed by CollectBgLayer/CollectSprite (per-layer visibility) and the
 * draw loop (the scissor rect itself). sWinLeft/Top/Right/Bottom are in raw
 * GBA screen pixels (0..240, 0..160), converted to the render target's
 * scissor space at draw time. */
bool sWindowActive;
int sWinLeft, sWinTop, sWinRight, sWinBottom;
/* The window is clipped with the GPU scissor in the draw loop (only Samus's close-up sets it;
 * see where sWindowActive is computed). */
bool sForceWinScissor;
static WindowVis sLayerWinVis[5]; /* index 0-3 = BG0-3, 4 = OBJ, same layer-id convention as BldIsFirstTarget */

/* Power-bomb explosion circular flash (issue #28).
 *
 * On GBA the explosion darkens every BG via BLDCNT brightness-decrease
 * (BLDY) and carves a bright expanding "hole" out of it by resizing the
 * WIN1 rectangle every scanline via an HBlank DMA into REG_WIN1H. This port
 * emulates neither HBlank DMA nor per-scanline IO, so WIN1H stays frozen at
 * 0 -> the darken covers the whole screen uniformly and the circle never
 * appears ("la pantalla se pone oscura pero no se ve el brillo circular").
 *
 * Rather than reintroduce per-scanline work on the CPU, RenderFrame detects
 * the effect (DetectPowerBombFlash) from the live explosion state, draws the
 * scene at full brightness (sBldEffect forced to 0 so no darken is baked
 * into tiles, sWindowActive forced off so the zero-width WIN1 rect stops
 * clipping BG3), then in the per-eye pass lays a translucent-black annulus
 * over everything outside an ellipse centred on the epicentre -- the darken
 * and the bright hole, done entirely on the GPU as ~128 triangles. Fidelity
 * notes: the hole is a smooth ellipse, not GBA's stair-stepped per-line
 * shape; sprites outside the ellipse get dimmed too (GBA only darkens BGs);
 * BG3-outside-the-circle is not re-hidden. */
bool sPbFlashActive;
float sPbFlashCxGba, sPbFlashCyGba, sPbFlashRxGba, sPbFlashRyGba;
int sPbFlashEvy;

/* OBJ-window (OBJWIN, DISPCNT bit15) state: a second, mutually-exclusive-
 * with-sWindowActive clipping source (Port_GpuRenderer_CanRenderFrame
 * rejects the combination of OBJWIN with an actually-clipping WIN0/WIN1),
 * where "inside" is not a rectangle but the union of every live OBJ-mode-2
 * sprite's opaque pixels (confirmed occurring: the pause screen's suit-view
 * wireframe Samus reuses itself as an OBJWIN mask, see
 * docs/3ds-gpu-renderer-window-affine-mosaic-feasibility-2026-08-21.md's
 * OBJWIN section).
 *
 * A first attempt rendered this mask into the PICA200's stencil buffer
 * (extra GPU render-target format change + a stencil-write pre-pass +
 * GPU_EQUAL stencil-test draw passes) -- it built clean but rendered
 * garbled on real hardware/Azahar (see that section's "REVERTED" update),
 * most likely because this environment has no display to verify an
 * undocumented depth/stencil fixed-function interaction against before
 * shipping it. This version deliberately avoids the GPU stencil unit
 * entirely: the mask is rasterized on the CPU into a coarse 8x8-cell
 * coverage grid (sObjWinCovered, see ComputeObjWinMask) BEFORE
 * CollectBgLayer/CollectSprite run, and each candidate item's visibility is
 * resolved by a single grid lookup at COLLECTION time (see
 * ObjWinItemVisible) -- no second draw pass, no new render-target state, no
 * GPU feature this renderer hasn't already relied on elsewhere (VRAM/OAM
 * reads and a plain boolean array). Coarser than the stencil approach would
 * have been (8x8-cell granularity, not per-pixel; an affine mask sprite's
 * coverage is approximated as its whole rotated bounding box, not its exact
 * rotated silhouette -- see ComputeObjWinMask), but low-risk and reuses only
 * mechanisms already proven working in this file. */
static bool sObjWindowActive;
enum { OBJWIN_GRID_COLS = 240 / 8, OBJWIN_GRID_ROWS = 160 / 8 };
static bool sObjWinCovered[OBJWIN_GRID_ROWS][OBJWIN_GRID_COLS];

/* WININ/WINOUT per-layer bit -> WindowVis, for the single active window's
 * inside mask (WININ low byte for WIN0, high byte for WIN1) and the shared
 * WINOUT "outside any window" mask. Bit layout (GBATek): bits0-3 BG0-3,
 * bit4 OBJ, bit5 special-effect-enable (ignored -- see the existing
 * WindowCoversFullScreen comment on approximating this bit away, same
 * rationale extended from the gating-only case to the real-clip case here). */
static inline WindowVis ComputeLayerWinVis(uint8_t insideMask, uint8_t outsideMask, int layerBit) {
    bool in = ((insideMask >> layerBit) & 1u) != 0u;
    bool out = ((outsideMask >> layerBit) & 1u) != 0u;
    if (in && out) return WIN_VIS_ALWAYS;
    if (in) return WIN_VIS_INSIDE_ONLY;
    if (out) return WIN_VIS_OUTSIDE_ONLY;
    return WIN_VIS_NEVER;
}

/* True if `byteOffset` (into gVram) names a tile with at least one non-zero
 * (opaque) palette index. Deliberately raw/minimal -- just enough to
 * rasterize OBJWIN mask coverage (see ComputeObjWinMask), unlike
 * GetOrDecodeTileSlot's full decode (palette lookup, brighten/darken,
 * atlas write, caching): a mask tile's actual COLOR never matters, only
 * whether it has any opaque texel at all. */
/* From the per-frame VRAM pass (VramDiffBeginFrame) rather than the tile's
 * bytes. Past the end of VRAM counts as transparent. */
static inline bool TileHasOpaquePixel(uint32_t byteOffset, bool bpp8) {
    const uint32_t c = byteOffset / VRAM_CHUNK_BYTES;
    if (c >= TILE_CHUNKS) return false;
    if (sChunkOpaque[c]) return true;
    return bpp8 && c + 1 < TILE_CHUNKS && sChunkOpaque[c + 1];
}

/* Rasterizes every live OBJWIN sprite (attr0 objMode==2) into
 * sObjWinCovered, an 8x8-cell-granularity coverage grid over the 240x160
 * GBA screen -- called once per frame, before CollectBgLayer/CollectSprite,
 * only when sObjWindowActive. Mirrors CollectSprite's own OAM decode
 * (shape/size/position/flip/tile-mapping) closely enough to place tiles
 * correctly, but stays CPU-only and boolean: no atlas slot, no DrawItem, no
 * GPU state at all (see sObjWindowActive's comment for why that's
 * deliberate this time).
 *
 * Non-affine mask sprites get exact per-TILE coverage (a screen cell is
 * "covered" if the tile mapped to it has any opaque texel -- see
 * TileHasOpaquePixel); this matches the granularity CollectBgLayer/
 * CollectSprite already draw at, so it's not a coarser approximation than
 * the rest of this renderer's tile-atlas approach. Affine mask sprites
 * (the confirmed pause-screen wireframe case can rotate) instead mark their
 * entire rotated BOUNDING BOX as covered -- an intentionally coarser
 * approximation (a rotated silhouette's true shape is smaller than its
 * axis-aligned bounding box), accepted here to avoid re-deriving the same
 * inverse-affine-matrix machinery CollectSprite's drawable path already has
 * just to rasterize a boolean mask; revisit if a room turns up where this
 * over-covers noticeably. */
static void ComputeObjWinMask(bool obj1D) {
    memset(sObjWinCovered, 0, sizeof(sObjWinCovered));
    const uint16_t* oam = (const uint16_t*)gOamMem;
    const uint8_t* objBase = gVram + 0x10000u;

    for (int oamIndex = 0; oamIndex < 128; ++oamIndex) {
        uint16_t attr0 = oam[oamIndex * 4 + 0];
        uint16_t attr1 = oam[oamIndex * 4 + 1];
        uint16_t attr2 = oam[oamIndex * 4 + 2];

        bool isAffine = ((attr0 >> 8) & 1u) != 0u;
        if (((attr0 >> 9) & 1u) && !isAffine) continue; /* disabled (non-affine hidden bit) */
        uint8_t objMode = (uint8_t)((attr0 >> 10) & 3u);
        if (objMode != 2) continue; /* only OBJWIN mask sprites contribute */

        uint8_t shape = (uint8_t)((attr0 >> 14) & 3u);
        uint8_t size = (uint8_t)((attr1 >> 14) & 3u);
        if (shape == 3) continue;
        int width = kObjWidths[shape][size];
        int height = kObjHeights[shape][size];
        bool doubleSize = isAffine && (((attr0 >> 9) & 1u) != 0u);
        int boundsWidth = doubleSize ? width * 2 : width;
        int boundsHeight = doubleSize ? height * 2 : height;

        int y = attr0 & 0xFFu;
        if (y >= 160) y -= 256;
        int x = (int)(attr1 & 0x1FFu);
        if (x >= 240) x -= 512;
        if (y >= 160 || y + boundsHeight <= 0 || x >= 240 || x + boundsWidth <= 0) continue;

        if (isAffine) {
            /* Coarse approximation (see this function's header comment):
             * whole bounding box, no attempt at the rotated silhouette. */
            int cellX0 = x < 0 ? 0 : x / 8;
            int cellY0 = y < 0 ? 0 : y / 8;
            int cellX1 = (x + boundsWidth) > 240 ? 240 : x + boundsWidth;
            int cellY1 = (y + boundsHeight) > 160 ? 160 : y + boundsHeight;
            for (int cy = cellY0; cy * 8 < cellY1; ++cy) {
                for (int cx = cellX0; cx * 8 < cellX1; ++cx) sObjWinCovered[cy][cx] = true;
            }
            continue;
        }

        bool bpp8 = ((attr0 >> 13) & 1u) != 0;
        bool hflip = ((attr1 >> 12) & 1u) != 0;
        bool vflip = ((attr1 >> 13) & 1u) != 0;
        uint16_t baseTile = attr2 & 0x3FFu;
        const int bytesPerTile = bpp8 ? 64 : 32;
        int tilesW = width / 8;
        int tilesH = height / 8;

        for (int ty = 0; ty < tilesH; ++ty) {
            int destY = y + ty * 8;
            if (destY <= -8 || destY >= 160) continue;
            for (int tx = 0; tx < tilesW; ++tx) {
                int destX = x + tx * 8;
                if (destX <= -8 || destX >= 240) continue;
                int srcTx = hflip ? (tilesW - 1 - tx) : tx;
                int srcTy = vflip ? (tilesH - 1 - ty) : ty;
                uint16_t tileIndex;
                if (obj1D) {
                    tileIndex = (uint16_t)(baseTile + (srcTy * tilesW + srcTx) * (bpp8 ? 2 : 1));
                } else {
                    tileIndex = (uint16_t)(baseTile + srcTy * 32 + srcTx * (bpp8 ? 2 : 1));
                }
                uint32_t byteOffset = (uint32_t)(objBase - gVram) + (uint32_t)tileIndex * bytesPerTile;
                if (!TileHasOpaquePixel(byteOffset, bpp8)) continue;
                int cellX = destX / 8, cellY = destY / 8; /* destX/Y already tile-aligned to the 8px grid */
                if (cellX < 0 || cellX >= OBJWIN_GRID_COLS || cellY < 0 || cellY >= OBJWIN_GRID_ROWS) continue;
                sObjWinCovered[cellY][cellX] = true;
            }
        }
    }
}

/* Resolves a candidate item's OBJWIN visibility at COLLECTION time (no
 * draw-time GPU state involved -- see sObjWindowActive's comment): `layerVis`
 * is this item's layer's WININ/WINOUT-derived classification (from
 * sLayerWinVis, same as the WIN0/WIN1 rect mechanism uses), and
 * (screenX, screenY) is the item's GBA-screen-space position used to sample
 * sObjWinCovered. Only called when sObjWindowActive. */
static inline bool ObjWinItemVisible(WindowVis layerVis, float screenX, float screenY) {
    if (layerVis == WIN_VIS_ALWAYS) return true;
    if (layerVis == WIN_VIS_NEVER) return false;
    int cellX = (int)screenX / 8, cellY = (int)screenY / 8;
    if (cellX < 0) cellX = 0; else if (cellX >= OBJWIN_GRID_COLS) cellX = OBJWIN_GRID_COLS - 1;
    if (cellY < 0) cellY = 0; else if (cellY >= OBJWIN_GRID_ROWS) cellY = OBJWIN_GRID_ROWS - 1;
    bool covered = sObjWinCovered[cellY][cellX];
    return (layerVis == WIN_VIS_INSIDE_ONLY) ? covered : !covered;
}

/* Decodes one 8x8 tile (4bpp or 8bpp, GBA-packed) from `src` into this
 * slot's staging entry (see sStageTexels: plain row order, 8 texels a row;
 * AtlasApplyStaged swizzles it into sAtlasTexture.data, see kSwizzleLUT),
 * applying `pal`/`palBank`, flips, and (when this tile's layer is a
 * BLDCNT first-target and the active effect is brighten/darken) the
 * brightness adjustment. Records the frame it was decoded in, so a future
 * call can tell from the VRAM change stamps whether the underlying tile
 * changed (see GetOrDecodeTileSlot) without redecoding pixel-by-pixel, and
 * sets this slot's row bit in
 * sDirtyRowMask so the end-of-frame cache flush only covers the atlas
 * rows actually touched this frame. */
/* Writes one 8x8 tile's texels into one atlas slot, and nothing else -- no
 * cache bookkeeping, no dirty-row marking.
 *
 * Each slot is one 64-texel (8x8) block; blocks are stored row-major across
 * the atlas (ATLAS_TILES_PER_ROW blocks per block-row), the same layout
 * GX_TRANSFER_OUT_TILED(1) used to produce -- confirmed by the dirty-row
 * byte-offset math elsewhere in this file (row*8*rowBytes) already relying
 * on exactly this ordering. */
static uint16_t DecodeTileTexels(int slot, const uint8_t* src, bool bpp8, const uint16_t* pal, int palBank,
                             bool hflip, bool vflip, BrightAdjust brightAdjust) {
    AtlasTexel* blockBase = StageSlot(slot);

    if (!bpp8) {
        /* 4bpp: the 16 colours this tile can use, converted (and brightened /
         * darkened) once, then one table read per texel -- the per-texel
         * conversion made a palette animation's mass redecode the costliest
         * part of its frame. */
        AtlasTexel lut[16];
        lut[0] = 0; /* index 0 is transparent */
        for (int i = 1; i < 16; ++i) {
            AtlasTexel c = Bgr555ToRgba5551(pal[palBank * 16 + i], false);
            if (brightAdjust == BRIGHT_ADJUST_BRIGHTEN) c = ApplyBrighten(c, sBldEvy);
            else if (brightAdjust == BRIGHT_ADJUST_DARKEN) c = ApplyDarken(c, sBldEvy);
            lut[i] = c;
        }
        uint16_t used = 0;
        for (int row = 0; row < 8; ++row) {
            const uint8_t* rowSrc = src + (vflip ? (7 - row) : row) * 4;
            const uint32_t bits = PortGpu_GbaTileRow4(rowSrc);
            for (int col = 0; col < 8; ++col) used |= (uint16_t)(1u << ((bits >> (col * 4)) & 0x0Fu));
            AtlasTexel* dst = &blockBase[row * 8];
            if (!hflip) {
                for (int col = 0; col < 8; ++col) dst[col] = lut[(bits >> (col * 4)) & 0x0Fu];
            } else {
                for (int col = 0; col < 8; ++col) dst[col] = lut[(bits >> ((7 - col) * 4)) & 0x0Fu];
            }
        }
        return used;
    }

    for (int row = 0; row < 8; ++row) {
        int srcRow = vflip ? (7 - row) : row;
        AtlasTexel pixels[8];
        if (!bpp8) {
            const uint8_t* rowSrc = src + srcRow * 4;
            for (int col = 0; col < 8; ++col) {
                int srcCol = hflip ? (7 - col) : col;
                uint8_t byte = PortGpu_GbaByte(rowSrc, (uint32_t)(srcCol / 2));
                uint8_t idx = (srcCol & 1) ? (byte >> 4) & 0x0Fu : byte & 0x0Fu;
                pixels[col] = Bgr555ToRgba5551(pal[palBank * 16 + idx], idx == 0);
            }
        } else {
            const uint8_t* rowSrc = src + srcRow * 8;
            for (int col = 0; col < 8; ++col) {
                int srcCol = hflip ? (7 - col) : col;
                uint8_t idx = PortGpu_GbaByte(rowSrc, (uint32_t)srcCol);
                pixels[col] = Bgr555ToRgba5551(pal[idx], idx == 0);
            }
        }
        if (brightAdjust == BRIGHT_ADJUST_BRIGHTEN) {
            for (int col = 0; col < 8; ++col) pixels[col] = ApplyBrighten(pixels[col], sBldEvy);
        } else if (brightAdjust == BRIGHT_ADJUST_DARKEN) {
            for (int col = 0; col < 8; ++col) pixels[col] = ApplyDarken(pixels[col], sBldEvy);
        }
        for (int col = 0; col < 8; ++col) blockBase[row * 8 + col] = pixels[col];
    }
    return 0xFFFFu; /* 8bpp: colour use not tracked */
}

static void DecodeTileIntoSlot(int slot, const uint8_t* src, bool bpp8, const uint16_t* pal, int palBank,
                               bool hflip, bool vflip, BrightAdjust brightAdjust, uint32_t palHash) {
    sCacheUsedMask[slot] = DecodeTileTexels(slot, src, bpp8, pal, palBank, hflip, vflip, brightAdjust);
    sCacheDecodeStamp[slot] = sFrameStamp;
    ++sPerfCount[PERF_COUNT_TILE_DECODES];
    sCachePalHash[slot] = palHash;
    sCacheEvy[slot] = (brightAdjust != BRIGHT_ADJUST_NONE) ? (uint8_t)sBldEvy : 0;

    MarkAtlasRowDirty(slot / ATLAS_TILES_PER_ROW);
    sAnyDirtySlot = true;
}

/* Returns the atlas slot for this tile, decoding it only if needed. Unlike
 * an earlier version of this cache, entries PERSIST across frames (see the
 * comment on sHashBucketHead above) -- a hash hit means this exact (offset,
 * bpp, palette bank, flip, brightness) combination was decoded on some
 * earlier frame, but the underlying VRAM bytes might have changed since
 * (animated tiles: water, lava, etc.), so the tile's VRAM change stamp is
 * checked against the frame the slot was decoded in before trusting the
 * cached pixels (see VramDiffBeginFrame). */
static int GetOrDecodeTileSlot(uint32_t byteOffset, bool bpp8, const uint16_t* pal, int palBank, bool hflip,
                               bool vflip, bool isObj, BrightAdjust brightAdjust) {
    TileCacheKey key = {
        byteOffset,       (uint8_t)bpp8,   (uint8_t)(bpp8 ? 0 : palBank), (uint8_t)hflip,
        (uint8_t)vflip,   (uint8_t)isObj,  (uint8_t)brightAdjust,
    };
    const uint8_t* src = TileBytes(byteOffset);
    /* Precomputed once per frame (see sBgPalBankHash/sBgPalFullHash/
     * sObjPalBankHash/sObjPalFullHash) instead of hashing/comparing
     * palette bytes per reference -- see sCachePalHash's comment. */
    const uint32_t palHash =
        isObj ? (bpp8 ? sObjPalFullHash : sObjPalBankHash[palBank]) : (bpp8 ? sBgPalFullHash : sBgPalBankHash[palBank]);
    const uint8_t curEvy = (brightAdjust != BRIGHT_ADJUST_NONE) ? (uint8_t)sBldEvy : 0;
    ++sPerfCount[PERF_COUNT_TILE_LOOKUPS];
    uint32_t h = HashTileCacheKey(&key);
    for (int32_t i = sHashBucketHead[h]; i >= 0; i = sHashChainNext[i]) {
        if (!TileCacheKeyEqual(&sCacheKeys[i], &key)) continue;
        /* Stale if the underlying VRAM tile graphic changed (animated
         * tiles), or the palette bank's actual colors changed (rooms
         * commonly reuse the same tile shapes with a different palette
         * loaded into the same bank -- see sCachePalHash's comment), or --
         * for a brighten/darken tile -- evy changed since this exact slot
         * was last decoded (a fade ramping evy frame to frame). Any of the
         * three redecodes IN PLACE (same slot) rather than minting a new
         * one -- see TileCacheKey's comment for why the latter must never
         * allocate a fresh slot. */
        if (sCacheDecodeStamp[i] >= TileChangeStamp(byteOffset, bpp8) && sCachePalHash[i] == palHash &&
            sCacheEvy[i] == curEvy) {
            return i;
        }
        DecodeTileIntoSlot(i, src, bpp8, pal, palBank, hflip, vflip, brightAdjust, palHash);
        return i;
    }
    if (sCacheCount >= ATLAS_MAX_SLOTS - 1) { /* the last slot is LM_TRANSPARENT_SLOT */
        /* Cache exhausted (pathological frame with far more unique tiles
         * than the atlas holds) -- reuse slot 0 rather than overrun. Wrong
         * pixels for the overflowing tiles only, not a crash; extremely
         * unlikely given ATLAS_MAX_SLOTS=4096 vs. a realistic frame's few
         * hundred unique tiles, and the near-full proactive reset at the
         * top of Port_GpuRenderer_RenderFrame keeps this from being reached
         * by slow accumulation over a long play session. */
        return 0;
    }
    int slot = sCacheCount++;
    sCacheKeys[slot] = key;
    sHashChainNext[slot] = sHashBucketHead[h];
    sHashBucketHead[h] = slot;
    DecodeTileIntoSlot(slot, src, bpp8, pal, palBank, hflip, vflip, brightAdjust, palHash);
    return slot;
}

static inline int AllocDrawItemSubtex(const PortGpuSubtex* subtex, int sortKey) {
    if (sDrawItemCount >= MAX_DRAW_ITEMS) return -1;
    int idx = sDrawItemCount++;
    DrawItem* item = &sDrawItems[idx];
    item->img.tex = gPortGpuAtlasTex;
    item->img.subtex = subtex;
    item->sortKey = sortKey;
    item->screenFixed = false;
    item->gpuFx = sPushFx;

    sBucketNext[idx] = -1;
    if (sBucketHead[sortKey] < 0) sBucketHead[sortKey] = idx;
    else sBucketNext[sBucketTail[sortKey]] = idx;
    sBucketTail[sortKey] = idx;
    return idx;
}

static inline int AllocDrawItem(int slot, int sortKey) {
    return AllocDrawItemSubtex(&sSlotSubtexTable[slot], sortKey);
}

/* Size-carrying push. BuildDrawParams reads item->w/h for non-affine
 * items. */
static inline void PushItemSubtex(const PortGpuSubtex* subtex, float x, float y, float w, float h,
                                  int sortKey, int depthTier, bool blendAlpha, WindowVis winVis,
                                  bool isHud) {
    int idx = AllocDrawItemSubtex(subtex, sortKey);
    if (idx < 0) return;
    DrawItem* item = &sDrawItems[idx];
    item->x = x + sCollectOffX;
    item->y = y + sCollectOffY;
    item->w = w;
    item->h = h;
    item->angle = 0.0f;
    item->depthTier = (int8_t)depthTier;
    item->blendAlpha = blendAlpha;
    item->affine = false;
    item->winVis = winVis;
    item->isHud = isHud;
    item->plainEnv = false;
}

static inline void PushItem(int slot, float x, float y, int sortKey, int depthTier, bool blendAlpha,
                            WindowVis winVis, bool isHud) {
    PushItemSubtex(&sSlotSubtexTable[slot], x, y, 8.0f, 8.0f, sortKey, depthTier, blendAlpha, winVis,
                   isHud);
}

/* Affine OBJ variant: x,y is the subtile's already-transformed screen-space
 * CENTER (not top-left), w/h are the decomposed scaled subtile size (see
 * CollectSprite's affine path), and angle (radians) is the sprite's
 * decomposed rotation -- consumed by the draw loop via C2D_DrawParams'
 * center+angle instead of the plain top-left placement non-affine items use. */
static inline void PushAffineItem(int slot, float centerX, float centerY, float angle, float scaleX, float scaleY,
                                  int sortKey, int depthTier, bool blendAlpha, WindowVis winVis, uint8_t bleedEdges) {
    int idx = AllocDrawItem(slot, sortKey);
    if (idx < 0) return;
    DrawItem* item = &sDrawItems[idx];
    item->x = centerX;
    item->y = centerY;
    item->w = 8.0f * scaleX;
    item->h = 8.0f * scaleY;
    item->angle = angle;
    item->depthTier = (int8_t)depthTier;
    item->blendAlpha = blendAlpha;
    item->affine = true;
    item->affBleedEdges = bleedEdges;
    item->winVis = winVis;
    item->isHud = false;
    item->plainEnv = false;
}

/* ---- Affine BG2 (GBA mode 1) ---- */

/* True iff the current frame is the exact supported case: mode 1, BG2 on,
 * 256x256 map, no mosaic, PURE SCALE (PB=PC=0, PA>0). Fills the sAffineBg2*
 * cache. Pure read of gIoMem; safe to call from CanRenderFrame and again
 * from RenderFrame. */
static bool DetectAffineBg2(void) {
    if (!sAffineBg2TexReady) return false;
    uint16_t dispcnt = (uint16_t)(gIoMem[0] | (gIoMem[1] << 8));
    if ((dispcnt & 7u) != 1u) return false;              /* not mode 1 */
    if (!(dispcnt & (1u << 10))) return false;           /* BG2 disabled */
    uint16_t bg2cnt = (uint16_t)(gIoMem[0x0C] | (gIoMem[0x0D] << 8));
    if (((bg2cnt >> 14) & 3u) != 1u) return false;       /* not 256x256 */
    if ((bg2cnt >> 6) & 1u) return false;                /* BG2 mosaic */
    int16_t pa = (int16_t)(gIoMem[0x20] | (gIoMem[0x21] << 8));
    int16_t pb = (int16_t)(gIoMem[0x22] | (gIoMem[0x23] << 8));
    int16_t pc = (int16_t)(gIoMem[0x24] | (gIoMem[0x25] << 8));
    if (pb != 0 || pc != 0) return false;                /* rotation / shear */
    if (pa <= 0) return false;
    /* BG2X/BG2Y: 28-bit signed, 20.8 fixed. Sign-extend from bit 27. */
    int32_t bg2x = (int32_t)((uint32_t)gIoMem[0x28] | ((uint32_t)gIoMem[0x29] << 8) |
                             ((uint32_t)gIoMem[0x2A] << 16) | ((uint32_t)gIoMem[0x2B] << 24));
    int32_t bg2y = (int32_t)((uint32_t)gIoMem[0x2C] | ((uint32_t)gIoMem[0x2D] << 8) |
                             ((uint32_t)gIoMem[0x2E] << 16) | ((uint32_t)gIoMem[0x2F] << 24));
    bg2x = (bg2x << 4) >> 4;
    bg2y = (bg2y << 4) >> 4;
    sAffineBg2InvScale   = 256.0f / (float)pa;
    sAffineBg2RefX       = (float)bg2x / 256.0f;
    sAffineBg2RefY       = (float)bg2y / 256.0f;
    sAffineBg2CharBase   = ((bg2cnt >> 2) & 3u) * 0x4000u;
    sAffineBg2ScreenBase = ((bg2cnt >> 8) & 0x1Fu) * 0x800u;
    return true;
}

/* Push the affine BG2 as one scaled quad at BG2's priority. Screen rect: the
 * texture's (0,0) sits at screen (-refX,-refY)*invScale and it spans
 * 256*invScale px; overflow is transparent so nothing outside that rect is
 * drawn. Stereo comes from BG2's tier like any other BG layer. */
static void CollectAffineBg2(void) {
    /* Composed in the draw half (AtlasApplyStaged): the texture may still be
     * sampled by the previous frame while this one is collected. */
    sAffineBg2ComposePending = true;
    static PortGpuSubtex full;
    full = (PortGpuSubtex){ AFF_BG2_DIM, AFF_BG2_DIM, 0.0f, 0.0f, 1.0f, 1.0f };
    int priority = sDepthState.priority[2];
    int sortKey = (3 - priority) * 10 + (3 - 2);
    int idx = AllocDrawItemSubtex(&full, sortKey);
    if (idx < 0) return;
    DrawItem* item = &sDrawItems[idx];
    item->img.tex = gPortGpuAffineBg2Tex;
    item->x = -sAffineBg2RefX * sAffineBg2InvScale;
    item->y = -sAffineBg2RefY * sAffineBg2InvScale;
    item->w = (float)AFF_BG2_DIM * sAffineBg2InvScale;
    item->h = item->w;
    item->angle = 0.0f;
    item->depthTier = (int8_t)PortStereoDepth_BgTier(&sDepthState, 2);
    item->blendAlpha = false;
    item->affine = false;
    item->affBleedEdges = 0;
    item->winVis = WIN_VIS_ALWAYS;
    item->isHud = false;
    item->plainEnv = false;   /* atlas texenv: RGBA5551, like the atlas */
}

/* Text-mode BG tilemap addressing, byte-identical to the formula validated
 * in port/ppu/src/mode1.c (screen_block_x/y + blocks_per_row quadrant
 * layout for the 32x32/64x32/32x64/64x64 GBA screen sizes). */

/* ---- WIDE view (port_wide_view.h) ----------------------------------------
 * The GBA only keeps the part of a room around the camera in VRAM, and only
 * processes sprites inside its 240x160 frame. Showing more world therefore
 * needs two things: the game side keeps sprites alive further out (the culling
 * margins in src/), and here the tiles past what VRAM holds are rebuilt from
 * the room's own block maps -- the same data the game copies into VRAM as the
 * camera moves.
 *
 * sExtL/R/T/B: how far past each edge of the 240x160 frame, in GBA px, this
 * frame collects tiles and sprites. Not simply the margin on both sides: the
 * view slides inside the room (WideView), so the range follows it. Both zero unless the frame is widened, in which
 * case every range below collapses back to the original 240x160 one. */
bool sWideOn;
/* The widened frame is a scene's (PortWide_SceneActive), not a room's: the
 * extent is the scene's background picture (ComputeSceneWideView) and no room
 * data is involved. */
static bool sWideScene;

/* Each enabled text BG's picture this frame (ComputeSceneWideView), in its
 * own BG px with the frame's left / top edge at its scroll (masked to the BG's
 * size). CollectBgLayer draws a layer only inside its picture, so a logo or a
 * text layer never shows the junk its BG holds past the frame. */
typedef struct SceneSpan {
    bool on;
    int loX, hiX, loY, hiY;
} SceneSpan;
static SceneSpan sSceneSpan[4];

/* Per BG, what its tile lines held last frame (see ComputeSceneWideView). */
typedef struct SceneTrust {
    uint32_t frame; /* sSceneFrame it was last updated on; 0 = never */
    uint16_t cnt;
    uint32_t colHash[64], rowHash[64];
    bool colBad[64], rowBad[64];
} SceneTrust;
static SceneTrust sSceneTrust[4];
static uint32_t sSceneFrame;

/* The AI-drawn picture behind the scene's background BG, if the scene has one
 * (port_scene_pictures.h): set by ComputeSceneWideView, drawn first in each
 * eye. sScenePicX/Y: its canvas's top-left in GBA frame px. */
const PortScenePictureDef* sScenePic;
const PortGpuTex* sScenePicTex;
int sScenePicX, sScenePicY;
/* The picture is drawn over everything, in place of the room masks, instead of behind: Samus's
 * close-up (issue #35), whose room layers hold junk in the margins (DrawWideRoomMasks). */
bool sScenePicOnTop;
static int sExtL, sExtR, sExtT, sExtB;
WideView sWideView;
/* The margin the setting asks for, before the view slides (see WideView). */
static int sWideMarginX, sWideMarginY;

/* The coverage mask of CollectBgLayer: rows of COV_WORDS 64-bit words, enough tile positions
 * for the widest view (the 3DS: ~54 by ~32; the Vita's 1:1 WIDE: ~123 by ~70). */
#if defined(PORT_GPU_HUGE_VIEW)
enum { COV_ROWS = 112, COV_WORDS = 3 }; /* the PC's X1 on a Steam Deck: ~163 by ~103 */
#elif defined(PORT_GPU_LARGE_VIEW)
enum { COV_ROWS = 80, COV_WORDS = 2 };
#else
enum { COV_ROWS = 40, COV_WORDS = 1 };
#endif
/* CollectBgLayer's corrections grid, in 16x16 room blocks: the same view, plus one for a view
 * that does not start on a block. Past it every tile asks the three correction lists itself
 * (BlockGroupNeedsPerTile); at 40x24 the Vita's 1:1 view did, 10 ms a frame. */
enum { CORR_GRID_W = COV_WORDS * 64 / 2 + 2, CORR_GRID_H = COV_ROWS / 2 + 2 };
#define COV_BIT(X) (1ull << ((X) & 63))
#define COV_WORD(ROW, X) covered[(ROW)][(X) >> 6]

typedef struct WideBgSource {
    bool on;
    const uint16_t* blocks;   /* the room's block map for this BG, blocksW x blocksH */
    int blocksW, blocksH;
    const uint16_t* tilemap;  /* block -> its four tile entries (TL, TR, BL, BR) */
    int originTileX, originTileY; /* absolute room tile drawn at screen tile (0,0) */
} WideBgSource;

/* Whether screen tile (tx,ty) is one VRAM is known to hold for this BG: the
 * tiles the plain 240x160 path reads. Anything else in a widened frame comes
 * from the block map instead (WideBgEntry). */
static inline bool TileInVramWindow(int tx, int ty) {
    return tx >= -1 && tx <= 31 && ty >= 0 && ty <= 20;
}

/* Sets up the room-data source for a text BG, or leaves it off when the BG
 * has no block map to rebuild from. Only "RLE" BGs have one -- the level
 * layers, streamed into a VRAM window as the camera moves. The LZ77 ones
 * (clouds, dark-room mask, the BG3 backdrop) hold their whole map in VRAM and
 * wrap, which is also right for the extra area, so they read VRAM as usual.
 *
 * scrollX/scrollY are the hardware scroll registers. The room position the
 * game tracks (gBgNPosition, sub-pixels) says where the BG really is; the two
 * differ only by the screen-shake offset the game adds to the registers, and
 * folding that back in keeps rebuilt tiles on the same grid as VRAM ones. */
static WideBgSource WideBgSourceFor(int bgIndex, int scrollX, int scrollY) {
    extern uint16_t gBg0XPosition, gBg0YPosition, gBg2XPosition, gBg2YPosition;
    extern uint8_t gCurrentRoomEntry[]; /* struct RoomEntry: uint8_t tileset, then bg0..bg3Prop */
    extern struct { uint16_t* pTilemap; } gTilemapAndClipPointers;
    enum { BG_PROP_RLE_COMPRESSED = 1 << 4 }; /* include/constants/room.h */

    WideBgSource out = { 0 };
    if (bgIndex < 0 || bgIndex > 2) return out;
    if (!(gCurrentRoomEntry[1 + bgIndex] & BG_PROP_RLE_COMPRESSED)) return out;

    out.blocks = gBgPointersAndDimensions.backgrounds[bgIndex].pDecomp;
    out.blocksW = gBgPointersAndDimensions.backgrounds[bgIndex].width;
    out.blocksH = gBgPointersAndDimensions.backgrounds[bgIndex].height;
    out.tilemap = gTilemapAndClipPointers.pTilemap;
    if (!out.blocks || !out.tilemap || out.blocksW <= 0 || out.blocksH <= 0) return out;

    int posX, posY;
    switch (bgIndex) {
        case 0: posX = gBg0XPosition; posY = gBg0YPosition; break;
        case 1: posX = gBg1XPosition; posY = gBg1YPosition; break;
        default: posX = gBg2XPosition; posY = gBg2YPosition; break;
    }
    const int roomX = posX / 4, roomY = posY / 4; /* sub-pixels -> px */
    int shakeX = (scrollX - roomX) & 0x1FF;
    int shakeY = (scrollY - roomY) & 0x1FF;
    if (shakeX >= 256) shakeX -= 512;
    if (shakeY >= 256) shakeY -= 512;
    out.originTileX = (roomX + shakeX) >> 3;
    out.originTileY = (roomY + shakeY) >> 3;
    out.on = true;
    return out;
}

/* The tilemap entry the game would have put in VRAM for screen tile (tx,ty).
 * Outside the room's block map it is 0, like the cleared VRAM there. */
/* What WideBgEntry gives for a position with no block (past the room's edges): nothing to draw.
 * It used to be entry 0, tile 0, which is not always blank: the room's animated graphics start
 * there (ANIMATED_GFX_VRAM_BASE), and Brinstar's step every 10 frames. At 1:1 most of the view
 * of a narrow room is past its edges, under the masks, and every step made the layer map redraw
 * all those cells (~5700 a layer in Brinstar's shaft, 14 ms a frame on the Vita). */
#define WIDE_ENTRY_NONE 0xFFFFu

static inline uint16_t WideBgEntry(const WideBgSource* src, int tx, int ty) {
    ++sPerfCount[PERF_COUNT_WIDE_REBUILT];
    const int ax = src->originTileX + tx;
    const int ay = src->originTileY + ty;
    const int bx = ax >> 1, by = ay >> 1;
    if (bx < 0 || by < 0 || bx >= src->blocksW || by >= src->blocksH) return WIDE_ENTRY_NONE;
    unsigned block = src->blocks[bx + by * src->blocksW];
    /* The outermost row and column of a room are never on a GBA screen (the camera stops two
     * blocks short of each edge), and the rooms often leave them empty where the next row in is
     * filled: Brinstar's lava pools stop one block above the room's bottom, so the widened view
     * showed a strip of nothing under them while the rock beside went on to the edge. Such a
     * border block takes the one next to it, inwards. Not the common blocks (0x400..): a hatch
     * next to the edge must not be doubled. */
    if (block == 0 && (bx == 0 || by == 0 || bx == src->blocksW - 1 || by == src->blocksH - 1)) {
        int ix = bx, iy = by;
        if (bx == 0 && src->blocksW > 1) ix = 1;
        else if (bx == src->blocksW - 1 && bx > 0) ix = bx - 1;
        if (by == 0 && src->blocksH > 1) iy = 1;
        else if (by == src->blocksH - 1 && by > 0) iy = by - 1;
        const unsigned inner = src->blocks[ix + iy * src->blocksW];
        if (inner < 0x400u) block = inner;
    }
    /* pTilemap is gTilemap, and the game indexes past it on purpose: blocks
     * 0x400.. land in gCommonTilemap, which sits right after it (hatches,
     * for one, live there -- 0x411..). ewram_symbols.ld keeps that layout:
     * 0x400 room blocks, then 0x100 common ones. */
    if (block >= 0x500u) return WIDE_ENTRY_NONE;
    return src->tilemap[block * 4u + (unsigned)(ay & 1) * 2u + (unsigned)(ax & 1)];
}

/* How far a BG slides when the WIDE view slides by `shift` (GBA px): the
 * game scrolls some layers slower than the camera (PortPpuMzm_WideLayerDivisor),
 * and those must slide proportionally less. */
static int WideLayerShift(int bgIndex, int shift, bool vertical) {
    extern int PortPpuMzm_WideLayerDivisor(int bg, int vertical);
    if (shift == 0) return 0;
    if (sWideScene) return shift; /* no parallax rules outside a room */
    const int div = PortPpuMzm_WideLayerDivisor(bgIndex, vertical ? 1 : 0);
    return div > 0 ? shift / div : 0;
}

/* One layer-map cell for this frame: redraw it (queue an op) if it holds a
 * different entry, or the layer state, its tile's pixels or its palette bank
 * changed since it was drawn. `corrected` cells are kept transparent in the
 * map, but their atlas slot is kept current all the same: the per-tile pass
 * that draws them takes it from the cell instead of looking the tile up. */
static inline void LayerMapCheckCell(int bg, LayerMapPass* pass, int cellCol, int cellRow, uint16_t entry,
                                     uint32_t charBase, bool bpp8, bool corrected) {
    LayerMapCell* cell = &sLmCells[bg][cellRow][cellCol];
    const uint16_t flags = corrected ? LM_CELL_CORRECTED : 0;
    const uint32_t byteOffset = BgTileOffset(bg, charBase + (uint32_t)(entry & 0x3FFu) * (bpp8 ? 64u : 32u));
    const int bank = (entry >> 12) & 0x0F;
    /* Palette: for 4bpp only the colours the cell's tile uses count (a
     * palette animation usually steps a couple of entries of one bank). */
    /* A position with no block (WIDE_ENTRY_NONE) has no tile or colours to go stale. */
    const bool none = (entry == WIDE_ENTRY_NONE);
    const bool stale =
        sLmStateStamp[bg] > cell->stamp || cell->entry != entry || cell->flags != flags ||
        (!none && ((bpp8 ? sLmBankStamp[bg][16] > cell->stamp : BgColorsChangedSince(bank, cell->used, cell->stamp)) ||
                   TileChangeStamp(byteOffset, bpp8) > cell->stamp));
    if (!stale) return;
    /* A corrected cell only needs its map texels cleared when they are not
     * already (it was not corrected before, or was never drawn). */
    const bool needsOp = !corrected || cell->flags != LM_CELL_CORRECTED || cell->stamp == 0;
    if (needsOp && pass->ops >= LM_MAX_OPS) {
        /* Op list full (cannot happen with one check per visible cell, but a
         * cell checked twice in a frame must not run past the arrays): leave
         * the cell stale so the next frame redraws it. */
        cell->stamp = 0;
        return;
    }
    int slot = LM_TRANSPARENT_SLOT;
    if (!none && TileHasOpaquePixel(byteOffset, bpp8)) {
        /* Same tile as before under the same layer state (a palette step, an
         * animation frame): the slot it came from still holds that key, so
         * refresh it in place rather than looking it up again -- a palette
         * animation touches every visible cell of its bank at once, and the
         * cache lookups were the expensive part of that frame. */
        if (cell->entry == entry && cell->flags == flags && cell->slotGen == sAtlasGen &&
            cell->slot >= 0 && cell->slot != LM_TRANSPARENT_SLOT && sLmStateStamp[bg] <= cell->stamp) {
            slot = cell->slot;
            uint32_t* fresh = &sSlotFreshThisFrame[slot >> 5];
            if (!((*fresh >> (slot & 31)) & 1u)) {
                const uint32_t palHash = bpp8 ? sBgPalFullHash : sBgPalBankHash[bank];
                /* The slot is stale for the palette only if a colour it uses
                 * changed since it was decoded; if not, its pixels are still
                 * exact and its hash is simply brought up to date. */
                const bool palStale = bpp8 ? sCachePalHash[slot] != palHash
                                           : BgColorsChangedSince(bank, sCacheUsedMask[slot], sCacheDecodeStamp[slot]);
                if (sCacheDecodeStamp[slot] < TileChangeStamp(byteOffset, bpp8) || palStale)
                    DecodeTileIntoSlot(slot, TileBytes(byteOffset), bpp8, sBgPalEff, bank, (entry & 0x0400u) != 0,
                                       (entry & 0x0800u) != 0, BRIGHT_ADJUST_NONE, palHash);
                else
                    sCachePalHash[slot] = palHash;
                *fresh |= 1u << (slot & 31);
            }
        } else {
            slot = GetOrDecodeTileSlot(byteOffset, bpp8, sBgPalEff, bank, (entry & 0x0400u) != 0,
                                       (entry & 0x0800u) != 0, false, BRIGHT_ADJUST_NONE);
            if (slot >= 0) sSlotFreshThisFrame[slot >> 5] |= 1u << (slot & 31);
        }
    }
    cell->entry = entry;
    cell->flags = flags;
    cell->stamp = pass->stampNow;
    cell->slot = (int16_t)slot;
    cell->slotGen = sAtlasGen;
    cell->used = (slot == LM_TRANSPARENT_SLOT) ? 0u : sCacheUsedMask[slot];
    if (!needsOp) return;
    sLmOps[bg][pass->ops] = (uint16_t)(cellRow * LM_COLS + cellCol);
    sLmOpSlot[bg][pass->ops] = (int16_t)(corrected ? LM_TRANSPARENT_SLOT : slot);
    ++pass->ops;
}

/* Whether a per-tile correction touches a 16x16 room block: the per-tile
 * pass's answer when the correction grid does not cover the view. */
static inline bool BlockGroupNeedsPerTile(int bgIndex, int blockX, int blockY,
                                          bool hasLayerFix, bool hasTank, bool hasDoor) {
    extern int PortLayerFix_DestFor(int bg, int blockX, int blockY);
    extern bool PortPpuMzm_IsVisibleTankBlock(int blockX, int blockY);
    extern bool PortPpuMzm_IsDoorDepthBlock(int blockX, int blockY);
    return (hasLayerFix && PortLayerFix_DestFor(bgIndex, blockX, blockY) >= 0) ||
           (hasTank && PortPpuMzm_IsVisibleTankBlock(blockX, blockY)) ||
           (hasDoor && PortPpuMzm_IsDoorDepthBlock(blockX, blockY));
}

static void CollectBgLayer(int bgIndex) {
    /* Two independent, mutually-exclusive window-clip sources tag/gate this
     * layer differently: rectWinVis (WIN0/WIN1) is carried on each pushed
     * item as a tag, resolved later at DRAW time via the PICA200 scissor
     * test (see ItemPassesWindow); objWinVis (OBJWIN) is instead resolved
     * per-TILE right here at COLLECTION time via ObjWinItemVisible/
     * sObjWinCovered (see sObjWindowActive's comment for why). Whole-layer
     * NEVER (from either source) skips collection entirely. */
    WindowVis rectWinVis = sWindowActive ? sLayerWinVis[bgIndex] : WIN_VIS_ALWAYS;
    if (rectWinVis == WIN_VIS_NEVER) return;
    WindowVis objWinVis = sObjWindowActive ? sLayerWinVis[bgIndex] : WIN_VIS_ALWAYS;
    if (objWinVis == WIN_VIS_NEVER) return;

    uint16_t bgcnt = (uint16_t)(gIoMem[0x08 + bgIndex * 2] | (gIoMem[0x09 + bgIndex * 2] << 8));
    uint8_t priority = (uint8_t)(bgcnt & 3u);
    uint32_t charBase = (uint32_t)((bgcnt >> 2) & 3u) * 0x4000u;
    bool bpp8 = ((bgcnt >> 7) & 1u) != 0;
    uint32_t screenBase = (uint32_t)((bgcnt >> 8) & 0x1Fu) * 0x800u;
    uint16_t sizeFlag = (uint16_t)((bgcnt >> 14) & 3u);
    int mapWidthTiles = (sizeFlag & 1u) ? 64 : 32;
    int mapHeightTiles = (sizeFlag & 2u) ? 64 : 32;
    int blocksPerRow = mapWidthTiles / 32;

    int hofsAddr = 0x10 + bgIndex * 4;
    int vofsAddr = 0x12 + bgIndex * 4;
    int scrollX = (int)((uint16_t)(gIoMem[hofsAddr] | (gIoMem[hofsAddr + 1] << 8)) & 0x1FFu);
    int scrollY = (int)((uint16_t)(gIoMem[vofsAddr] | (gIoMem[vofsAddr + 1] << 8)) & 0x1FFu);

    const uint16_t* pal = sBgPalEff;
    const int bytesPerTile = bpp8 ? 64 : 32;

    /* BLDCNT: is this BG a first-target layer for the active effect? Only
     * matters when an effect is active at all (sBldEffect != 0). */
    bool isFirstTarget = sBldEffect != 0 && BldIsFirstTarget(sIoBldcnt, bgIndex);
    /* Brighten / darken is applied when the layer is drawn, not decoded into
     * its tiles (see ConfigureFxTextureEnv): every item this layer pushes
     * carries it. */
    const uint8_t layerFx = (isFirstTarget && (sBldEffect == 2 || sBldEffect == 3)) ? ITEM_FX_BRIGHT : 0;
    const BrightAdjust brightAdjust = BRIGHT_ADJUST_NONE;
    sPushFx = layerFx;
    bool blendAlpha = isFirstTarget && sBldEffect == 1;
    int startTileX = scrollX / 8;
    int startTileY = scrollY / 8;
    int fineX = scrollX % 8;
    int fineY = scrollY % 8;

    /* WIDE: this layer slides by its own share of the view's slide (a
     * parallax backdrop moving at half the camera's speed slides half as
     * far), so its visible range and draw offset are its own. */
    const int lsX = WideLayerShift(bgIndex, sWideView.shiftX, false);
    const int lsY = WideLayerShift(bgIndex, sWideView.shiftY, true);
    const int eL = sWideMarginX - lsX, eR = sWideMarginX + lsX;
    const int eT = sWideMarginY - lsY, eB = sWideMarginY + lsY;
    sCollectOffX = (float)(sWideView.shiftX - lsX);
    sCollectOffY = (float)(sWideView.shiftY - lsY);

    /* Tile ranges the passes below walk. Without the WIDE view they are the
     * original ones (-1..31 by 0..20); with it they grow by however many
     * tiles cover the extra area. wideSrc rebuilds the tiles VRAM does not
     * hold out there -- see WideBgSourceFor. */
    int txMin = -1 - (eL + 7) / 8, txMax = 31 + (eR + 7) / 8;
    int tyMin = -(eT + 7) / 8, tyMax = 20 + (eB + 7) / 8;
    /* A scene: only the layer's own picture, never the frame's own tiles
     * (they are inside it by construction). See SceneSpan. */
    if (sWideScene && sSceneSpan[bgIndex].on) {
        const SceneSpan* sp = &sSceneSpan[bgIndex];
        const int toScrollX = scrollX - (scrollX & (mapWidthTiles * 8 - 1));
        const int toScrollY = scrollY - (scrollY & (mapHeightTiles * 8 - 1));
        const int loX = ((sp->loX + toScrollX) >> 3) - scrollX / 8;
        const int hiX = ((sp->hiX + toScrollX - 1) >> 3) - scrollX / 8;
        const int loY = ((sp->loY + toScrollY) >> 3) - scrollY / 8;
        const int hiY = ((sp->hiY + toScrollY - 1) >> 3) - scrollY / 8;
        if (txMin < loX) txMin = loX;
        if (txMax > hiX) txMax = hiX;
        if (tyMin < loY) tyMin = loY;
        if (tyMax > hiY) tyMax = hiY;
    }
    /* A door tunnel (BG3 during a door transition) is one graphic in a tilemap that repeats
     * every 512x256 px: the Vita's 1:1 view (960x544) reached its copies, scattered over the
     * black screen. Only one period of the map is drawn: the one centred on the GBA frame when
     * the tunnel comes up, which holds the copy the GBA shows. From then on that period moves
     * with the tunnel's scroll (unwrapped from the 9-bit register), so the hatch the player
     * watches stays the same copy all the way: a period fixed on the frame instead swapped it
     * for the next copy, 256 px away, whenever the game slid the tunnel past the period's edge
     * (seen on a vertical slide; the GBA's 160 px never shows that far). */
    if (bgIndex == 3 && sWideOn) {
        static bool sTunnelOn;
        static int sTunPrevX, sTunPrevY, sTunUX, sTunUY, sTunLoX, sTunLoY;
        if (PortPpuMzm_DoorTunnel(NULL, NULL, NULL, NULL, NULL) == PORT_DOOR_TUNNEL_NONE) {
            sTunnelOn = false;
        } else {
            if (!sTunnelOn) {
                sTunnelOn = true;
                sTunUX = sTunPrevX = scrollX;
                sTunUY = sTunPrevY = scrollY;
                sTunLoX = scrollX / 8 + 15 - mapWidthTiles / 2;
                sTunLoY = scrollY / 8 + 10 - mapHeightTiles / 2;
            }
            /* The 9-bit scroll moves by less than half its range a frame. */
            sTunUX += ((scrollX - sTunPrevX + 256) & 0x1FF) - 256;
            sTunUY += ((scrollY - sTunPrevY + 256) & 0x1FF) - 256;
            sTunPrevX = scrollX;
            sTunPrevY = scrollY;
            /* Screen tile t shows map tile startTile + t; floor division of the unwrapped scroll. */
            const int startUX = sTunUX >= 0 ? sTunUX / 8 : -((7 - sTunUX) / 8);
            const int startUY = sTunUY >= 0 ? sTunUY / 8 : -((7 - sTunUY) / 8);
            const int loX = sTunLoX - startUX, hiX = loX + mapWidthTiles - 1;
            const int loY = sTunLoY - startUY, hiY = loY + mapHeightTiles - 1;
            if (txMin < loX) txMin = loX;
            if (txMax > hiX) txMax = hiX;
            if (tyMin < loY) tyMin = loY;
            if (tyMax > hiY) tyMax = hiY;
        }
    }
    /* `covered` is indexed from the range's own start, so it fits however far
     * the view reaches (at most ~54 tiles across, ~32 down). */
    const int covX = -txMin, covY = -tyMin;
    const WideBgSource wideSrc = (sWideOn && !sWideScene) ? WideBgSourceFor(bgIndex, scrollX, scrollY)
                                                          : (WideBgSource){ 0 };

    /* A room with a visible item tank forces the per-tile path on BG1 (the
     * clipdata layer): the tank is an animated tile with no block-map entry,
     * so it can only be recognised and lifted to Samus's plane one tile at a
     * time -- a cached layer quad or a 16x16 atlas block carries a single
     * depth tier and cannot. Same trade the layer-fix list already makes. */
    extern int PortPpuMzm_RoomTankCount(void);
    extern bool PortPpuMzm_IsVisibleTankBlock(int blockX, int blockY);
    extern bool PortPpuMzm_IsDoorDepthBlock(int blockX, int blockY);
    const bool roomHasTankOnThisBg =
        (bgIndex == 1) && PortPpuMzm_RoomTankCount() > 0;
    /* Door depth pull covers BG0/BG1/BG2 -- the lintel/sill trim that has to
     * rejoin the frame lives on BG2 too. Never BG3 (the LZ77 backdrop). The
     * footprint is deliberately tiny (door span, no side growth, a row or two
     * above/below) so only actual doorway tiles are caught, not open wall. */
    const bool roomHasDoorDepth = sDoorDepthOnScreen && bgIndex < 3;

    /* World tile shown at screen (0,0), de-wrapped from the 9-bit BG scroll
     * via the camera (PortPpuMzm_ScreenOrigin). The per-block layer
     * corrections (port_layer_fixes.c) are keyed to ABSOLUTE room-block
     * positions, so screen tile (tx,ty) has to be turned back into a room
     * block before the lookup -- matching on the raw screenmap position
     * aliased every correction onto a 32x16-block lattice (an entry for
     * block (9,43) also fired on (9,59)). Every room layer a correction can
     * target scrolls with the camera 1:1, so one origin serves them all.
     * Only computed when a list is actually compiled in. */
    const bool sHasLayerFix = PortLayerFix_ActiveCount() > 0;
    const bool roomHasBlockCorrections = sHasLayerFix || roomHasTankOnThisBg || roomHasDoorDepth;
    int fixOriginTileX = 0, fixOriginTileY = 0;
    if (roomHasBlockCorrections) {
        extern void PortPpuMzm_ScreenOrigin(int* outX, int* outY);
        int originX = 0, originY = 0;
        PortPpuMzm_ScreenOrigin(&originX, &originY);
        fixOriginTileX = originX >> 3;
        fixOriginTileY = originY >> 3;
    }
    /* Which corrections touch each 16x16 room block in view, looked up once
     * per block per frame: CORR_LAYER_FIX / CORR_TANK / CORR_DOOR. The
     * passes below used to ask the three lists again for every TILE of every
     * group they examined -- sixteen linear scans per 32x32 group, in almost
     * every room (any door on screen counts). */
    enum { CORR_LAYER_FIX = 1, CORR_TANK = 2, CORR_DOOR = 4 };
    uint8_t corrGrid[CORR_GRID_H][CORR_GRID_W];
    const int corrBX0 = (fixOriginTileX + txMin) >> 1; /* arithmetic shift: floor */
    const int corrBY0 = (fixOriginTileY + tyMin) >> 1;
    const int corrW = ((fixOriginTileX + txMax) >> 1) - corrBX0 + 1;
    const int corrH = ((fixOriginTileY + tyMax) >> 1) - corrBY0 + 1;
    const bool corrGridOk = corrW <= CORR_GRID_W && corrH <= CORR_GRID_H;
    if (roomHasBlockCorrections && corrGridOk) {
        /* Painted from the lists rather than asking them about every block:
         * a door span or a tank marks the grid cells it covers. */
        extern int PortLayerFix_DestFor(int bg, int blockX, int blockY);
        extern int PortPpuMzm_DoorDepthCount(void);
        extern void PortPpuMzm_DoorDepthSpan(int i, int* y, int* x0, int* x1);
        extern void PortPpuMzm_RoomTankBlock(int i, int* blockX, int* blockY);
        memset(corrGrid, 0, sizeof(corrGrid));
        if (roomHasDoorDepth) {
            const int n = PortPpuMzm_DoorDepthCount();
            for (int i = 0; i < n; ++i) {
                int y, x0, x1;
                PortPpuMzm_DoorDepthSpan(i, &y, &x0, &x1);
                const int gy = y - corrBY0;
                if (gy < 0 || gy >= corrH) continue;
                for (int gx = (x0 - corrBX0 < 0 ? 0 : x0 - corrBX0); gx <= x1 - corrBX0 && gx < corrW; ++gx)
                    corrGrid[gy][gx] |= CORR_DOOR;
            }
        }
        if (roomHasTankOnThisBg) {
            const int n = PortPpuMzm_RoomTankCount();
            for (int i = 0; i < n; ++i) {
                int bx, by;
                PortPpuMzm_RoomTankBlock(i, &bx, &by);
                const int gx = bx - corrBX0, gy = by - corrBY0;
                if (gx >= 0 && gx < corrW && gy >= 0 && gy < corrH) corrGrid[gy][gx] |= CORR_TANK;
            }
        }
        if (sHasLayerFix) {
            for (int gy = 0; gy < corrH; ++gy)
                for (int gx = 0; gx < corrW; ++gx)
                    if (PortLayerFix_DestFor(bgIndex, corrBX0 + gx, corrBY0 + gy) >= 0)
                        corrGrid[gy][gx] |= CORR_LAYER_FIX;
        }
    }
    /* The corrections touching screen tile (tx,ty)'s 16x16 room block. */
    #define TILE_CORR_MASK(TX, TY)                                                          \
        (!roomHasBlockCorrections ? 0u                                                     \
         : corrGridOk ? (unsigned)corrGrid[((fixOriginTileY + (TY)) >> 1) - corrBY0]        \
                                          [((fixOriginTileX + (TX)) >> 1) - corrBX0]        \
         : (BlockGroupNeedsPerTile(bgIndex, (fixOriginTileX + (TX)) >> 1,                   \
                                   (fixOriginTileY + (TY)) >> 1, sHasLayerFix,              \
                                   roomHasTankOnThisBg, roomHasDoorDepth)                   \
                ? (unsigned)(CORR_LAYER_FIX | CORR_TANK | CORR_DOOR) : 0u))

    /* Positions already drawn (by the layer map): the per-tile pass below
     * skips them. */
    uint64_t covered[COV_ROWS][COV_WORDS]; /* bit tx + covX of row ty + covY */
    memset(covered, 0, sizeof(covered));
    /* ---- Layer map (see LayerMapInit) ---------------------------------
     * Takes every visible position that has no per-tile correction: redraws
     * the cells that went stale, marks the positions covered, and leaves the
     * corrected ones to the per-tile pass below. Without it (its target could
     * not be allocated, or OBJWIN resolves visibility per tile) every
     * position goes through the per-tile pass. */
    const bool useLayerMap = sLmReady[bgIndex] && !sObjWindowActive;
    const uint64_t tLm = PortGpu_Ticks();
    if (useLayerMap) {
        /* Cells hold the layer without brighten/darken or a palette fade: the
         * quad applies them (ConfigureFxTextureEnv), so a fade does not make
         * the whole map stale every frame. During a palette fade the banks
         * it does not cover keep their own colours, which the quad must not
         * fade: their cells are left out like corrected ones and drawn by
         * the per-tile pass. */
        LayerMapPass pass = LayerMapBegin(bgIndex, charBase, bpp8);
        const uint16_t fadeExcl = sPalFadeOn ? (uint16_t)~sPalFadeBanks : 0u;
#define LM_FADE_EXCLUDED(E) (((fadeExcl >> ((E) >> 12)) & 1u) != 0u)
        const uint32_t now = pass.stampNow;

        /* The visible tile rect: the positions the old per-tile pass drew. */
        int vTxLo = txMax + 1, vTxHi = txMin - 1, vTyLo = tyMax + 1, vTyHi = tyMin - 1;
        for (int tx = txMin; tx <= txMax; ++tx) {
            const float drawX = (float)(tx * 8 - fineX);
            if (drawX <= -16.0f - (float)eL || drawX >= 248.0f + (float)eR) continue;
            if (tx < vTxLo) vTxLo = tx;
            vTxHi = tx;
        }
        for (int ty = tyMin; ty <= tyMax; ++ty) {
            const float drawY = (float)(ty * 8 - fineY);
            if (drawY <= -8.0f - (float)eT || drawY >= 160.0f + (float)eB) continue;
            if (ty < vTyLo) vTyLo = ty;
            vTyHi = ty;
        }

        /* One position: its entry (VRAM, or the room's block map out in the
         * WIDE margins), its correction, and the cell check. */
#define LM_PROCESS(TX, TY)                                                                          \
        do {                                                                                        \
            const int tx_ = (TX), ty_ = (TY);                                                       \
            const int tileRow_ = (startTileY + ty_) & (mapHeightTiles - 1);                         \
            const int tileCol_ = (startTileX + tx_) & (mapWidthTiles - 1);                          \
            const uint32_t mapAddr_ = screenBase +                                                  \
                (uint32_t)(tileCol_ / 32 + (tileRow_ / 32) * blocksPerRow) * 0x800u +               \
                (uint32_t)((tileRow_ % 32) * 32 + tileCol_ % 32) * 2u;                              \
            const uint16_t entry_ = (wideSrc.on && !TileInVramWindow(tx_, ty_))                     \
                                        ? WideBgEntry(&wideSrc, tx_, ty_)                           \
                                        : PortGpu_GbaHalf(gVram + mapAddr_); \
            LayerMapCheckCell(bgIndex, &pass, (startTileX + tx_) & (LM_COLS - 1),                   \
                              (startTileY + ty_) & (LM_ROWS - 1), entry_, charBase, bpp8,           \
                              TILE_CORR_MASK(tx_, ty_) != 0u || LM_FADE_EXCLUDED(entry_));           \
        } while (0)

        /* A full look is needed when anything that maps positions to entries
         * or corrections changed: the tilemap's place and size, the WIDE
         * source and how it lines up, the correction lists, the layer state. */
        extern int PortLayerFix_ActiveCount(void);
        uint32_t key = 2166136261u;
#define LM_KEY(V) (key = (key ^ (uint32_t)(V)) * 16777619u)
        LM_KEY(screenBase); LM_KEY(mapWidthTiles); LM_KEY(mapHeightTiles); LM_KEY(bpp8);
        LM_KEY(wideSrc.on); LM_KEY(wideSrc.originTileX - startTileX); LM_KEY(wideSrc.originTileY - startTileY);
        LM_KEY((uintptr_t)wideSrc.blocks);
        LM_KEY(roomHasBlockCorrections); LM_KEY(roomHasTankOnThisBg ? PortPpuMzm_RoomTankCount() : 0);
        LM_KEY(roomHasDoorDepth); LM_KEY(PortLayerFix_ActiveCount());
        LM_KEY(fixOriginTileX - startTileX); LM_KEY(fixOriginTileY - startTileY);
        LM_KEY(fadeExcl);
#undef LM_KEY
        LayerMapScan* sc = &sLmScan[bgIndex];
        int dX = ((startTileX - sc->startTileX) + 32) & 63; dX -= 32;
        int dY = ((startTileY - sc->startTileY) + 32) & 63; dY -= 32;
        /* The scroll registers are 9 bits, so the tile under the frame's corner wraps every 64
         * tiles. A map of 64 columns / rows or fewer wraps with it and does not notice; a larger
         * one (the Vita's, LM_W) moves every cell when it happens, which the incremental steps
         * below do not cover. */
        const bool regWrapped = (LM_COLS > 64 && startTileX - sc->startTileX != dX) ||
                                (LM_ROWS > 64 && startTileY - sc->startTileY != dY);
        const bool full = !sc->valid || sc->key != key || sLmStateStamp[bgIndex] == now ||
                          sc->frame + 1 != now || regWrapped ||
                          dX > 16 || dX < -16 || dY > 16 || dY < -16;
        if (full) {
            for (int ty = vTyLo; ty <= vTyHi; ++ty)
                for (int tx = vTxLo; tx <= vTxHi; ++tx) LM_PROCESS(tx, ty);
        } else {
            /* 1. Positions that came into view (the old rect, shifted by the
             *    scroll, is what was checked last frame). */
            const int oTxLo = sc->txLo - dX, oTxHi = sc->txHi - dX;
            const int oTyLo = sc->tyLo - dY, oTyHi = sc->tyHi - dY;
            for (int ty = vTyLo; ty <= vTyHi; ++ty) {
                const bool rowWasIn = ty >= oTyLo && ty <= oTyHi;
                for (int tx = vTxLo; tx <= vTxHi; ++tx)
                    if (!rowWasIn || tx < oTxLo || tx > oTxHi) LM_PROCESS(tx, ty);
            }
            if (sChunksChangedNow > 0) {
                /* 2. Tilemap entries the game rewrote this frame: each changed
                 *    32-byte chunk is 16 entries of one tilemap row. */
                const uint32_t mapBytes = (uint32_t)(mapWidthTiles / 32) * (uint32_t)(mapHeightTiles / 32) * 0x800u;
                const uint32_t c0 = screenBase / VRAM_CHUNK_BYTES;
                uint32_t c1 = (screenBase + mapBytes) / VRAM_CHUNK_BYTES;
                if (c1 > VRAM_CHUNKS) c1 = VRAM_CHUNKS;
                for (uint32_t c = c0; c < c1; ++c) {
                    if (sChunkStamp[c] != now) continue;
                    const uint32_t off = c * VRAM_CHUNK_BYTES - screenBase;
                    const int sb = (int)(off / 0x800u), within = (int)(off % 0x800u);
                    const int mapRow = (sb / blocksPerRow) * 32 + within / 64;
                    const int mapCol0 = (sb % blocksPerRow) * 32 + (within % 64) / 2;
                    const int ty0 = (mapRow - startTileY) & (mapHeightTiles - 1);
                    for (int ty = ty0 - 2 * mapHeightTiles; ty <= vTyHi; ty += mapHeightTiles) {
                        if (ty < vTyLo) continue;
                        for (int k = 0; k < 16; ++k) {
                            const int tx0 = (mapCol0 + k - startTileX) & (mapWidthTiles - 1);
                            for (int tx = tx0 - 2 * mapWidthTiles; tx <= vTxHi; tx += mapWidthTiles) {
                                if (tx < vTxLo) continue;
                                if (wideSrc.on && !TileInVramWindow(tx, ty)) continue; /* not from VRAM */
                                LM_PROCESS(tx, ty);
                            }
                        }
                    }
                }
            }
            /* 3. Tile pixels or palette banks that changed this frame: re-check
             *    the visible cells that show them (by the entry they hold). */
            const uint64_t tWalk = PortGpu_Ticks();
            bool anyBank = false;
            for (int b = 0; b < 17; ++b) anyBank |= (sLmBankStamp[bgIndex][b] == now);
            bool anyTile = false;
            uint32_t changedTile[1024 / 32];
            if (sChunksChangedNow > 0) {
                memset(changedTile, 0, sizeof(changedTile));
                const uint32_t bytesPer = bpp8 ? 64u : 32u;
                for (uint32_t t = 0; t < 1024; ++t) {
                    if (charBase + t * bytesPer >= VRAM_BYTES) break;
                    const uint32_t c = BgTileOffset(bgIndex, charBase + t * bytesPer) / VRAM_CHUNK_BYTES;
                    if (c >= TILE_CHUNKS) continue;
                    if (sChunkStamp[c] == now || (bpp8 && c + 1 < TILE_CHUNKS && sChunkStamp[c + 1] == now)) {
                        changedTile[t >> 5] |= 1u << (t & 31);
                        anyTile = true;
                    }
                }
            }
            if (anyBank || anyTile) {
                for (int ty = vTyLo; ty <= vTyHi; ++ty) {
                    const int cellRow = (startTileY + ty) & (LM_ROWS - 1);
                    for (int tx = vTxLo; tx <= vTxHi; ++tx) {
                        const int cellCol = (startTileX + tx) & (LM_COLS - 1);
                        const LayerMapCell* cell = &sLmCells[bgIndex][cellRow][cellCol];
                        const unsigned t = cell->entry & 0x3FFu;
                        const int bank = bpp8 ? 16 : (cell->entry >> 12) & 0x0F;
                        /* Corrected cells too: their slot feeds the per-tile
                         * pass. Their correction cannot have changed without
                         * the scan key changing, so it is the cell's own. */
                        if ((anyTile && ((changedTile[t >> 5] >> (t & 31)) & 1u)) ||
                            sLmBankStamp[bgIndex][bank] == now)
                            LayerMapCheckCell(bgIndex, &pass, cellCol, cellRow, cell->entry, charBase, bpp8,
                                              (cell->flags & LM_CELL_CORRECTED) != 0);
                    }
                }
            }
            sPerfCount[PERF_COUNT_LM_WALK_US] += TicksToUs(PortGpu_Ticks() - tWalk);
            /* 4. A rolling full re-check, one row a frame (the whole view in
             *    about half a second): catches what no VRAM chunk announces --
             *    the room's block map changing out in the WIDE margins (a
             *    block broken or regrown off the GBA frame). Only needed when
             *    positions come from that block map. */
            for (int r = 0; r < 1 && vTyHi >= vTyLo && wideSrc.on; ++r) {
                const int rows = vTyHi - vTyLo + 1;
                const int ty = vTyLo + (sc->rollRow++ % rows);
                for (int tx = vTxLo; tx <= vTxHi; ++tx) LM_PROCESS(tx, ty);
            }
        }
#undef LM_PROCESS
#undef LM_FADE_EXCLUDED
        sc->valid = true;
        sc->frame = now;
        sc->key = key;
        sc->startTileX = startTileX;
        sc->startTileY = startTileY;
        sc->txLo = vTxLo; sc->txHi = vTxHi; sc->tyLo = vTyLo; sc->tyHi = vTyHi;

        /* Everything is the map's except the corrected positions, which the
         * per-tile pass below draws as their own items. */
        for (int ty = tyMin; ty <= tyMax; ++ty)
            for (int w = 0; w < COV_WORDS; ++w) covered[ty + covY][w] = ~0ull;
        if (roomHasBlockCorrections && corrGridOk) {
            /* From the grid's marked blocks: each is 2x2 tiles. */
            for (int gy = 0; gy < corrH; ++gy) {
                for (int gx = 0; gx < corrW; ++gx) {
                    if (!corrGrid[gy][gx]) continue;
                    const int bty = (corrBY0 + gy) * 2 - fixOriginTileY;
                    const int btx = (corrBX0 + gx) * 2 - fixOriginTileX;
                    for (int ty = bty; ty <= bty + 1; ++ty) {
                        if (ty < vTyLo || ty > vTyHi) continue;
                        for (int tx = btx; tx <= btx + 1; ++tx)
                            if (tx >= vTxLo && tx <= vTxHi) COV_WORD(ty + covY, tx + covX) &= ~COV_BIT(tx + covX);
                    }
                }
            }
        } else if (roomHasBlockCorrections) {
            for (int ty = vTyLo; ty <= vTyHi; ++ty)
                for (int tx = vTxLo; tx <= vTxHi; ++tx)
                    if (TILE_CORR_MASK(tx, ty) != 0u) COV_WORD(ty + covY, tx + covX) &= ~COV_BIT(tx + covX);
        }
        if (fadeExcl) {
            /* The cells left out for a bank the palette fade does not cover
             * (every visible cell was checked under this fade: it is in the
             * scan key). Only during the fade. */
            for (int ty = vTyLo; ty <= vTyHi; ++ty) {
                const LayerMapCell* row = sLmCells[bgIndex][(startTileY + ty) & (LM_ROWS - 1)];
                for (int tx = vTxLo; tx <= vTxHi; ++tx)
                    if (row[(startTileX + tx) & (LM_COLS - 1)].flags & LM_CELL_CORRECTED)
                        COV_WORD(ty + covY, tx + covX) &= ~COV_BIT(tx + covX);
            }
        }
        const int ops = pass.ops;
        sLmOpCount[bgIndex] = ops;
        sPerfCount[PERF_COUNT_LM_US] += TicksToUs(PortGpu_Ticks() - tLm);
        sPerfCount[PERF_COUNT_TILE_POSITIONS] += (uint32_t)ops; /* here: cells redrawn */

        /* The layer on screen: one quad over the visible range plus a tile
         * each side horizontally (the stereo shift reveals that much), its
         * texture coordinates the layer's absolute position -- they run past
         * 1.0 and wrap. Same eighth-texel tie shift as the atlas. */
        float x0 = (float)(-eL - 8), x1 = (float)(248 + eR);
        float y0 = (float)(-eT), y1 = (float)(160 + eB);
        /* A scene's layer stops at its own picture (SceneSpan): the map's
         * cells past it still hold whatever the last room left there. */
        if (sWideScene && sSceneSpan[bgIndex].on) {
            if (x0 < (float)(txMin * 8 - fineX)) x0 = (float)(txMin * 8 - fineX);
            if (x1 > (float)((txMax + 1) * 8 - fineX)) x1 = (float)((txMax + 1) * 8 - fineX);
            if (y0 < (float)(tyMin * 8 - fineY)) y0 = (float)(tyMin * 8 - fineY);
            if (y1 > (float)((tyMax + 1) * 8 - fineY)) y1 = (float)((tyMax + 1) * 8 - fineY);
        }
        const float sh = ATLAS_UV_TIE_SHIFT;
        const float u0 = ((float)scrollX + x0 + sh) / (float)LM_W;
        const float v0 = ((float)scrollY + y0 + sh) / (float)LM_H;
        sLmSubtex[bgIndex] = (PortGpuSubtex){
            .width = (uint16_t)(x1 - x0), .height = (uint16_t)(y1 - y0),
            .u0 = u0, .u1 = u0 + (x1 - x0) / (float)LM_W,
            .v0 = v0, .v1 = v0 + (y1 - y0) / (float)LM_H,
        };
        const int idx = AllocDrawItemSubtex(&sLmSubtex[bgIndex], (3 - priority) * 10 + (3 - bgIndex));
        if (idx >= 0) {
            DrawItem* item = &sDrawItems[idx];
            item->img.tex = gPortGpuLayerTex[bgIndex];
            item->x = x0 + sCollectOffX;
            item->y = y0 + sCollectOffY;
            item->w = x1 - x0;
            item->h = y1 - y0;
            item->angle = 0.0f;
            item->depthTier = (int8_t)PortStereoDepth_BgTier(&sDepthState, bgIndex);
            item->blendAlpha = blendAlpha;
            item->affine = false;
            item->winVis = rectWinVis;
            item->isHud = false;
            item->plainEnv = true;
            item->gpuFx = (uint8_t)(layerFx | (sPalFadeOn ? ITEM_FX_PALFADE : 0));
        }
    }

    uint64_t tPass = PortGpu_Ticks();
    for (int ty = tyMin; ty <= tyMax; ++ty) {
        int tileRow = (startTileY + ty) & (mapHeightTiles - 1);
        int screenBlockY = tileRow / 32;
        int localRow = tileRow % 32;
        for (int tx = txMin; tx <= txMax; ++tx) {
            if (COV_WORD(ty + covY, tx + covX) & COV_BIT(tx + covX)) continue;
            ++sPerfCount[PERF_COUNT_TILE_POSITIONS];
            int tileCol = (startTileX + tx) & (mapWidthTiles - 1);
            int screenBlockX = tileCol / 32;
            int localCol = tileCol % 32;
            int screenBlockIndex = screenBlockX + screenBlockY * blocksPerRow;
            uint32_t mapAddr = screenBase + (uint32_t)screenBlockIndex * 0x800u + (uint32_t)(localRow * 32 + localCol) * 2u;
            uint16_t entry = (wideSrc.on && !TileInVramWindow(tx, ty))
                                 ? WideBgEntry(&wideSrc, tx, ty)
                                 : PortGpu_GbaHalf(gVram + mapAddr);
            if (entry == WIDE_ENTRY_NONE) continue;
            uint16_t tileId = entry & 0x3FFu;
            bool hflip = (entry & 0x0400u) != 0;
            bool vflip = (entry & 0x0800u) != 0;
            int palBank = (entry >> 12) & 0x0Fu;
            float drawX = (float)(tx * 8 - fineX);
            float drawY = (float)(ty * 8 - fineY);
            if (drawY <= -8.0f - (float)eT || drawY >= 160.0f + (float)eB ||
                drawX <= -16.0f - (float)eL || drawX >= 248.0f + (float)eR) continue;

            uint32_t byteOffset = BgTileOffset(bgIndex, charBase + (uint32_t)tileId * bytesPerTile);
            if (!TileHasOpaquePixel(byteOffset, bpp8)) continue;
            if (sObjWindowActive && !ObjWinItemVisible(objWinVis, drawX, drawY)) continue;

            /* With the layer map on, the positions left here are cells it
             * keeps current (corrected ones included, see LayerMapCheckCell):
             * their slot is already known. The lookup is the fallback. */
            int slot = -1;
            if (useLayerMap) {
                const LayerMapCell* cell =
                    &sLmCells[bgIndex][(startTileY + ty) & (LM_ROWS - 1)][(startTileX + tx) & (LM_COLS - 1)];
                if (cell->entry == entry && cell->stamp != 0 && cell->slotGen == sAtlasGen && cell->slot >= 0) {
                    if (cell->slot == LM_TRANSPARENT_SLOT) continue;
                    slot = cell->slot;
                }
            }
            if (slot < 0) slot = GetOrDecodeTileSlot(byteOffset, bpp8, pal, palBank, hflip, vflip, false, brightAdjust);

            /* GBA BGCNT priority is 0=highest (drawn on top), 3=lowest
             * (drawn furthest back) -- the inverse of sortKey's own
             * ascending-draws-first-i.e.-furthest-back convention, so it
             * must be inverted here. Getting this backwards (using
             * `priority` directly) meant a BG with priority 3 -- meant to
             * be the backmost layer -- was instead drawn last/on top,
             * painting over every other BG and every OBJ; confirmed via
             * GPUDIAG logs during real gameplay where the priority-3 BG
             * layer was the only thing visible on screen. Same-priority
             * tiebreak: lower BG index draws later (on top), matching GBA
             * hardware (BG0 > BG1 > BG2 > BG3 at equal priority). */
            int sortKey = (3 - priority) * 10 + (3 - bgIndex);
            /* Determine depthTier. Parallax has to follow the SAME ordering
             * the 2D compositor uses, which on GBA is BGCNT priority -- not
             * the BG index.
             *
             * This used to force bgIndex 0 to tier 3 (+1.8f, nearest of all)
             * on the assumption that BG0 is always the HUD/dialog/text
             * overlay. That holds on menu and text screens; it is flatly
             * wrong during gameplay, where BG0 is just another world layer
             * whose priority the room picks. Crateria room 8 is the case
             * that exposed it: BG0CNT=0x4005 (priority 1) carries the big
             * Chozo statue backdrop while BG1CNT=0x4204 (priority 0) carries
             * the platforms. Samus is OBJ priority 1, which beats a
             * priority-1 BG (equal priority -> OBJ wins), so she correctly
             * draws OVER the statue in 2D -- but the +1.8f tier shoved that
             * same statue in front of her the moment the 3D slider came up.
             * Confirmed from an on-device IO dump of that room.
             *
             * So: the BG0-is-an-overlay rule now applies only outside real
             * gameplay (GM_INGAME == 4, or GM_DEMO == 11: game_state.h),
             * which is where BG0 genuinely is the text/dialog layer. In
             * gameplay every BG, BG0 included, maps by its own priority. */
            int depthTier = PortStereoDepth_BgTier(&sDepthState, bgIndex);
            /* Hand-picked exceptions, if a correction list was built in.
             *
             * The block moves in BOTH senses: its depth plane AND its 2D draw
             * order. Changing only the depth was tried first and is not what
             * the corrections are for -- a tile the room paints over Samus
             * still painted over her, just flat, so the thing being corrected
             * stayed on screen. These entries exist precisely because the
             * room's own layering is wrong for a stereo image, so honouring
             * half of it fixes nothing. */
            const unsigned corr = TILE_CORR_MASK(tx, ty);
            if (corr & CORR_LAYER_FIX) {
                int dest = PortLayerFix_DestFor(bgIndex, (fixOriginTileX + tx) >> 1,
                                                (fixOriginTileY + ty) >> 1);
                if (dest >= 0) {
                    if (dest >= 4) {
                        /* Sprite level, which the workbench offers as "in
                         * front of everything": the frontmost bucket, above
                         * every BG and every sprite. */
                        depthTier = PortStereoDepth_ObjTier(&sDepthState, 1);
                        sortKey = (3 - 0) * 10 + 4;
                    } else {
                        depthTier = PortStereoDepth_BgTier(&sDepthState, dest);
                        sortKey = (3 - sDepthState.priority[dest]) * 10 + (3 - dest);
                    }
                }
            }
            /* Visible item tank (animated tile, no block-map entry, so not
             * reachable by the layer-fix list above): as a BG1 tile it would
             * inherit the BG play plane, which sits nearer the viewer than
             * the world-sprite plane and makes the tank read as floating in
             * front of Samus. Move ONLY its depth to Samus's OBJ plane; the
             * 2D draw order (sortKey) is left alone, so occlusion against the
             * scenery is unchanged. */
            if (corr & CORR_TANK) {
                depthTier = PortStereoDepth_ObjTier(&sDepthState, 1);
            }
            /* Door footprint (per-row spans from port_ppu_mzm.c: the door
             * columns, a couple of rows above/below, each grown to the end
             * of the BG2 lintel/sill run): the framed tunnel sits on the
             * play plane while the BG2 ledge stays a plane back, wedging
             * Samus into the gap. Pull those tiles' DEPTH onto the play
             * plane so the doorway reads as one object; 2D draw order is
             * left untouched, so a BG2 ledge tile still draws behind Samus
             * and behind BG1 exactly as before -- only its parallax stops
             * sinking away from the frame. BG3 is excluded (roomHasDoorDepth
             * is false for it). TileHasOpaquePixel above already skipped
             * blank tiles, so the open doorway itself is never touched. */
            if (corr & CORR_DOOR) {
                depthTier = PORT_TIER_BG_PLAY;
            }
            /* A bank the palette fade covers was decoded from the source
             * copy (sBgPalEff), so the fade is applied at draw time. */
            sPushFx = (uint8_t)(layerFx | ((sPalFadeOn && ((sPalFadeBanks >> palBank) & 1u)) ? ITEM_FX_PALFADE : 0));
            PushItem(slot, drawX, drawY, sortKey, depthTier, blendAlpha, rectWinVis, false);
        }
    }
    PortGpu_PerfPhaseAdd(PERF_PHASE_BG_TILES, PortGpu_Ticks() - tPass);
}

/* Issue #29: gather BG3's visible tiles into sHazeTiles[] for the offscreen
 * ripple pass instead of pushing them to sDrawItems. A stripped-down
 * CollectBgLayer(3): BG3 in every affected room is the backmost, opaque,
 * non-windowed, non-first-target layer, so priority / depth tier / window
 * tags / blend / brighten-darken / layer-fix redirection are all dropped.
 * The frame-level scroll (sHazeBakeHofs, from PortHaze_Bg3RowScroll) is
 * baked in here; the per-scanline delta is applied later in HazeBlitStrips. */
static void CollectHazeBg3(void) {
    sHazeTileCount = 0;

    const int bgIndex = 3;
    uint16_t bgcnt = (uint16_t)(gIoMem[0x08 + bgIndex * 2] | (gIoMem[0x09 + bgIndex * 2] << 8));
    uint32_t charBase = (uint32_t)((bgcnt >> 2) & 3u) * 0x4000u;
    bool bpp8 = ((bgcnt >> 7) & 1u) != 0;
    uint32_t screenBase = (uint32_t)((bgcnt >> 8) & 0x1Fu) * 0x800u;
    uint16_t sizeFlag = (uint16_t)((bgcnt >> 14) & 3u);
    int mapWidthTiles = (sizeFlag & 1u) ? 64 : 32;
    int mapHeightTiles = (sizeFlag & 2u) ? 64 : 32;
    int blocksPerRow = mapWidthTiles / 32;

    /* WIDE: bake past the GBA frame too, the same range CollectBgLayer(3)
     * would walk -- BG3 slides by its own share of the view's slide, so its
     * extent on each side is the margin minus / plus that share. The bake
     * texture's (0,0) is layer pixel (-eL, -eT), HAZE_MARGIN further left. */
    const int lsX = WideLayerShift(bgIndex, sWideView.shiftX, false);
    const int lsY = WideLayerShift(bgIndex, sWideView.shiftY, true);
    const int eL = sWideMarginX - lsX, eR = sWideMarginX + lsX;
    const int eT = sWideMarginY - lsY, eB = sWideMarginY + lsY;
    sHazeMarginX = sWideMarginX;
    sHazeMarginY = sWideMarginY;
    sHazeRows = 160 + eT + eB;
    if (sHazeRows > HAZE_RT_H) sHazeRows = HAZE_RT_H; /* sHazeRowDelta's size */
    if (sWideOn) {
        /* The game's table only has the 160 frame lines; compute every row
         * from the wave itself, so the surface lands on the right row even
         * out in the margins. Keeps the table's rows if that is not
         * available yet (first frame of the effect): only the margins then
         * sit still. */
        int16_t tableDelta[160];
        memcpy(tableDelta, sHazeRowDelta, sizeof(tableDelta));
        if (!PortHaze_Bg3WaveRows(sHazeRowDelta, sHazeRows, -eT, sWideView.shiftY - lsY,
                                  &sHazeBakeHofs)) {
            for (int r = 0; r < sHazeRows; ++r) {
                const int line = r - eT;
                sHazeRowDelta[r] = (line >= 0 && line < 160) ? tableDelta[line] : 0;
            }
        }
    }

    int scrollX = (int)(sHazeBakeHofs & 0x1FF);
    int scrollY = (int)((uint16_t)(gIoMem[0x1E] | (gIoMem[0x1F] << 8)) & 0x1FFu);

    const uint16_t *pal = sBgPalEff;
    const int bytesPerTile = bpp8 ? 64 : 32;
    int startTileX = scrollX / 8;
    int startTileY = scrollY / 8;
    int fineX = scrollX % 8;
    int fineY = scrollY % 8;

    /* Layer map: keep BG3's cells current and let the ripple read its strips
     * straight from there (HazeRippleFromMap) -- no per-tile bake, no frame
     * of lag. The strips reach HAZE_MARGIN past the view on each side. */
    sHazeFromMap = sLmReady[bgIndex] && sHazeRippleReady;
    if (sHazeFromMap) {
        /* Where the layer map keeps the layer: the scroll followed step by step, modulo the
         * map's own size, not the 9-bit scroll register. A map larger than the register's
         * 512 (the Vita's LM_W / LM_H) would put the layer somewhere else whenever the
         * register wraps -- a camera bobbing one pixel at the room's top edge flips BG3VOFS
         * between 0 and 511 -- and the ripple then read cells nothing drew: the background
         * blinked out in blocks. Where the map is no larger than the register (the 3DS) this
         * is the register's own value. VRAM is still read from the register's tiles. */
        static int sLmAbsX, sLmAbsY;
        sLmAbsX = (sLmAbsX + ((((scrollX - sLmAbsX) & 0x1FF) + 256) & 0x1FF) - 256) & (LM_W - 1);
        sLmAbsY = (sLmAbsY + ((((scrollY - sLmAbsY) & 0x1FF) + 256) & 0x1FF) - 256) & (LM_H - 1);
        const int lmTileX = sLmAbsX / 8, lmTileY = sLmAbsY / 8;
        LayerMapPass pass = LayerMapBegin(bgIndex, charBase, bpp8);
        const uint32_t now = pass.stampNow;
        const int xLo = -eL - HAZE_MARGIN, xHi = 240 + eR + HAZE_MARGIN; /* layer px, [lo, hi) */
        const int yLo = -eT, yHi = 160 + eB;
        const int txLo = (xLo + fineX) >> 3, txHi = (xHi - 1 + fineX) >> 3;
        const int tyLo = (yLo + fineY) >> 3, tyHi = (yHi - 1 + fineY) >> 3;
#define HZ_PROCESS(TX, TY)                                                                      \
        do {                                                                                    \
            const int tileRow_ = (startTileY + (TY)) & (mapHeightTiles - 1);                    \
            const int tileCol_ = (startTileX + (TX)) & (mapWidthTiles - 1);                     \
            const uint32_t mapAddr_ = screenBase +                                              \
                (uint32_t)(tileCol_ / 32 + (tileRow_ / 32) * blocksPerRow) * 0x800u +           \
                (uint32_t)((tileRow_ % 32) * 32 + tileCol_ % 32) * 2u;                          \
            LayerMapCheckCell(bgIndex, &pass, (lmTileX + (TX)) & (LM_COLS - 1),                 \
                              (lmTileY + (TY)) & (LM_ROWS - 1),                                 \
                              PortGpu_GbaHalf(gVram + mapAddr_),                                \
                              charBase, bpp8, false);                                           \
        } while (0)
        /* Same incremental look as CollectBgLayer's (see there): BG3 here is
         * always plain VRAM, no WIDE block map and no corrections. */
        uint32_t key = 2166136261u;
#define HZ_KEY(V) (key = (key ^ (uint32_t)(V)) * 16777619u)
        HZ_KEY(0x4A2Eu); HZ_KEY(screenBase); HZ_KEY(mapWidthTiles); HZ_KEY(mapHeightTiles); HZ_KEY(bpp8);
#undef HZ_KEY
        LayerMapScan* sc = &sLmScan[bgIndex];
        int dX = ((lmTileX - sc->startTileX) + LM_COLS / 2) & (LM_COLS - 1); dX -= LM_COLS / 2;
        int dY = ((lmTileY - sc->startTileY) + LM_ROWS / 2) & (LM_ROWS - 1); dY -= LM_ROWS / 2;
        const bool full = !sc->valid || sc->key != key || sLmStateStamp[bgIndex] == now ||
                          sc->frame + 1 != now || dX > 16 || dX < -16 || dY > 16 || dY < -16;
        if (full) {
            for (int ty = tyLo; ty <= tyHi; ++ty)
                for (int tx = txLo; tx <= txHi; ++tx) HZ_PROCESS(tx, ty);
        } else {
            const int oTxLo = sc->txLo - dX, oTxHi = sc->txHi - dX;
            const int oTyLo = sc->tyLo - dY, oTyHi = sc->tyHi - dY;
            for (int ty = tyLo; ty <= tyHi; ++ty) {
                const bool rowWasIn = ty >= oTyLo && ty <= oTyHi;
                for (int tx = txLo; tx <= txHi; ++tx)
                    if (!rowWasIn || tx < oTxLo || tx > oTxHi) HZ_PROCESS(tx, ty);
            }
            if (sChunksChangedNow > 0) {
                const uint32_t mapBytes = (uint32_t)(mapWidthTiles / 32) * (uint32_t)(mapHeightTiles / 32) * 0x800u;
                const uint32_t c0 = screenBase / VRAM_CHUNK_BYTES;
                uint32_t c1 = (screenBase + mapBytes) / VRAM_CHUNK_BYTES;
                if (c1 > VRAM_CHUNKS) c1 = VRAM_CHUNKS;
                for (uint32_t c = c0; c < c1; ++c) {
                    if (sChunkStamp[c] != now) continue;
                    const uint32_t off = c * VRAM_CHUNK_BYTES - screenBase;
                    const int sb = (int)(off / 0x800u), within = (int)(off % 0x800u);
                    const int mapRow = (sb / blocksPerRow) * 32 + within / 64;
                    const int mapCol0 = (sb % blocksPerRow) * 32 + (within % 64) / 2;
                    const int ty0 = (mapRow - startTileY) & (mapHeightTiles - 1);
                    for (int ty = ty0 - 2 * mapHeightTiles; ty <= tyHi; ty += mapHeightTiles) {
                        if (ty < tyLo) continue;
                        for (int k = 0; k < 16; ++k) {
                            const int tx0 = (mapCol0 + k - startTileX) & (mapWidthTiles - 1);
                            for (int tx = tx0 - 2 * mapWidthTiles; tx <= txHi; tx += mapWidthTiles)
                                if (tx >= txLo) HZ_PROCESS(tx, ty);
                        }
                    }
                }
                uint32_t changedTile[1024 / 32];
                memset(changedTile, 0, sizeof(changedTile));
                bool anyTile = false;
                const uint32_t bytesPer = bpp8 ? 64u : 32u;
                for (uint32_t t = 0; t < 1024; ++t) {
                    const uint32_t c = (charBase + t * bytesPer) / VRAM_CHUNK_BYTES;
                    if (c >= VRAM_CHUNKS) break;
                    if (sChunkStamp[c] == now || (bpp8 && c + 1 < VRAM_CHUNKS && sChunkStamp[c + 1] == now)) {
                        changedTile[t >> 5] |= 1u << (t & 31);
                        anyTile = true;
                    }
                }
                bool anyBank = false;
                for (int b = 0; b < 17; ++b) anyBank |= (sLmBankStamp[bgIndex][b] == now);
                if (anyTile || anyBank) {
                    for (int ty = tyLo; ty <= tyHi; ++ty) {
                        const int cellRow = (lmTileY + ty) & (LM_ROWS - 1);
                        for (int tx = txLo; tx <= txHi; ++tx) {
                            const int cellCol = (lmTileX + tx) & (LM_COLS - 1);
                            const LayerMapCell* cell = &sLmCells[bgIndex][cellRow][cellCol];
                            const unsigned t = cell->entry & 0x3FFu;
                            const int bank = bpp8 ? 16 : (cell->entry >> 12) & 0x0F;
                            if (((changedTile[t >> 5] >> (t & 31)) & 1u) || sLmBankStamp[bgIndex][bank] == now)
                                LayerMapCheckCell(bgIndex, &pass, cellCol, cellRow, cell->entry, charBase, bpp8,
                                                  false);
                        }
                    }
                }
            } else {
                /* No BG chunk changed; a palette bank still can have. */
                bool anyBank = false;
                for (int b = 0; b < 17; ++b) anyBank |= (sLmBankStamp[bgIndex][b] == now);
                if (anyBank) {
                    for (int ty = tyLo; ty <= tyHi; ++ty)
                        for (int tx = txLo; tx <= txHi; ++tx) HZ_PROCESS(tx, ty);
                }
            }
        }
#undef HZ_PROCESS
        sc->valid = true;
        sc->frame = now;
        sc->key = key;
        sc->startTileX = lmTileX;
        sc->startTileY = lmTileY;
        sc->txLo = txLo; sc->txHi = txHi; sc->tyLo = tyLo; sc->tyHi = tyHi;
        sLmOpCount[bgIndex] = pass.ops;
        sHazeMapScrollX = sLmAbsX;
        sHazeMapScrollY = sLmAbsY;
        sHazeMapEL = eL;
        sHazeMapET = eT;
        return;
    }

    const int txMin = -1 - (eL + 7) / 8, txMax = 31 + (eR + 7) / 8;
    const int tyMin = -(eT + 7) / 8, tyMax = 20 + (eB + 7) / 8;
    for (int ty = tyMin; ty <= tyMax; ++ty) {
        int tileRow = (startTileY + ty) & (mapHeightTiles - 1);
        int screenBlockY = tileRow / 32;
        int localRow = tileRow % 32;
        for (int tx = txMin; tx <= txMax; ++tx) {
            int tileCol = (startTileX + tx) & (mapWidthTiles - 1);
            int screenBlockX = tileCol / 32;
            int localCol = tileCol % 32;
            int screenBlockIndex = screenBlockX + screenBlockY * blocksPerRow;
            uint32_t mapAddr = screenBase + (uint32_t)screenBlockIndex * 0x800u +
                               (uint32_t)(localRow * 32 + localCol) * 2u;
            uint16_t entry = PortGpu_GbaHalf(gVram + mapAddr);
            uint16_t tileId = entry & 0x3FFu;
            bool hflip = (entry & 0x0400u) != 0;
            bool vflip = (entry & 0x0800u) != 0;
            int palBank = (entry >> 12) & 0x0Fu;
            float drawX = (float)(tx * 8 - fineX);
            float drawY = (float)(ty * 8 - fineY);
            if (drawY <= (float)(-eT - 8) || drawY >= (float)(160 + eB) ||
                drawX <= (float)(-eL - 16) || drawX >= (float)(248 + eR)) continue;

            uint32_t byteOffset = charBase + (uint32_t)tileId * bytesPerTile;
            if (!TileHasOpaquePixel(byteOffset, bpp8)) continue;

            int slot = GetOrDecodeTileSlot(byteOffset, bpp8, pal, palBank, hflip, vflip, false,
                                           BRIGHT_ADJUST_NONE);
            if (slot < 0 || sHazeTileCount >= HAZE_MAX_TILES) continue;
            sHazeTiles[sHazeTileCount].img.tex = gPortGpuAtlasTex;
            sHazeTiles[sHazeTileCount].img.subtex = &sSlotSubtexTable[slot];
            sHazeTiles[sHazeTileCount].x = drawX + (float)eL;
            sHazeTiles[sHazeTileCount].y = drawY + (float)eT;
            ++sHazeTileCount;
        }
    }
}

/* Multi-tile OBJ blit: walks the sprite's width/height in 8x8 tiles and
 * pushes one atlas quad per subtile, honoring 1D/2D OBJ char mapping
 * (DISPCNT bit 6) and whole-sprite hflip/vflip (subtile position AND
 * texture flip both mirror, matching hardware). Affine OBJs (attr0 bit8) are
 * handled below via a per-subtile rotation+scale decomposition -- see the
 * comment further down. */
static void CollectSprite(int oamIndex, bool obj1D) {
    const uint16_t* oam = (const uint16_t*)gOamMem;
    uint16_t attr0 = oam[oamIndex * 4 + 0];
    uint16_t attr1 = oam[oamIndex * 4 + 1];
    uint16_t attr2 = oam[oamIndex * 4 + 2];

    bool isAffine = ((attr0 >> 8) & 1u) != 0u;
    if (((attr0 >> 9) & 1u) && !isAffine) return; /* disabled (non-affine hidden bit) */
    /* ResetFreeOam (src/init_helpers.c) parks every unused slot as an 8x8
     * sprite at x=255, y=255: off the GBA's right edge, but inside the WIDE
     * view -- where it drew OBJ tile 0, i.e. a piece of Samus, at the top of
     * the extra area on the right. */
    if (attr0 == 0x00FFu && attr1 == 0x00FFu && attr2 == 0u) return;
    uint8_t objMode = (uint8_t)((attr0 >> 10) & 3u);
    if (objMode == 2) return; /* OBJ window: not a drawable sprite */

    uint8_t shape = (uint8_t)((attr0 >> 14) & 3u);
    uint8_t size = (uint8_t)((attr1 >> 14) & 3u);
    if (shape == 3) return; /* prohibited shape value */
    int width = kObjWidths[shape][size];
    int height = kObjHeights[shape][size];

    /* Double-size (attr0 bit9, only meaningful when affine): the sprite's
     * on-screen bounding box doubles so a rotated/scaled sprite has room to
     * grow without clipping against its own unrotated footprint (GBATek
     * 6.4.4). The sprite's own texture dimensions (width/height above) are
     * unaffected -- only the placement/culling box and the affine pivot
     * change. */
    bool doubleSize = isAffine && (((attr0 >> 9) & 1u) != 0u);
    int boundsWidth = doubleSize ? width * 2 : width;
    int boundsHeight = doubleSize ? height * 2 : height;

    /* OAM Y is 8 bits and X 9 (signed, wrapping): a value past the visible
     * range is a position above / left of the frame instead. The WIDE view
     * moves that cut-over out with the frame's edges. That is only a guess
     * for a sprite far out, so the sprites the game tags with their true
     * position (Port_Wide_NoteSlots) skip it. */
    int y = attr0 & 0xFFu;
    int x = (int)(attr1 & 0x1FFu);
    int originY, originX;
    /* Rooms and cutscenes tag their sprites (sprite.c, ProcessCutsceneOam), each from a clean
     * slate every frame; the other scenes do not, and their tags would be left over from play. */
    extern int16_t gMainGameMode;
    const bool tagged = !sWideScene || gMainGameMode == 10; /* GM_CUTSCENE */
    if (sWideOn && tagged && PortWide_SlotOrigin(oamIndex, &originY, &originX)) {
        /* The game recorded where this sprite really is, so pick the wrap of
         * y / x that lands nearest it. Exact for any part within 128 px
         * vertically / 256 horizontally of the origin, i.e. all of them. */
        y = originY + ((y - originY + 128) & 255) - 128;
        x = originX + ((x - originX + 256) & 511) - 256;
    } else if ((gMainGameMode == 4 || gMainGameMode == 11) && oamIndex < Port_Hud_GetOamCount()) {
        /* The HUD is placed for the GBA screen (the minimap pokes out above it, at y -6): its
         * wrap is the GBA's own, however far a large margin moves the cut-over. */
        if (y >= 160) y -= 256;
        if (x >= 240) x -= 512;
    } else {
        if (y >= 160 + sExtB) y -= 256;
        if (x >= 240 + sExtR) x -= 512;
    }

    bool bpp8 = ((attr0 >> 13) & 1u) != 0;
    /* attr1 bits12-13 are hflip/vflip only for non-affine OBJs -- for
     * affine OBJs those same bits are the top two bits of the 5-bit affine
     * parameter group index (attr1 bits9-13) instead, and flipping is
     * instead expressed via the sign of the affine matrix itself (GBATek
     * 6.4.4), so no separate flip here. */
    bool hflip = !isAffine && (((attr1 >> 12) & 1u) != 0u);
    bool vflip = !isAffine && (((attr1 >> 13) & 1u) != 0u);
    uint16_t baseTile = attr2 & 0x3FFu;
    uint8_t priority = (uint8_t)((attr2 >> 10) & 3u);
    uint8_t palBank = (uint8_t)((attr2 >> 12) & 0x0Fu);

    if (y >= 160 + sExtB || y + boundsHeight <= -sExtT || x >= 240 + sExtR || x + boundsWidth <= -sExtL) return;

    /* See CollectBgLayer's comment: rectWinVis tags items for the WIN0/WIN1
     * draw-time scissor mechanism; objWinVis is resolved per-subtile right
     * here via ObjWinItemVisible/sObjWinCovered instead. */
    WindowVis rectWinVis = sWindowActive ? sLayerWinVis[4] : WIN_VIS_ALWAYS;
    if (rectWinVis == WIN_VIS_NEVER) return;
    WindowVis objWinVis = sObjWindowActive ? sLayerWinVis[4] : WIN_VIS_ALWAYS;
    if (objWinVis == WIN_VIS_NEVER) return;

    const uint8_t* objBase = gVram + 0x10000u;
    const uint16_t* pal = (const uint16_t*)gObjPltt;
    const int bytesPerTile = bpp8 ? 64 : 32;
    int tilesW = width / 8;
    int tilesH = height / 8;

    /* BLDCNT layer id 4 = OBJ. A Semi-Transparent OBJ (attr0 mode 1) is
     * ALWAYS a blend 1st target and ALWAYS uses alpha blending, whatever
     * BLDCNT bit4 / bits 6-7 say (GBATEK). The Mother Brain eye is 16 such
     * sprites over Samus on the elevator (BG1) and the eye glow (BG0);
     * without this they draw opaque and hide both behind a solid blob. */
    bool objSemiTransparent = (objMode == 1);
#ifdef PORT_DEBUG_TOOLS_ACTIVE
    if (objSemiTransparent) { ++sDiagSemiTransColl; sDiagSemiTransX = x; sDiagSemiTransOam = oamIndex; }
    if (isAffine) ++sDiagAffineColl;
    if ((attr0 & 0x1000u)) ++sDiagMosaicColl;  /* attr0 bit12 = OBJ mosaic */
#endif
    BrightAdjust brightAdjust = BRIGHT_ADJUST_NONE;
    bool blendAlpha;
    if (objSemiTransparent) {
        blendAlpha = true;
    } else {
        bool isFirstTarget = sBldEffect != 0 && BldIsFirstTarget(sIoBldcnt, 4);
        if (isFirstTarget && sBldEffect == 2) brightAdjust = BRIGHT_ADJUST_BRIGHTEN;
        else if (isFirstTarget && sBldEffect == 3) brightAdjust = BRIGHT_ADJUST_DARKEN;
        blendAlpha = isFirstTarget && sBldEffect == 1;
    }

    /* Priority inverted for the same reason as CollectBgLayer above
     * (0=highest/on top, 3=lowest/backmost). OBJ draws above any BG of
     * equal priority (tiebreak=4, higher than any BG's 0-3), and lower OAM
     * index draws above higher index at equal priority -- callers iterate
     * OAM back-to-front (127..0) so a stable sort already preserves that
     * via insertion order. */
    int sortKey = (3 - priority) * 10 + 4;

    float affM00 = 1.0f, affM01 = 0.0f, affM10 = 0.0f, affM11 = 1.0f, affAngle = 0.0f;
    float affScaleX = 1.0f, affScaleY = 1.0f;
    float pivotX = 0.0f, pivotY = 0.0f;
    if (isAffine) {
        /* OBJ affine parameter groups reuse OAM's normally-unused 4th
         * halfword (each OAM entry is 4 halfwords: attr0,1,2,pad) across 4
         * consecutive entries -- group g's PA/PB/PC/PD live in that pad
         * halfword of OAM entries g*4+0..3 respectively (GBATek 6.4.4),
         * fixed-point 8.8 signed. Same values port/ppu/src/mode1.c's affine
         * OBJ path reads (its own mode1_memory.oam_mem layout differs, but
         * this project's gOamMem mirrors real GBA OAM layout directly, same
         * as the non-affine attr0/1/2 reads just above). */
        int affineGroup = (int)((attr1 >> 9) & 0x1Fu);
        int16_t pa = (int16_t)oam[(affineGroup * 4 + 0) * 4 + 3];
        int16_t pb = (int16_t)oam[(affineGroup * 4 + 1) * 4 + 3];
        int16_t pc = (int16_t)oam[(affineGroup * 4 + 2) * 4 + 3];
        int16_t pd = (int16_t)oam[(affineGroup * 4 + 3) * 4 + 3];
        float mPa = (float)pa / 256.0f, mPb = (float)pb / 256.0f;
        float mPc = (float)pc / 256.0f, mPd = (float)pd / 256.0f;

        /* GBA's affine OBJ matrix is a BACKWARD (screen -> texture) mapping
         * used for per-pixel sampling on real hardware (same formula
         * mode1.c's software path applies: texRel = M * screenRel, see its
         * affine OBJ pixel loop). This is a forward per-quad renderer, so
         * the matrix needs inverting to get screenRel = M^-1 * texRel
         * instead, placing each subtile at its correctly transformed screen
         * position. */
        float det = mPa * mPd - mPb * mPc;
        if (det > -0.0001f && det < 0.0001f) {
            /* Degenerate (non-invertible) matrix -- extremely rare
             * (effectively zero scale on one axis); draw nothing rather
             * than risk a divide-by-near-zero blowing up subtile positions
             * off-screen. */
            return;
        }
        affM00 = mPd / det;
        affM01 = -mPb / det;
        affM10 = -mPc / det;
        affM11 = mPa / det;

        /* Decompose the inverted matrix into rotation + independent x/y
         * scale for C2D_DrawParams (which only supports rotation about a
         * pivot plus axis-aligned w/h scale, no general shear) -- exact for
         * the common rotate+uniform-scale case (explosions, zoom effects;
         * see docs/3ds-gpu-renderer-window-affine-mosaic-feasibility-2026-08-21.md's
         * "confirmed occurring" note), an approximation only when the
         * source matrix also carries shear (rare in practice). Applying the
         * FULL (non-decomposed) matrix to each subtile's pivot-relative
         * center below keeps subtile PLACEMENT exact regardless of shear --
         * only each subtile's own shape can't shear via C2D_DrawParams. */
        affAngle = atan2f(affM10, affM00);
        affScaleX = sqrtf(affM00 * affM00 + affM10 * affM10);
        affScaleY = sqrtf(affM01 * affM01 + affM11 * affM11);
        /* Preserve a pure axis flip (negative determinant, e.g. mirrored
         * affine sprites) as a negated Y scale rather than losing it into
         * an extra 180-degree rotation from atan2 alone. */
        if (affM00 * affM11 - affM01 * affM10 < 0.0f) affScaleY = -affScaleY;

        pivotX = (float)(x + boundsWidth / 2);
        pivotY = (float)(y + boundsHeight / 2);
    }

    /* The sprite's depth plane and HUD status: the same for every subtile,
     * so worked out once (it asks four other modules). */
    extern int16_t gMainGameMode;
    bool inMapOrPauseScreen = gMainGameMode == 5;
    /* GM_INGAME, or GM_DEMO: the title screen's demos run the same in-game
     * frame (HudUpdateOam and the slot tags included). */
    const bool inPlay = gMainGameMode == 4 || gMainGameMode == 11;
    /* HUD sprites are exactly the OAM slots HudUpdateOam wrote
     * this frame -- it fills OAM from slot 0 and runs before every
     * sprite system in in_game.c's frame (SpriteDrawAll_*,
     * ParticleProcessAll, ProjectileDrawAll_*, SamusDraw), so the
     * count it publishes is a real boundary. See port_hud_oam.c.
     *
     * Three earlier signals for "this is real HUD, elevate it" each
     * failed on hardware:
     *  - OAM priority 0: also catches explosions, shot impacts,
     *    reload flashes and bombs, which use priority 0 as a
     *    "draw above everything" tool, not because they are HUD.
     *  - gNextOamSlot: a running cursor every sprite system keeps
     *    advancing all frame, so by the time it was read it covered
     *    Samus, enemies and save/map stations. Reading oamSlot
     *    INSIDE HudUpdateOam instead is what makes this work.
     *  - Palette bank 4/5 plus sprite shape: classifies a sprite by
     *    how it LOOKS rather than by what drew it. Bank 4 is not
     *    exclusively HUD in the real ROM data (the Morph Ball bomb
     *    sprite sits there too, which is why a shape test was bolted
     *    on), and the 2026-08-28 recording has a pulsing item orb on
     *    bank 4 in the middle of the play field. It happened to fall
     *    the right side of the shape test; nothing guaranteed it.
     *
     * Gated on gameplay so a stale count cannot leak into a mode
     * that never calls HudDraw: the map/pause branch above already
     * handles GM_MAP_SCREEN, and everywhere else these are world
     * sprites. */
    bool isRealHud = inPlay && oamIndex < Port_Hud_GetOamCount();
    /* In-game message / area-name banners (and the save cursor) are
     * ordinary sprites, so isRealHud never catches them, yet they
     * are an overlay and draw at OAM priority 0 in 2D. SpriteDraw
     * tags their OAM slots (port_overlay_text_oam.c); lift them to
     * the same front tier as the HUD so stereo does not sink the
     * flat text into Samus. */
    extern int Port_OverlayText_IsSlot(int oamIndex);
    bool isOverlayText = inPlay && Port_OverlayText_IsSlot(oamIndex);
    /* The escape countdown digits (PE_ESCAPE particle, tagged in
     * src/particle.c). Route them exactly like real HUD: HUD depth
     * tier, and off-screen with the HUD when that option is on. */
    extern int Port_OverlayText_IsEscapeSlot(int oamIndex);
    bool isEscapeHud = inPlay && Port_OverlayText_IsEscapeSlot(oamIndex);
    if (isEscapeHud) isRealHud = true;
    /* Per-sprite depth override (port_sprite_depth_oam.c): a few
     * sprite TYPES are authored to composite with a specific BG --
     * the Kraid/Ridley statues set their OAM priority to BG1's so
     * the sprite face blends with the BG that carries the top of
     * the head. SpriteDraw tags their slots; honour that here
     * instead of the one forced world-sprite plane. */
    int spriteDepthCode = inPlay ? Port_SpriteDepth_SlotCode(oamIndex)
                                               : PORT_SPRITE_DEPTH_NONE;
    int depthTier;
    if (inMapOrPauseScreen) {
        depthTier = (priority == 0) ? 5 : 6;
    } else if (isRealHud || isOverlayText) {
        depthTier = 5;
    } else if (spriteDepthCode == PORT_SPRITE_DEPTH_BG_COPLANAR) {
        depthTier = PortStereoDepth_BgTierForPriority(&sDepthState, priority);
    } else if (spriteDepthCode >= 0) {
        depthTier = spriteDepthCode;
    } else {
        /* World sprites: parallax must follow the same ordering the
         * 2D compositor already uses. An OBJ of priority p draws in
         * front of BGs whose priority is >= p and BEHIND those with
         * a lower priority, so a high-priority-number sprite has to
         * get a farther offset too -- otherwise a sprite the BGs
         * paint over still appears nearest to the viewer in stereo.
         * Priority 0/1 keeps tier 4's tuned -0.8f (Samus, enemies,
         * particles); 2 and 3 map to the new intermediate tiers. */
        depthTier = PortStereoDepth_ObjTier(&sDepthState, priority);
    }
    for (int ty = 0; ty < tilesH; ++ty) {
        for (int tx = 0; tx < tilesW; ++tx) {
            int srcTx = hflip ? (tilesW - 1 - tx) : tx;
            int srcTy = vflip ? (tilesH - 1 - ty) : ty;
            uint16_t tileIndex;
            if (obj1D) {
                tileIndex = (uint16_t)(baseTile + (srcTy * tilesW + srcTx) * (bpp8 ? 2 : 1));
            } else {
                /* 2D OBJ character mapping: the VRAM grid's row stride is
                 * always 32 char-slots of 0x20 bytes regardless of color
                 * depth (confirmed against port/ppu/src/mode1.c's own OBJ
                 * rendering, e.g. line ~2431: tile_row * 32 + tile_col, *2
                 * for 8bpp) -- only the column step doubles for 8bpp, since
                 * each 8bpp tile spans two horizontally-adjacent 4bpp-sized
                 * slots. Previously halved the row step to 16 for 8bpp,
                 * which is wrong and corrupted every row past the first of
                 * any multi-row 8bpp sprite (e.g. the Samus head portrait on
                 * the file-select screen). */
                tileIndex = (uint16_t)(baseTile + srcTy * 32 + srcTx * (bpp8 ? 2 : 1));
            }
            uint32_t byteOffset = (uint32_t)(objBase - gVram) + (uint32_t)tileIndex * bytesPerTile;
            if (!TileHasOpaquePixel(byteOffset, bpp8)) continue;

            /* GM_MAP_SCREEN == 5 (include/constants/game_state.h's GameMode
             * enum) covers every PauseScreenXxx variant -- plain map, chozo
             * hint, map download, item pickup -- not just gameplay. Tier 6
             * only applies there so real in-game Samus/enemy depth is
             * untouched. */
            if (!isAffine) {
                float drawX = (float)(x + tx * 8);
                float drawY = (float)(y + ty * 8);
                if (drawY <= -8.0f - (float)sExtT || drawY >= 160.0f + (float)sExtB ||
                    drawX <= -8.0f - (float)sExtL || drawX >= 240.0f + (float)sExtR) continue;
                if (sObjWindowActive && !ObjWinItemVisible(objWinVis, drawX, drawY)) continue;
                int slot = GetOrDecodeTileSlot(byteOffset, bpp8, pal, palBank, hflip, vflip, true, brightAdjust);
                const int before = sDrawItemCount;
                PushItem(slot, drawX, drawY, sortKey, depthTier, blendAlpha, rectWinVis, isRealHud);
                if (sDrawItemCount > before && (isRealHud || isOverlayText)) sDrawItems[before].screenFixed = true;
                continue;
            }

            int slot = GetOrDecodeTileSlot(byteOffset, bpp8, pal, palBank, hflip, vflip, true, brightAdjust);

            /* Subtile center relative to the sprite's own (unrotated)
             * texture pivot, then mapped through the FULL inverted affine
             * matrix (not the rotation/scale decomposition) to get this
             * subtile's exact transformed center in screen space -- see the
             * big comment above for why this keeps placement exact even
             * when the source matrix carries shear. */
            float relX = (float)(tx * 8 + 4) - (float)width * 0.5f;
            float relY = (float)(ty * 8 + 4) - (float)height * 0.5f;
            float dx = affM00 * relX + affM01 * relY;
            float dy = affM10 * relX + affM11 * relY;
            float screenCenterX = pivotX + dx;
            float screenCenterY = pivotY + dy;
            if (sObjWindowActive && !ObjWinItemVisible(objWinVis, screenCenterX, screenCenterY)) continue;
            /* Overlap-bleed only toward edges that have a same-sprite
             * neighbour, in texture-grid orientation (tx grows along the
             * quad's local +x, ty along local +y, regardless of the sprite's
             * rotation or flip). A 1x1 sprite gets none and draws exactly as
             * before. */
            uint8_t bleedEdges = 0;
            if (tx > 0)            bleedEdges |= 0x1; /* left  */
            if (tx < tilesW - 1)  bleedEdges |= 0x2; /* right */
            if (ty > 0)            bleedEdges |= 0x4; /* top   */
            if (ty < tilesH - 1)  bleedEdges |= 0x8; /* bottom */
            PushAffineItem(slot, screenCenterX, screenCenterY, affAngle, affScaleX, affScaleY, sortKey, depthTier, blendAlpha,
                           rectWinVis, bleedEdges);
        }
    }
}

/* WIDE scene sprite (port_scene_sprites.h): with WIDE + AI, a scene's sprite
 * that the GBA screen cut off is one texture, the game's pieces plus the
 * generated rest, drawn where the game put the sprite this frame. Sets hide[]
 * for the OAM entries it stands for. Pushed before the OAM entries, so it
 * sits behind every sprite of the same priority, as the trail's pieces do
 * behind the ship's (they follow it in OAM). */
static void CollectSceneSprite(bool obj1D, bool hide[128]) {
    static PortGpuSubtex sSub;
    extern int16_t gMainGameMode;
    const PortSceneSpriteDef* def = sWideScene && sWideOn ? PortSceneSprite_Find(gMainGameMode) : NULL;
    const uint16_t* oam = (const uint16_t*)gOamMem;
    int frame, ax, ay, slot;
    if (!def || !PortSceneSprite_Match(def, oam, hide, &frame, &ax, &ay, &slot)) {
        PortSceneSprite_Release();
        return;
    }
    /* The anchor comes out of OAM's 8-bit Y / 9-bit X: a cutscene tags the object's true
     * position (ProcessCutsceneOam), else the same cut-over as the sprites' (CollectSprite). */
    int originY, originX;
    if (gMainGameMode == 10 && PortWide_SlotOrigin(slot, &originY, &originX)) {
        ay = originY;
        ax = originX;
    } else {
        if (ay >= 160 + sExtB) ay -= 256;
        if (ax >= 240 + sExtR) ax -= 512;
    }
    const PortGpuTex* tex = PortSceneSprite_Texture(def, frame, (const uint16_t*)gObjPltt, obj1D);
    if (!tex) {
        memset(hide, 0, 128 * sizeof(bool));
        return;
    }
    const WindowVis rectWinVis = sWindowActive ? sLayerWinVis[4] : WIN_VIS_ALWAYS;
    if (rectWinVis == WIN_VIS_NEVER) return;
    /* The first piece's priority and mode stand for the sprite (the game
     * gives every piece the same). */
    const uint16_t attr0 = oam[slot * 4], attr2 = oam[slot * 4 + 2];
    const int priority = (attr2 >> 10) & 3;
    const bool blendAlpha = ((attr0 >> 10) & 3u) == 1u || (sBldEffect == 1 && BldIsFirstTarget(sIoBldcnt, 4));
    sSub = (PortGpuSubtex){
        .width = (uint16_t)def->width, .height = (uint16_t)def->height,
        .u0 = 0.0f, .v0 = 0.0f,
        .u1 = (float)def->width / (float)def->texWidth,
        .v1 = (float)def->height / (float)def->texHeight,
    };
    const int idx = AllocDrawItemSubtex(&sSub, (3 - priority) * 10 + 4);
    if (idx < 0) return;
    DrawItem* item = &sDrawItems[idx];
    item->img.tex = tex;
    item->x = (float)(ax + def->canvasDX);
    item->y = (float)(ay + def->canvasDY);
    item->w = (float)def->width;
    item->h = (float)def->height;
    item->angle = 0.0f;
    item->depthTier = (int8_t)PortStereoDepth_ObjTier(&sDepthState, priority);
    item->blendAlpha = blendAlpha;
    item->affine = false;
    item->winVis = rectWinVis;
    item->isHud = false;
    item->plainEnv = false;
}

/* Frames outside this scope fall back to the CPU renderer (port/ppu) for
 * that frame rather than drawing them wrong: forced blank (DISPCNT bit7 --
 * real hardware shows a blank white screen and skips all BG/OBJ rendering
 * entirely while this is set; a common trick during scene transitions/loads
 * to hide VRAM being rewritten -- ignoring it meant briefly rendering
 * whatever half-updated VRAM content existed at the exact moment a
 * transition hit, which lines up with "the image was cut/corrupted right as
 * a scene changed" from testing), affine BG (GBA mode != 0, the Tourian
 * self-destruct sequence per docs/3ds-port-ppu-audit.md), BOTH WIN0 and WIN1
 * simultaneously clipping the screen (a single active window -- WIN0 xor
 * WIN1 -- that actually clips IS now supported via the PICA200 scissor test,
 * see Port_GpuRenderer_RenderFrame's window-clip pass; two independently-
 * shaped rects at once is a rect-minus-a-rect region, not expressible as a
 * single scissor rect, so still falls back), or BG/OBJ mosaic. OBJ window
 * (attr0 objMode==2 sprites, DISPCNT bit15) IS now supported, on its own
 * (not combined with an actually-clipping WIN0/WIN1 -- see the OBJWIN check
 * below), via a CPU-rasterized coverage grid resolved at collection time --
 * see CollectBgLayer/CollectSprite's objWinVis handling and
 * ComputeObjWinMask in Port_GpuRenderer_RenderFrame. Affine OBJ
 * (attr0 bit8 set, rotated/scaled items -- explosions, per the "What I
 * actually measured" section of docs/3ds-gpu-renderer-window-affine-mosaic-feasibility-2026-08-21.md)
 * is now handled directly in CollectSprite, not rejected here.
 * BLDCNT (alpha blend/brighten/darken) is NOT excluded here anymore --
 * transparency.c sets it routinely for ordinary rooms (water overlays,
 * layering), not just rare fades, so rejecting it meant real gameplay almost
 * never used this renderer at all. See Port_GpuRenderer_RenderFrame for the
 * approximation (brighten/darken applied at tile-decode time, alpha blend
 * via a second GPU-blended draw pass). */
#ifdef PORT_DEBUG_TOOLS_ACTIVE
/* Throttled to avoid flooding mzm-debug.log at 60Hz -- one line every 30
 * *rejected* frames is enough to see the pattern during gameplay without
 * drowning the log. */
static void LogRejectReason(const char* reason) {
    static unsigned sRejectCounter;
    if ((sRejectCounter++ % 30u) == 0u) {
        char buf[96];
        snprintf(buf, sizeof(buf), "GPU_REJECT: %s", reason);
        Port_DebugLog(buf);
    }
}
#define REJECT(reason) do { LogRejectReason(reason); return false; } while (0)
#else
#define REJECT(reason) return false
#endif

/* WIN0H/WIN1H pack left in the high byte, right in the low byte (GBATEK);
 * WIN0V/WIN1V pack top high, bottom low. A window that spans the full
 * 240x160 screen clips nothing -- it is only being used as the vehicle for
 * WININ's per-layer enable bits, not for actual rectangle clipping. */
static bool WindowCoversFullScreen(uint16_t h, uint16_t v) {
    return (h == 0x00F0u /* left=0 right=240 */) && (v == 0x00A0u /* top=0 bottom=160 */);
}

bool Port_GpuRenderer_CanRenderFrame(void) {
    uint16_t dispcnt = (uint16_t)(gIoMem[0] | (gIoMem[1] << 8));
    if (dispcnt & (1u << 7)) REJECT("forced blank"); /* forced blank */
    if ((dispcnt & 7u) != 0u) {
        /* Mode 1 with a pure-scale 256x256 BG2 (the Tourian-escape "Samus
         * surrounded" sub-scene) is handled -- see CollectAffineBg2. Every
         * other non-zero mode still falls back to the CPU renderer. */
        if (!DetectAffineBg2()) REJECT("mode != 0");
    }

    /* src/transparency.c's TransparencySetRoomEffectsTransparency() enables
     * WIN1 unconditionally for essentially every normal room, but sizes it
     * to the full screen (WIN1H=SCREEN_SIZE_X, WIN1V=SCREEN_SIZE_Y) and sets
     * WININ_H to 0x3F (every BG/OBJ/effect layer enabled inside it) -- it is
     * using the window purely as GBA's mechanism for gating BLDCNT special
     * effects per layer, not to clip any region of the screen; that
     * full-screen-no-op case is allowed through unconditionally below (it
     * needs no scissor at all -- Port_GpuRenderer_RenderFrame's
     * sWindowActive stays false for it). A window that DOES shrink below
     * full screen (e.g. gSuitFlashEffect's shrunk WIN1 rect during the suit
     * flash, or file-select's reveal/wipe transition -- both confirmed via
     * the KEY_Y-marked play session, see the feasibility doc referenced
     * above) is now rendered via the PICA200 scissor test instead of falling
     * back, as long as only ONE of WIN0/WIN1 is doing the clipping -- see
     * the scope note in this function's header comment. */
    /* Multi-window clipping: WIN0 or WIN1 clipping alone is rendered via
     * the PICA200 scissor test (see Port_GpuRenderer_RenderFrame's
     * window-clip pass). OBJWIN alone is handled via a CPU-rasterized
     * coverage grid (ComputeObjWinMask). Neither of those needed a
     * fallback and still doesn't.
     *
     * The two cases below -- BOTH WIN0 and WIN1 actually clipping at once,
     * and BG mosaic -- are NOT implemented on the GPU path (no code here
     * combines two independently-shaped scissor rects into one, and
     * CollectBgLayer has no mosaic handling), unlike what an earlier
     * version of this comment claimed ("rendered natively on GPU"). Falls
     * back to the CPU rasterizer for both instead of silently drawing them
     * wrong, same as before this branch's rewrite removed these checks.
     * Not yet confirmed reachable in actual play (tracked in issue #15) --
     * restored defensively since there's no cost when they never fire, and
     * a real visual bug if they do and this doesn't fall back. */
    uint16_t win1h = (uint16_t)(gIoMem[0x42] | (gIoMem[0x43] << 8));
    uint16_t win1v = (uint16_t)(gIoMem[0x46] | (gIoMem[0x47] << 8));
    bool win0On = (dispcnt & (1u << 13)) != 0u;
    bool win1On = (dispcnt & (1u << 14)) != 0u;
    if (win0On && win1On) {
        uint16_t win0h = (uint16_t)(gIoMem[0x40] | (gIoMem[0x41] << 8));
        uint16_t win0v = (uint16_t)(gIoMem[0x44] | (gIoMem[0x45] << 8));
        bool win0Clips = !WindowCoversFullScreen(win0h, win0v);
        bool win1Clips = !WindowCoversFullScreen(win1h, win1v);
        if (win0Clips || win1Clips) REJECT("WIN0+WIN1");
    }

    uint16_t mosaic = (uint16_t)(gIoMem[0x4C] | (gIoMem[0x4D] << 8));
    if (mosaic != 0) {
        for (int bg = 0; bg < 4; ++bg) {
            uint16_t bgcnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
            if ((dispcnt & (1u << (8 + bg))) && ((bgcnt >> 6) & 1u)) REJECT("mosaic BG");
        }
    }
    if ((mosaic >> 8) != 0u) {
        /* OBJ mosaic (attr0 bit12, GBATek 6.4.4): the header comment above
         * has always claimed this falls back alongside BG mosaic, but until
         * now nothing here actually looked at individual sprites' mosaic
         * bit -- only BGCNT's per-BG mosaic enable (restored above) was
         * checked. Any sprite using OBJ mosaic
         * (e.g. Kraid's head fading in via SPRITE_STATUS_MOSAIC during
         * KRAID_POSE_GO_UP, src/sprites_ai/kraid.c's KraidInit) was
         * silently drawn unmosaic'd by the GPU path below -- CollectSprite
         * has no mosaic handling at all -- instead of falling back to the
         * CPU rasterizer that renders it correctly. Confirmed via L+R+X
         * memory dump during the Kraid fight: the un-mosaic'd GPU draw and
         * a second, correctly-mosaic'd draw both landed on screen, reading
         * as a duplicated "two heads" sprite. OBJ mosaic size lives in
         * mosaic's high byte (bits 8-11 horizontal, 12-15 vertical);
         * either being non-zero means mosaic would visibly apply if any
         * enabled sprite requests it. */
        const uint16_t* oam = (const uint16_t*)gOamMem;
        for (int i = 0; i < 128; ++i) {
            uint16_t attr0 = oam[i * 4 + 0];
            bool isAffine = ((attr0 >> 8) & 1u) != 0u;
            bool disabled = ((attr0 >> 9) & 1u) != 0u && !isAffine;
            if (disabled) continue;
            if (((attr0 >> 12) & 1u) != 0u) REJECT("OBJ mosaic");
        }
    }

    /* Issue #17 (Samus's death animation rendering wrong through this
     * renderer on real hardware) used to force a CPU-scanline fallback here
     * for the death scene's DISPCNT signature. RESOLVED at the source and
     * the workaround removed -- the scene renders correctly on the GPU path
     * now, confirmed on hardware. Two independent bugs, both of which the
     * death scene is simply the worst case for; see
     * docs/3ds-issue17-session-2026-09-02.md for the recording that
     * separated them:
     *   1. The eye targets were cleared to hardcoded black instead of the
     *      GBA backdrop (BG palette entry 0). Invisible while BG tiles
     *      cover the screen; this scene enables no BG layer at all and
     *      fades the backdrop to white through palette RAM, so the whole
     *      fade was dropped. See BackdropClearColor's use in
     *      Port_GpuRenderer_RenderFrame.
     *   2. The PICA200's texture cache was never invalidated after an
     *      in-place atlas redecode, so slots whose palette changed kept
     *      drawing stale texels. Hidden in ordinary frames, which thrash
     *      that cache; exposed by this scene's tiny working set plus a
     *      palette rewritten every frame. See the C3D_TexBind call after
     *      the dirty-row flush in Port_GpuRenderer_RenderFrame. */

    return true;
}
#undef REJECT

/* Renders the current GBA frame's tiles/sprites into both stereo top
 * targets (or just the left one when the 3D slider is off). Must run
 * inside a frame already opened with PlatformGpu3DS_BeginTopSceneGpu(); the
 * caller still finishes the frame with PlatformGpu3DS_EndBottom() as usual
 * (bottom screen is untouched here). */
/* ARM11 tick rate, same constant port_ppu_mzm.c's PORT_PPU_PERF_LOG uses
 * for its own (CPU-renderer-only, see that file's comment) timings --
 * needed here because NEITHER port_ppu_mzm.c's mode1 stats (only updated
 * when the GPU renderer is NOT used -- stale/leftover numbers otherwise,
 * not this frame's cost) NOR PlatformGpu3DS_GetStats's citro3d counters
 * (only cover actual GPU submission/texture-upload time) measure the CPU
 * cost of collection+hashing+decoding+sorting done in THIS function below
 * -- a real blind spot that made it impossible to tell whether previous
 * rounds of optimization here were even touching the actual bottleneck. */
#define PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC (PortGpu_TicksPerMs())
float sLastCollectMs, sLastDrawMs;
float sLastTileCollectMs, sLastAtlasUploadMs; /* collectMs split in two, see below */

/* Issue #20 draw-call census. The frame-time numbers alone (citro3d's
 * drawing/processing times, recorded per sample) say a frame went over
 * budget but not why: a scene can cost the same in submitted quads and
 * still take three times as long because every alpha-blended item breaks
 * the batch and re-reads the destination framebuffer. These make that
 * visible in a recording -- see Port_GpuRenderer_GetLastFrameDrawStats.
 * Summed over both eyes, reset once per RenderFrame. */
uint32_t sLastDrawCalls;
uint32_t sLastBlendTransitions;
uint8_t sLastEyesRendered;

void Port_GpuRenderer_GetLastFrameTimingMs(float* outCollectMs, float* outDrawMs) {
    if (outCollectMs) *outCollectMs = sLastCollectMs;
    if (outDrawMs) *outDrawMs = sLastDrawMs;
}

/* Recognise the power-bomb explosion darken+hole frame (issue #28, see
 * sPbFlashActive's comment) and derive the bright ellipse from the live
 * explosion state. Gate: the explosion AI is mid-blast
 * (gCurrentPowerBomb.animationState EXPLODING or IMPLODING) AND BLDCNT is in
 * brightness-decrease mode with the 4 BGs as first target -- the exact
 * BLDCNT src/haze.c sets for HAZE_VALUE_POWER_BOMB_EXPANDING/_RETRACTING.
 * Nothing else in the game combines those. Ellipse: centre = epicentre
 * minus BG1 scroll (same transform src/haze.c's Haze_PowerBombExpanding
 * uses), vertical radius = semiMinorAxis (screen px), horizontal radius =
 * 2x that (the game scales the window's X extent by 2). Read from
 * gCurrentPowerBomb, not gHazeValues, so it does not depend on the
 * HBlank/haze DMA plumbing this port stubs out. */
static bool DetectPowerBombFlash(void) {
    unsigned pbState = gCurrentPowerBomb[0];
    if (pbState != 3u && pbState != 4u) return false;   /* not EXPLODING / IMPLODING */

    uint16_t bldcnt = (uint16_t)(gIoMem[0x50] | (gIoMem[0x51] << 8));
    if (((bldcnt >> 6) & 3u) != 3u) return false;       /* not brightness-decrease */
    if ((bldcnt & 0x3Fu) != 0x0Fu) return false;        /* first target != {BG0..BG3} */

    unsigned semiMinor = gCurrentPowerBomb[2];
    if (semiMinor == 0u) return false;                  /* nothing to carve yet */

    int pbX = (int)(gCurrentPowerBomb[4] | (gCurrentPowerBomb[5] << 8));
    int pbY = (int)(gCurrentPowerBomb[6] | (gCurrentPowerBomb[7] << 8));
    sPbFlashCxGba = (float)(pbX - (int)gBg1XPosition) / 4.0f; /* SUB_PIXEL_TO_PIXEL */
    sPbFlashCyGba = (float)(pbY - (int)gBg1YPosition) / 4.0f;
    sPbFlashRyGba = (float)semiMinor;
    sPbFlashRxGba = (float)semiMinor * 2.0f;

    uint16_t bldy = (uint16_t)(gIoMem[0x54] | (gIoMem[0x55] << 8));
    int evy = (int)(bldy & 0x1Fu);
    if (evy > 16) evy = 16;
    sPbFlashEvy = evy;

#ifdef PORT_DEBUG_TOOLS_ACTIVE
    {
        static unsigned sPbLogCounter;
        if ((sPbLogCounter++ % 8u) == 0u) {
            char buf[128];
            snprintf(buf, sizeof(buf),
                     "PBFLASH state=%u semiMinor=%u c=(%.0f,%.0f) r=(%.0f,%.0f) evy=%d",
                     pbState, semiMinor, (double)sPbFlashCxGba, (double)sPbFlashCyGba,
                     (double)sPbFlashRxGba, (double)sPbFlashRyGba, sPbFlashEvy);
            Port_DebugLog(buf);
        }
    }
#endif
    return true;
}

/* WIDE view geometry for this frame: where the camera is and how far the
 * widened view has to slide to stay inside the room.
 *
 * A view wider than the GBA frame would poke past the camera's limits whenever
 * it is near one and show scenery that was never meant to be seen (or black
 * "outside the map"); instead the view is slid back inside (shiftX/Y, GBA px;
 * the world moves on screen by the negative of it). The camera itself is
 * untouched, so at a limit the scenery simply stops scrolling and Samus walks
 * on toward the border, and the side that is not blocked shows more. An extent
 * smaller than the view is centred, which is what leaves the black borders on
 * both sides of a single-screen room. */

static int WideAxisShift(int origin, int ext, int frame, int lo, int hi) {
    const int viewLo = origin - ext, viewHi = origin + frame + ext;
    if (hi - lo <= viewHi - viewLo) return (lo + hi - viewLo - viewHi) / 2; /* room fits: centre it */
    if (viewLo < lo) return lo - viewLo;
    if (viewHi > hi) return hi - viewHi;
    return 0;
}

/* Leaving-a-room state of ComputeWideView (see there). File scope so the
 * scene recorder can report it (Port_GpuRenderer_GetWideRecord). */
static WideView sHeld;
static bool sHeldValid, sLeaving, sTunnelStarted;
static int sTunnelX0, sTunnelY0;

static void ComputeWideView(void) {
    extern void PortPpuMzm_ScreenOrigin(int* outX, int* outY);
    WideView* v = &sWideView;
    /* Leaving a room. From the moment a room is left (SUB_GAME_MODE_LOADING_ROOM,
     * include/constants/game_state.h) the game loads the next room and
     * moves the camera while the screen still shows the old room, so a view
     * worked out from them would slide on its own: the view the last playing
     * frame had is kept while the old room is up. A door transition then
     * slides its tunnel (BG3) from the old room's door to the new room's, and
     * the view follows it there -- from the old room's view to the new one,
     * in step with the tunnel's own travel -- so the door arrives where the
     * new room's view has it instead of jumping by the difference between
     * the two views when the room changes. Transitions without a tunnel
     * (elevators, fades) take the new view as soon as the new room is in. */
    extern int16_t gSubGameMode1;
    enum { SUB_GAME_MODE_LOADING_ROOM = 3 };
    int tunX, tunY, tunTX, tunTY, tunPause;
    const int tunnel = PortPpuMzm_DoorTunnel(&tunX, &tunY, &tunTX, &tunTY, &tunPause);
    if (sHeldValid && (gSubGameMode1 == SUB_GAME_MODE_LOADING_ROOM || (sLeaving && gSubGameMode1 == 0))) {
        sLeaving = true;
        sTunnelStarted = false;
        *v = sHeld;
        /* The one frame between the rooms (InitAndLoadGenerics) of a transition without a tunnel:
         * the screen has faded to black, but the next room's load has already lit a few palette
         * banks (the door tubes' among them). Nothing in the GBA frame uses them; past it, the
         * margins showed those tiles at full brightness for that frame. Nothing is shown there
         * until the new room is in. */
        if (gSubGameMode1 == 0 && tunnel == PORT_DOOR_TUNNEL_NONE) {
            v->maskL = 0; v->maskR = 240; v->maskT = 0; v->maskB = 160;
        }
        return;
    }
    *v = (WideView){ 0 };
    /* The whole room: everything it has data for is shown, even the parts
     * the GBA camera never reaches (a neighbouring scroll region, the padding
     * blocks). Only what lies outside the room is black. Tried the camera's
     * scroll regions instead: the view then jumped every time Samus crossed
     * into another region and hid scenery that is really there. */
    PortPpuMzm_ScreenOrigin(&v->originX, &v->originY);
    const int roomW = gBgPointersAndDimensions.clipdataWidth;
    const int roomH = gBgPointersAndDimensions.clipdataHeight;
    if (roomW <= 0 || roomH <= 0) {
        /* No room loaded: leave the view centred on the frame. */
        v->loX = v->originX; v->hiX = v->originX + 240;
        v->loY = v->originY; v->hiY = v->originY + 160;
        v->maskL = 0; v->maskR = 240; v->maskT = 0; v->maskB = 160;
        return;
    }
    v->loX = 0; v->hiX = roomW * 16;
    v->loY = 0; v->hiY = roomH * 16;
    v->shiftX = WideAxisShift(v->originX, sWideMarginX, 240, v->loX, v->hiX);
    v->shiftY = WideAxisShift(v->originY, sWideMarginY, 160, v->loY, v->hiY);
    /* The view never slides further than its own margin, so what is collected
     * never has to reach past twice the margin on one side. */
    if (v->shiftX < -sWideMarginX) v->shiftX = -sWideMarginX;
    if (v->shiftX > sWideMarginX) v->shiftX = sWideMarginX;
    if (v->shiftY < -sWideMarginY) v->shiftY = -sWideMarginY;
    if (v->shiftY > sWideMarginY) v->shiftY = sWideMarginY;
    /* Samus's death puts her in the middle of the GBA frame on a black screen: the view is
     * centred on the frame, so she is in the middle of the screen too, whatever the room's edge
     * had slid the view by (at X1 most rooms slide it). */
    enum { SUB_GAME_MODE_DYING = 5 };
    if (gSubGameMode1 == SUB_GAME_MODE_DYING) v->shiftX = v->shiftY = 0;
    v->maskL = v->loX - v->originX; v->maskR = v->hiX - v->originX;
    v->maskT = v->loY - v->originY; v->maskB = v->hiY - v->originY;

    if (sLeaving && tunnel == PORT_DOOR_TUNNEL_SLIDING) {
        if (!sTunnelStarted) {
            sTunnelStarted = true;
            sTunnelX0 = tunX;
            sTunnelY0 = tunY;
        }
        /* How far along each axis the tunnel is. The game slides it
         * vertically, pauses, then slides it horizontally, and the view does
         * the same. An axis the tunnel does not travel on changes with the
         * other one: a vertical change with no vertical slide is spread over
         * the horizontal slide. It used to happen during the pause, three
         * frames: leaving a tall room from its bottom for one that fits, the
         * 1:1 view moved the hatch 160 px in those three frames while the
         * GBA's stands still. Only the hatch is on screen by then, so it
         * travels on a diagonal. With no slide at all, the pause. */
        const int dx = tunTX - sTunnelX0, dy = tunTY - sTunnelY0;
        float px = dx ? (float)(tunX - sTunnelX0) / (float)dx : -1.0f;
        if (px < 0.0f) px = (tunPause >= PORT_DOOR_TUNNEL_PAUSE_FRAMES) ? 1.0f : 0.0f;
        float py = dy ? (float)(tunY - sTunnelY0) / (float)dy
                 : dx ? px : (float)tunPause / (float)PORT_DOOR_TUNNEL_PAUSE_FRAMES;
        if (px > 1.0f) px = 1.0f;
        if (py > 1.0f) py = 1.0f;
        const WideView* h = &sHeld;
#define WIDE_LERP(A, B, T) ((A) + (int)((float)((B) - (A)) * (T) + ((B) >= (A) ? 0.5f : -0.5f)))
        v->shiftX = WIDE_LERP(h->shiftX, v->shiftX, px);
        v->shiftY = WIDE_LERP(h->shiftY, v->shiftY, py);
        v->maskL = WIDE_LERP(h->maskL, v->maskL, px);
        v->maskR = WIDE_LERP(h->maskR, v->maskR, px);
        v->maskT = WIDE_LERP(h->maskT, v->maskT, py);
        v->maskB = WIDE_LERP(h->maskB, v->maskB, py);
#undef WIDE_LERP
        return; /* sHeld stays the old room's until the slide is over */
    }
    sLeaving = false;
    sTunnelStarted = false;
    sHeld = *v;
    sHeldValid = true;
}

/* WIDE view for a scene (PortWide_SceneActive). There is no room: the extent
 * is the picture in the scene's background BG. The BG is 256 or 512 px on each
 * axis while the GBA shows 240x160 of it, but only part of it is picture: the
 * intro's 256x256 BGs hold a 256x160 or 256x176 picture, and the rest is blank
 * tiles or, worse, map entries pointing at tiles the scene never loaded (junk
 * the GBA never shows). So the extent starts as what the GBA shows and grows a
 * tile line at a time while the next column / row is drawn along (almost) the
 * whole frame; a blank or ragged line ends the picture on that side.
 *
 * VRAM out of the frame is only the picture while it holds still: the title
 * screen streams its pan, writing the tiles that left the frame over with the
 * ones about to come in, and loads other graphics there once the pan is over.
 * So a line out of the frame whose map entries or tile pixels change is left
 * out until the frame shows it again (SceneTrust). When lines inside the frame
 * change too, it is a new picture, and every line starts trusted again.
 *
 * Inside it the view slides as it does inside a room (WideAxisShift): an axis
 * where the picture is bigger than the view keeps the game's scroll until the
 * view reaches the picture's edge. An axis where it fits stays on the picture
 * while it is the same picture: the game's pans across it (the intro's, the
 * title's; at the Vita's 1:1 every one of them fits) are cancelled out, since
 * the view already shows all of it. Small moves still show, up to
 * SCENE_SHAKE_PX from where the view was last dragged (a shake).
 * Past the picture DrawWideRoomMasks leaves black, never the BG's repeat.
 *
 * The background BG is the biggest enabled text BG; on a tie the one drawn
 * furthest back (text and overlays sit in front of the picture). With none
 * (affine modes) the view stays the plain frame. */

enum { SCENE_LINE_FULL_PCT = 75 }; /* share of a line's cells that must be drawn */

/* Grows the frame's span of tile lines [first, last] (BG tile units, may run
 * past the BG's end: the BG wraps) on one axis while the next line out is
 * drawn. drawn(line) is how many of the line's cells along the other axis,
 * within the frame, hold a tile with pixels; cells is how many there are. */
static void SceneGrowSpan(const uint8_t* drawn, int lines, int cells, int* first, int* last) {
    const int need = (cells * SCENE_LINE_FULL_PCT + 99) / 100;
    while (*last - *first + 1 < lines && drawn[((*first - 1) % lines + lines) % lines] >= need) --*first;
    while (*last - *first + 1 < lines && drawn[(*last + 1) % lines] >= need) ++*last;
}

/* The picture of one text BG (see above), grown from the frame. */
static SceneSpan SceneLayerSpan(int bg, uint16_t cnt) {
    static const int kSizeW[4] = { 256, 512, 256, 512 };
    static const int kSizeH[4] = { 256, 256, 512, 512 };
    SceneSpan out = { 0 };
    const int w = kSizeW[(cnt >> 14) & 3], h = kSizeH[(cnt >> 14) & 3];
    const int cols = w / 8, rows = h / 8;
    const int ox = (int)(gIoMem[0x10 + bg * 4] | (gIoMem[0x11 + bg * 4] << 8)) & (w - 1);
    const int oy = (int)(gIoMem[0x12 + bg * 4] | (gIoMem[0x13 + bg * 4] << 8)) & (h - 1);
    /* The tile lines the frame shows (the frame's left edge is at ox, so
     * these run past the BG's end when it wraps). */
    int fx0 = ox >> 3, fx1 = (ox + 239) >> 3;
    int fy0 = oy >> 3, fy1 = (oy + 159) >> 3;
    const int frameCols = fx1 - fx0 + 1, frameRows = fy1 - fy0 + 1;

    /* Per column: how many of the frame's rows hold a drawn tile there; per
     * row, how many of the frame's columns. Screen blocks are 32x32 entries,
     * left to right then top to bottom. */
    const uint32_t charBase = ((cnt >> 2) & 3u) * 0x4000u;
    const uint32_t screenBase = ((cnt >> 8) & 31u) * 0x800u;
    const uint32_t tileBytes = (cnt & 0x80) ? 64u : 32u;
    uint8_t colDrawn[64] = { 0 }, rowDrawn[64] = { 0 };
    uint32_t colHash[64], rowHash[64];
    bool colIn[64], rowIn[64];
    for (int tx = 0; tx < cols; ++tx) {
        colHash[tx] = 2166136261u;
        colIn[tx] = ((tx - fx0) % cols + cols) % cols <= fx1 - fx0;
    }
    for (int ty = 0; ty < rows; ++ty) {
        rowHash[ty] = 2166136261u;
        rowIn[ty] = ((ty - fy0) % rows + rows) % rows <= fy1 - fy0;
        for (int tx = 0; tx < cols; ++tx) {
            const uint32_t block = (uint32_t)((tx >> 5) + (ty >> 5) * (w >> 8));
            const uint32_t at = screenBase + block * 0x800u + (uint32_t)(((ty & 31) * 32 + (tx & 31)) * 2);
            if (at + 2 > 0x10000u) continue;
            const uint16_t entry = PortGpu_GbaHalf(gVram + at);
            const uint32_t tile = charBase + (entry & 0x3FFu) * tileBytes;
            if (tile + tileBytes > 0x10000u) continue;
            const uint32_t* px = (const uint32_t*)(gVram + tile);
            uint32_t cell = entry, any = 0;
            for (uint32_t i = 0; i < tileBytes / 4; ++i) {
                any |= px[i];
                cell = (cell ^ px[i]) * 16777619u;
            }
            rowHash[ty] = (rowHash[ty] ^ cell) * 16777619u;
            colHash[tx] = (colHash[tx] ^ cell) * 16777619u;
            if (!any) continue;
            if (rowIn[ty]) ++colDrawn[tx];
            if (colIn[tx]) ++rowDrawn[ty];
        }
    }

    /* SceneTrust: which lines out of the frame changed while out of it. */
    SceneTrust* tr = &sSceneTrust[bg];
    bool fresh = tr->frame == 0 || tr->frame + 1 != sSceneFrame || tr->cnt != cnt;
    for (int i = 0; i < cols && !fresh; ++i) fresh = colIn[i] && colHash[i] != tr->colHash[i];
    for (int i = 0; i < rows && !fresh; ++i) fresh = rowIn[i] && rowHash[i] != tr->rowHash[i];
    for (int i = 0; i < cols; ++i) {
        tr->colBad[i] = !fresh && !colIn[i] && (tr->colBad[i] || colHash[i] != tr->colHash[i]);
        tr->colHash[i] = colHash[i];
    }
    for (int i = 0; i < rows; ++i) {
        tr->rowBad[i] = !fresh && !rowIn[i] && (tr->rowBad[i] || rowHash[i] != tr->rowHash[i]);
        tr->rowHash[i] = rowHash[i];
    }
    tr->frame = sSceneFrame;
    tr->cnt = cnt;
    for (int i = 0; i < cols; ++i) if (tr->colBad[i]) colDrawn[i] = 0;
    for (int i = 0; i < rows; ++i) if (tr->rowBad[i]) rowDrawn[i] = 0;

    SceneGrowSpan(colDrawn, cols, frameRows, &fx0, &fx1);
    SceneGrowSpan(rowDrawn, rows, frameCols, &fy0, &fy1);
    out.on = true;
    out.loX = fx0 * 8; out.hiX = (fx1 + 1) * 8;
    out.loY = fy0 * 8; out.hiY = (fy1 + 1) * 8;
    /* A picture the whole BG wide has no edge of its own but the BG's: put
     * the copy of it that holds the frame's centre there. */
    if (out.hiX - out.loX >= w) { out.loX = (ox + 120) / w * w; out.hiX = out.loX + w; }
    if (out.hiY - out.loY >= h) { out.loY = (oy + 80) / h * h; out.hiY = out.loY + h; }
    return out;
}

/* A cutscene stage with generated pictures, one per layer it extends (WIDE + AI,
 * PortScenePic_FindAll), or with a background that repeats on its own across the view
 * (PortScenePic_RepeatBgs). The view stays centred on the GBA frame and nothing is masked:
 * the pictures fill the margins. Each picture is drawn just behind its back BG's tiles
 * (CollectCutscenePictures), so it takes that BG's priority, stereo plane, brightness and
 * alpha blend; every BG draws only inside its picture (a BG no picture extends, such as
 * Ridley's other eyes, inside the first one), where VRAM holds the game's own art. False when
 * the stage has neither. */
enum { MAX_CUT_PICS = 4 };
static const PortScenePictureDef* sCutPics[MAX_CUT_PICS];
static const PortGpuTex* sCutPicTex[MAX_CUT_PICS];
static int sCutPicX[MAX_CUT_PICS], sCutPicY[MAX_CUT_PICS]; /* canvas top-left, GBA frame px */
static PortGpuSubtex sCutPicSubtex[MAX_CUT_PICS];
static int sCutPicCount;

/* Where (in BG px) the copy of a BG-px span nearest the frame's centre starts. */
static int NearestCopy(int ofs, int frame, int lo, int span, int size) {
    return (int)floorf((float)(ofs + frame / 2 - (lo + span / 2)) / (float)size + 0.5f) * size;
}

static void BgScroll(int bg, int* w, int* h, int* ox, int* oy) {
    const uint16_t cnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
    *w = (cnt & 0x4000) ? 512 : 256;
    *h = (cnt & 0x8000) ? 512 : 256;
    *ox = (int)(gIoMem[0x10 + bg * 4] | (gIoMem[0x11 + bg * 4] << 8)) & (*w - 1);
    *oy = (int)(gIoMem[0x12 + bg * 4] | (gIoMem[0x13 + bg * 4] << 8)) & (*h - 1);
}

static bool CutscenePictures(uint16_t dispcnt) {
    enum { GM_CUTSCENE_MODE = 10 };
    extern int16_t gMainGameMode;
    sCutPicCount = 0;
    if (gMainGameMode != GM_CUTSCENE_MODE) return false;
    const PortScenePictureDef* found[MAX_CUT_PICS];
    const int n = PortScenePic_FindAll(gMainGameMode, found, MAX_CUT_PICS);
    const int repeat = PortScenePic_RepeatBgs(gMainGameMode);
    if (n == 0 && !repeat) return false;

    int covered = 0;
    int firstX0 = 0, firstY0 = 0, firstX1 = 240, firstY1 = 160; /* frame px */
    bool haveFirst = false;
    for (int i = 0; i < n; ++i) {
        const PortScenePictureDef* pic = found[i];
        if (!(dispcnt & (0x100u << pic->bg))) continue; /* its layer is off: so is its picture */
        int w, h, ox, oy;
        BgScroll(pic->bg, &w, &h, &ox, &oy);
        const int dx = NearestCopy(ox, 240, pic->canvasX, pic->width, w);
        const int dy = NearestCopy(oy, 160, pic->canvasY, pic->height, h);
        const int k = sCutPicCount++;
        sCutPics[k] = pic;
        sCutPicX[k] = pic->canvasX + dx - ox;
        sCutPicY[k] = pic->canvasY + dy - oy;
        /* The game's own part, in frame px (the layers it covers scroll with it). */
        const int fx0 = pic->pictureX0 + dx - ox, fx1 = pic->pictureX1 + dx - ox;
        const int fy0 = pic->pictureY0 + dy - oy, fy1 = pic->pictureY1 + dy - oy;
        if (!haveFirst) { firstX0 = fx0; firstX1 = fx1; firstY0 = fy0; firstY1 = fy1; haveFirst = true; }
        const int mask = PortScenePic_BgMask(pic);
        covered |= mask;
        /* A picture whose texture holds the game's own art too (built from the game's data,
         * PortScenePic_FillGameArt): its layers draw only the tile lines of the GBA frame,
         * the one part VRAM is sure to hold. The Chozo wall of cutscene 11 is taller than its
         * map: past row 256 the map wraps to the wall's top until the game turns on the layer
         * that covers it, which the GBA frame never shows but the margins would. */
        const bool frameOnly = PortScenePic_HasGameArtSource(pic);
        for (int b = 0; b < 4; ++b) {
            if (!(mask & (1 << b))) continue;
            int bw, bh, bOx, bOy;
            BgScroll(b, &bw, &bh, &bOx, &bOy);
            SceneSpan sp = { true, fx0 + bOx, fx1 + bOx, fy0 + bOy, fy1 + bOy };
            if (frameOnly) {
                const int tx0 = (bOx >> 3) * 8, tx1 = (((bOx + 239) >> 3) + 1) * 8;
                const int ty0 = (bOy >> 3) * 8, ty1 = (((bOy + 159) >> 3) + 1) * 8;
                if (sp.loX < tx0) sp.loX = tx0;
                if (sp.hiX > tx1) sp.hiX = tx1;
                if (sp.loY < ty0) sp.loY = ty0;
                if (sp.hiY > ty1) sp.hiY = ty1;
            }
            sSceneSpan[b] = sp;
        }
    }
    for (int b = 0; b < 4; ++b) {
        if (covered & (1 << b)) continue;
        int w, h, ox, oy;
        BgScroll(b, &w, &h, &ox, &oy);
        if (repeat & (1 << b)) {
            /* The whole view and a tile more: the map wraps, the starfield with it. */
            sSceneSpan[b] = (SceneSpan){ true, ox - sWideMarginX - 8, ox + 240 + sWideMarginX + 8,
                                         oy - sWideMarginY - 8, oy + 160 + sWideMarginY + 8 };
        } else {
            sSceneSpan[b] = (SceneSpan){ true, firstX0 + ox, firstX1 + ox, firstY0 + oy, firstY1 + oy };
        }
    }
    WideView* v = &sWideView;
    v->originX = 0; v->originY = 0;
    v->shiftX = 0; v->shiftY = 0;
    v->loX = -sWideMarginX; v->hiX = 240 + sWideMarginX;
    v->loY = -sWideMarginY; v->hiY = 160 + sWideMarginY;
    v->maskL = v->loX; v->maskR = v->hiX; v->maskT = v->loY; v->maskB = v->hiY;
    return true;
}

/* The cutscene pictures whose back BG is `bg`, pushed just before that BG's tiles (same sort
 * key, and a bucket keeps the order items arrive in), with what the BG's own items get. */
static void CollectCutscenePictures(int bg) {
    for (int i = 0; i < sCutPicCount; ++i) {
        const PortScenePictureDef* pic = sCutPics[i];
        if (pic->bg != bg || !sCutPicTex[i]) continue;
        const uint16_t bgcnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
        const bool firstTarget = sBldEffect != 0 && BldIsFirstTarget(sIoBldcnt, bg);
        sCutPicSubtex[i] = (PortGpuSubtex){
            .width = (uint16_t)pic->width,
            .height = (uint16_t)pic->height,
            .u0 = 0.0f,
            .v0 = 0.0f,
            .u1 = (float)pic->width / (float)pic->texWidth,
            .v1 = (float)pic->height / (float)pic->texHeight,
        };
        const int idx = AllocDrawItemSubtex(&sCutPicSubtex[i], (3 - (bgcnt & 3)) * 10 + (3 - bg));
        if (idx < 0) continue;
        DrawItem* item = &sDrawItems[idx];
        item->img.tex = sCutPicTex[i];
        item->x = (float)sCutPicX[i];
        item->y = (float)sCutPicY[i];
        item->w = (float)pic->width;
        item->h = (float)pic->height;
        item->angle = 0.0f;
        item->depthTier = (int8_t)PortStereoDepth_BgTier(&sDepthState, bg);
        item->blendAlpha = firstTarget && sBldEffect == 1;
        item->affine = false;
        item->affBleedEdges = 0;
        item->winVis = WIN_VIS_ALWAYS;
        item->isHud = false;
        item->plainEnv = false;
        /* The texture is painted with the palette RAM, palette fades included: only the
         * brighten / darken is left for draw time. */
        item->gpuFx = (firstTarget && (sBldEffect == 2 || sBldEffect == 3)) ? ITEM_FX_BRIGHT : 0;
    }
}

enum { SCENE_SHAKE_PX = 3 };

/* How far the game's scroll `o` (mod the BG's size `size`) is from `*base`, at most
 * SCENE_SHAKE_PX either way; past that the base follows it. */
static int SceneShake(int o, int size, int* base) {
    int d = ((o - *base) % size + size + size / 2) % size - size / 2;
    if (d > SCENE_SHAKE_PX) { *base = o - SCENE_SHAKE_PX; d = SCENE_SHAKE_PX; }
    if (d < -SCENE_SHAKE_PX) { *base = o + SCENE_SHAKE_PX; d = -SCENE_SHAKE_PX; }
    return d;
}

static void ComputeSceneWideView(uint16_t dispcnt) {
    static const int kSizeW[4] = { 256, 512, 256, 512 };
    static const int kSizeH[4] = { 256, 256, 512, 512 };
    /* What the held shifts belong to (see above): the picture, by where it
     * starts in the BG (mod the BG's size) and how big it is. */
    static int sKeyBg = -1, sKeyCnt, sKeyX, sKeyW, sKeyY, sKeyH, sBaseX, sBaseY;
    WideView* v = &sWideView;
    *v = (WideView){ 0 };
    sScenePic = NULL;
    /* Before the layers' own extents: a stage with pictures sets every span itself, and
     * SceneLayerSpan's hashing of whole maps is the costliest part of this on the Old 3DS. */
    if (CutscenePictures(dispcnt)) {
        sKeyBg = -1;
        return;
    }
    const unsigned mode = dispcnt & 7u;
    const int textBgs = mode == 0 ? 4 : mode == 1 ? 2 : 0; /* mode 1: BG2 is affine */
    int best = -1, bestArea = 0, bestPrio = -1;
    for (int bg = 0; bg < 4; ++bg) {
        sSceneSpan[bg].on = false;
        if (bg >= textBgs || !(dispcnt & (0x100u << bg))) continue;
        const uint16_t cnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
        sSceneSpan[bg] = SceneLayerSpan(bg, cnt);
        const int size = (cnt >> 14) & 3, prio = cnt & 3;
        const int area = kSizeW[size] * kSizeH[size];
        if (area > bestArea || (area == bestArea && prio >= bestPrio)) {
            best = bg; bestArea = area; bestPrio = prio;
        }
    }
    v->loX = 0; v->hiX = 240;
    v->loY = 0; v->hiY = 160;
    v->maskL = 0; v->maskR = 240; v->maskT = 0; v->maskB = 160;
    if (best < 0) {
        sKeyBg = -1;
        /* The intro's fuzz is sprites only: no BG to extend, a procedural picture around them. */
        extern int16_t gMainGameMode;
        const PortScenePictureDef* fuzz = (dispcnt & 0x1000u) ? PortScenePic_FindFuzz(gMainGameMode) : NULL;
        if (fuzz) {
            sScenePic = fuzz;
            const int loX = fuzz->canvasX, hiX = loX + fuzz->width, loY = fuzz->canvasY, hiY = loY + fuzz->height;
            v->originX = 0; v->originY = 0;
            v->shiftX = WideAxisShift(0, sWideMarginX, 240, loX, hiX);
            v->shiftY = WideAxisShift(0, sWideMarginY, 160, loY, hiY);
            v->loX = loX; v->hiX = hiX; v->loY = loY; v->hiY = hiY;
            v->maskL = loX; v->maskR = hiX; v->maskT = loY; v->maskB = hiY;
            sScenePicX = loX; sScenePicY = loY;
        }
        return;
    }

    const uint16_t cnt = (uint16_t)(gIoMem[0x08 + best * 2] | (gIoMem[0x09 + best * 2] << 8));
    const int w = kSizeW[(cnt >> 14) & 3], h = kSizeH[(cnt >> 14) & 3];
    const int ox = (int)(gIoMem[0x10 + best * 4] | (gIoMem[0x11 + best * 4] << 8)) & (w - 1);
    const int oy = (int)(gIoMem[0x12 + best * 4] | (gIoMem[0x13 + best * 4] << 8)) & (h - 1);
    SceneSpan* sp = &sSceneSpan[best];
    int loX = sp->loX, hiX = sp->hiX, loY = sp->loY, hiY = sp->hiY;

    /* A scene with a generated picture: the view's extent is the picture's
     * canvas, and the BG itself draws only inside the game's own picture
     * (past it VRAM holds whatever the scene streamed there). The canvas is
     * in BG px; the copy of it used is the one nearest the frame (the BG
     * wraps). */
    extern int16_t gMainGameMode;
    sScenePic = PortScenePic_Find(gMainGameMode, best);
    if (sScenePic) {
        const PortScenePictureDef* pic = sScenePic;
        const int dx = (int)floorf((float)(ox + 120 - (pic->canvasX + pic->width / 2)) / (float)w + 0.5f) * w;
        const int dy = (int)floorf((float)(oy + 80 - (pic->canvasY + pic->height / 2)) / (float)h + 0.5f) * h;
        loX = pic->canvasX + dx; hiX = loX + pic->width;
        loY = pic->canvasY + dy; hiY = loY + pic->height;
        if (sp->loX < pic->pictureX0 + dx) sp->loX = pic->pictureX0 + dx;
        if (sp->hiX > pic->pictureX1 + dx) sp->hiX = pic->pictureX1 + dx;
        if (sp->loY < pic->pictureY0 + dy) sp->loY = pic->pictureY0 + dy;
        if (sp->hiY > pic->pictureY1 + dy) sp->hiY = pic->pictureY1 + dy;
        sScenePicX = loX - ox;
        sScenePicY = loY - oy;
    }

    const bool same = best == sKeyBg && cnt == sKeyCnt && (loX & (w - 1)) == sKeyX && hiX - loX == sKeyW &&
                      (loY & (h - 1)) == sKeyY && hiY - loY == sKeyH;
    sKeyBg = best; sKeyCnt = cnt;
    sKeyX = loX & (w - 1); sKeyW = hiX - loX;
    sKeyY = loY & (h - 1); sKeyH = hiY - loY;

    v->originX = ox; v->originY = oy;
    v->shiftX = WideAxisShift(ox, sWideMarginX, 240, loX, hiX);
    v->shiftY = WideAxisShift(oy, sWideMarginY, 160, loY, hiY);
    const bool fitsX = hiX - loX <= 240 + 2 * sWideMarginX, fitsY = hiY - loY <= 160 + 2 * sWideMarginY;
    /* A fitting axis: WideAxisShift centred the picture, wherever the game scrolled; only the
     * game's scroll within SCENE_SHAKE_PX of its base is added back. The base is dragged along by
     * a pan, so a pan moves the view by that much at most. */
    if (!same) { sBaseX = ox; sBaseY = oy; }
    if (fitsX) v->shiftX += SceneShake(ox, w, &sBaseX);
    if (fitsY) v->shiftY += SceneShake(oy, h, &sBaseY);
    if (v->shiftX < -sWideMarginX) v->shiftX = -sWideMarginX;
    if (v->shiftX > sWideMarginX) v->shiftX = sWideMarginX;
    if (v->shiftY < -sWideMarginY) v->shiftY = -sWideMarginY;
    if (v->shiftY > sWideMarginY) v->shiftY = sWideMarginY;
    v->loX = loX; v->hiX = hiX;
    v->loY = loY; v->hiY = hiY;
    v->maskL = loX - ox; v->maskR = hiX - ox;
    v->maskT = loY - oy; v->maskB = hiY - oy;
}

/* The frame is split in two so the CPU half can run while the GPU is still
 * drawing the previous frame (see Port_GpuRenderer_CollectFrame). */
bool sFrameCollected;

bool Port_GpuRenderer_CollectNeedsIdleGpu(void) {
    /* Each of these reassigns atlas slots the previous frame may still be
     * sampling (the reset at the top of Port_GpuRenderer_CollectFrame, and
     * the settle window after a room change, which empties the tile cache
     * every frame). An in-place redecode is not on this list: it only
     * changes what a slot shows to what it is about to show anyway. */
    return sCacheCount >= ATLAS_MAX_SLOTS / 2 || sSettleResetPending;
}

/* CPU half: walk VRAM/OAM, decode into the atlas, build the sorted item list.
 * Touches no GPU state, so it can run before C3D_FrameBegin -- which blocks
 * until the GPU has finished the previous frame. Running it there overlaps
 * this frame's collection with that frame's drawing instead of queueing one
 * behind the other. The atlas is the one thing both touch; see
 * Port_GpuRenderer_CollectNeedsIdleGpu for when that is not safe. */
void Port_GpuRenderer_CollectFrame(void) {
    if (!sInitialized) return;
    sSettleResetPending = false; /* set again below while the window lasts */
    uint64_t tStart = PortGpu_Ticks();
    VramDiffBeginFrame();
    memset(sSlotFreshThisFrame, 0, sizeof(sSlotFreshThisFrame));
    uint64_t tPhase = PortGpu_Ticks();
    PortGpu_PerfPhaseAdd(PERF_PHASE_VRAM_DIFF, tPhase - tStart);

    /* The tile cache (sCacheKeys/sCacheCount/hash table) intentionally does
     * NOT reset here -- see the comment on sHashBucketHead. Only reclaim it
     * proactively when it's nearly full, at this safe frame boundary (never
     * mid-frame: a mid-frame reset would invalidate slot indices already
     * baked into this frame's earlier DrawItems via SlotToUV). Headroom
     * used to be a mere 256 slots, which a real hardware session blew
     * straight through: GPUDIAG logged cache=4096 (the hard ceiling) twice
     * in one play session, once during a full-screen darken fade -- a
     * SINGLE frame's worth of newly-seen (offset,flip,palBank,...) tile
     * identities can comfortably exceed 256 (up to ~2600 raw BG tile
     * references alone in the worst case, before OBJ), so 256 headroom
     * left this reset unable to fire before overflow hit mid-frame and
     * every tile past the limit silently aliased to slot 0's stale
     * content -- confirmed as the actual cause of "scenery/menus missing"
     * on hardware. Half the atlas (2048) as headroom comfortably absorbs
     * any single frame's worst case in practice. */
    if (sCacheCount >= ATLAS_MAX_SLOTS / 2) {
#ifdef PORT_DEBUG_TOOLS_ACTIVE
        {
            char buf[64];
            snprintf(buf, sizeof(buf), "OBJTILE CACHE RESET at count=%d", sCacheCount);
            Port_DebugLog(buf);
        }
#endif
        for (int i = 0; i < HASH_BUCKETS; ++i) sHashBucketHead[i] = -1;
        sCacheCount = 0;
        ++sAtlasGen;
    }
    sDrawItemCount = 0;
    sLastLayerComposes = 0;
    /* sAnyDirtySlot / sDirtyRowMask are cleared by AtlasApplyStaged once the
     * rows are flushed: a frame that is collected but never drawn keeps its
     * staged tiles, and their rows, for the next one. */
    for (int i = 0; i < SORT_KEY_BUCKETS; ++i) sBucketHead[i] = -1;

    /* Palette hashes computed ONCE per frame here rather than per tile
     * reference -- see sCachePalHash's comment for why (used to be a
     * per-reference memcmp of up to 512 bytes, a real cost in GPUTIME
     * collectMs on hardware). gBgPltt/gObjPltt don't change mid-frame, so
     * every reference this frame can safely reuse these. */
    for (int b = 0; b < 16; ++b) sObjPalBankHash[b] = HashBytes(gObjPltt + b * 32, 32);
    sObjPalFullHash = HashBytes(gObjPltt, 512);
    /* The BG ones come from the effective palette, further down. */

    uint16_t dispcnt = (uint16_t)(gIoMem[0] | (gIoMem[1] << 8));
    bool obj1D = (dispcnt & (1u << 6)) != 0;

    /* BLDCNT/BLDALPHA/BLDY: computed once per frame, consumed by
     * CollectBgLayer/CollectSprite below (decide brighten/darken at decode
     * time, or flag items for the alpha-blend second pass) and by the draw
     * loop (EVA feeds the GPU blend constant). EVA/EVB/EVY are 5-bit fields
     * clamped to 16 on real hardware (GBATEK). */
    sIoBldcnt = (uint16_t)(gIoMem[0x50] | (gIoMem[0x51] << 8));
    sBldEffect = (uint8_t)((sIoBldcnt >> 6) & 3u);
    uint16_t bldalpha = (uint16_t)(gIoMem[0x52] | (gIoMem[0x53] << 8));
    uint16_t bldy = (uint16_t)(gIoMem[0x54] | (gIoMem[0x55] << 8));
    sBldEva = (int)(bldalpha & 0x1Fu);
    if (sBldEva > 16) sBldEva = 16;
    sBldEvb = (int)((bldalpha >> 8) & 0x1Fu);
    if (sBldEvb > 16) sBldEvb = 16;
    sBldEvy = (int)(bldy & 0x1Fu);
    if (sBldEvy > 16) sBldEvy = 16;

    /* Power-bomb explosion circular flash (issue #28, see sPbFlashActive).
     * When it fires, suppress the whole-screen darken bake (sBldEffect 0);
     * the darken is reapplied only outside the hole in the per-eye pass at
     * the end of RenderFrame. sWindowActive is cleared right after the
     * window block below so the degenerate zero-width WIN1 rect doesn't clip
     * BG3. */
    sPbFlashActive = DetectPowerBombFlash();
    if (sPbFlashActive) sBldEffect = 0;

    /* Window-clip state (see sWindowActive's comment): exactly one of
     * WIN0/WIN1 clipping is the only case Port_GpuRenderer_CanRenderFrame
     * lets through (both simultaneously clipping still falls back), so at
     * most one of these branches ever fires. WIN0 takes priority when both
     * are enabled but neither clips (the ordinary full-screen WININ-gating
     * case) -- matches GBA hardware's WIN0-over-WIN1 priority for pixels
     * inside both, though here both cover the whole screen so priority
     * between them doesn't actually matter for clipping, only which mask
     * gates layers. */
    sWindowActive = false;
    {
        bool win0On = (dispcnt & (1u << 13)) != 0u;
        bool win1On = (dispcnt & (1u << 14)) != 0u;
        uint16_t winin = (uint16_t)(gIoMem[0x48] | (gIoMem[0x49] << 8));
        uint16_t winout = (uint16_t)(gIoMem[0x4A] | (gIoMem[0x4B] << 8));
        uint16_t winH = 0, winV = 0;
        uint8_t insideMask = 0, outsideMask = (uint8_t)(winout & 0xFFu);
        if (win0On) {
            winH = (uint16_t)(gIoMem[0x40] | (gIoMem[0x41] << 8));
            winV = (uint16_t)(gIoMem[0x44] | (gIoMem[0x45] << 8));
            insideMask = (uint8_t)(winin & 0xFFu);
        }
        if (win1On && (!win0On || WindowCoversFullScreen(winH, winV))) {
            winH = (uint16_t)(gIoMem[0x42] | (gIoMem[0x43] << 8));
            winV = (uint16_t)(gIoMem[0x46] | (gIoMem[0x47] << 8));
            insideMask = (uint8_t)((winin >> 8) & 0xFFu);
        }
        /* Bit 5 of each window mask enables the colour effects (BLDCNT) there.
         * Where it says the same over the whole frame, it decides the effect for
         * the frame: a window that covers the screen leaves only its inside, an
         * empty one only the outside. The escape-ship cutscene leaves a brighten
         * in BLDCNT with an empty WIN0 and WINOUT's bit clear: the GBA shows it
         * unbrightened, and the GPU used to whiten the whole frame. A window that
         * covers part of the screen keeps the effect everywhere, as before, and
         * so do two windows at once. */
        if (win0On != win1On) {
            const int l = winH >> 8, r = (winH & 0xFFu) > 240u ? 240 : (int)(winH & 0xFFu);
            const int t = winV >> 8, b = (winV & 0xFFu) > 160u ? 160 : (int)(winV & 0xFFu);
            const bool empty = l >= r || t >= b;
            const bool full = WindowCoversFullScreen(winH, winV);
            if ((full && !(insideMask & 0x20u)) || (empty && !(outsideMask & 0x20u))) sBldEffect = 0;
        }
        if ((win0On || win1On) && !WindowCoversFullScreen(winH, winV)) {
            sWindowActive = true;
            /* WINxH packs left in the high byte, right in the low byte;
             * WINxV packs top high, bottom low (GBATEK). Clamp to the GBA
             * screen bounds and to a non-negative width/height -- real
             * hardware treats a right<left or bottom<top rect as an empty
             * (zero-area) window rather than something to special-case
             * here. */
            int left = (int)(winH >> 8), right = (int)(winH & 0xFFu);
            int top = (int)(winV >> 8), bottom = (int)(winV & 0xFFu);
            if (left > 240) left = 240;
            if (right > 240) right = 240;
            if (top > 160) top = 160;
            if (bottom > 160) bottom = 160;
            if (right < left) right = left;
            if (bottom < top) bottom = top;
            sWinLeft = left;
            sWinTop = top;
            sWinRight = right;
            sWinBottom = bottom;
            for (int l = 0; l < 4; ++l) sLayerWinVis[l] = ComputeLayerWinVis(insideMask, outsideMask, l);
            sLayerWinVis[4] = ComputeLayerWinVis(insideMask, outsideMask, 4);
        }
    }

    /* Samus's close-up (issue #35): the game's WIN1 covers the whole GBA frame, so it is not a
     * clip there, but past the frame BG0 (its map wraps) and BG3 (its tiles are overwritten by
     * the close-up's graphics) only hold junk, and the sprites have no business there either.
     * The WIDE margins keep the room's clean layers, BG1 and BG2, for the close-up's picture to
     * fade over (DrawWideRoomMasks), the way the game's picture fades over the room inside the
     * frame. Clipped for real by the GPU scissor in the draw loop (sForceWinScissor). */
    sForceWinScissor = false;
    if (sWideOn && !sWideScene && !sWindowActive) {
        extern int PortPpuMzm_WideCloseUpActive(void);
        if (PortPpuMzm_WideCloseUpActive()) {
            sWindowActive = true;
            sForceWinScissor = true;
            sWinLeft = 0; sWinTop = 0; sWinRight = 240; sWinBottom = 160;
            sLayerWinVis[0] = WIN_VIS_INSIDE_ONLY;
            sLayerWinVis[1] = WIN_VIS_ALWAYS;
            sLayerWinVis[2] = WIN_VIS_ALWAYS;
            sLayerWinVis[3] = WIN_VIS_INSIDE_ONLY;
            sLayerWinVis[4] = WIN_VIS_INSIDE_ONLY;
        }
    }

    /* Power-bomb flash (issue #28): the game's WIN1 rect is zero-width here
     * (its per-scanline resize is exactly what this port can't do), which as
     * a real clip would drop BG3 entirely. The circular darken is drawn
     * separately at the end of RenderFrame, so just disable window clipping
     * for this frame. */
    if (sPbFlashActive) sWindowActive = false;

    /* OBJWIN state (see sObjWindowActive's comment): mutually exclusive
     * with sWindowActive by construction (Port_GpuRenderer_CanRenderFrame
     * rejects OBJWIN combined with an active WIN0/WIN1). WINOUT's high byte
     * (bits8-13) is the "inside the OBJWIN mask" per-layer enable -- the
     * OBJWIN counterpart to WININ's inside mask for WIN0/WIN1 -- while its
     * low byte (bits0-5, same bits sWindowActive's outsideMask already
     * reads above) is shared: "outside every active window" means the same
     * thing whether that window is a WIN0/WIN1 rect or the OBJWIN mask.
     * ComputeObjWinMask rasterizes the actual mask sprites into
     * sObjWinCovered BEFORE the BG/OBJ collection loops below run, since
     * CollectBgLayer/CollectSprite need it ready to resolve per-tile
     * visibility as they go. */
    /* OBJWIN is deliberately treated as NON-clipping here (no-op), matching
     * the CPU rasterizer / layer-workbench re-render. Its only confirmed use
     * is the pause SUIT screen (wireframe Samus as its own mask). There the
     * game sets WINOUT-high = BG3|OBJ, which a literal reading turns into
     * "inside the silhouette hide BG0-2, show BG3" -- and BG3 there is the
     * unrelated minimap tilemap (green squares), so on hardware that data
     * bled through Samus's outline (issue #16). The intended look is BG0-3
     * unaffected by the mask (BG2's opaque hexagon motif covers BG3
     * everywhere, inside the silhouette and out), which is exactly what
     * leaving every layer at WIN_VIS_ALWAYS produces. If a scene ever turns
     * up that needs OBJWIN to actually clip, this is where to revisit it. */
    sObjWindowActive = false;
    (void)ComputeObjWinMask;

    /* Depth depends on register state the collection loops below read one
     * layer at a time, so it is snapshotted once, up front, for all of them. */
    ComputeDepthState(dispcnt);

    /* Mode-1 affine BG2. When active, bg==2 in the collect loop below goes
     * to CollectAffineBg2 instead of the text-mode CollectBgLayer. */
    sAffineBg2Active = DetectAffineBg2();

    /* Issue #29: is this frame the single-layer BG3 ripple? If so, collect
     * BG3 for the offscreen strip pass and keep it out of the normal
     * back-to-front list. Windowed / power-bomb-flash frames fall through to
     * the flat path (kept simple: those never coincide with a ripple room). */
    sHazeActive = sHazeRtReady && (dispcnt & (1u << 11)) && !sWindowActive && !sPbFlashActive &&
                  PortHaze_Bg3RowScroll(sHazeRowDelta, &sHazeBakeHofs);
    /* WIDE view (port_wide_view.h). Left off only for the affine BG2 scene,
     * which draws as the plain frame. The BG3 haze pass widens with it
     * (CollectHazeBg3). Window frames widen too: the WIN0/WIN1 rect is not
     * used to clip anything in this renderer, only the per-layer inside /
     * outside visibility is (ItemPassesWindow), and that holds anywhere.
     * Excluding them flashed the plain frame for the one windowed frame at
     * the end of a power bomb. */
    sWideScene = PortWide_SceneActive();
    ++sSceneFrame; /* every frame, so a gap in the scene frames shows (SceneTrust) */
    sWideOn = (PortWide_GameActive() || sWideScene) && !sAffineBg2Active;
    sWideMarginX = sWideOn ? PortWide_MarginX() : 0;
    sWideMarginY = sWideOn ? PortWide_MarginY() : 0;
    PortWide_SetFrameDrawn(sWideOn);
    sScenePic = NULL;
    sScenePicOnTop = false;
    sCutPicCount = 0;
    if (!sWideOn) sWideView = (WideView){ 0 };
    else if (sWideScene) ComputeSceneWideView(dispcnt);
    else {
        ComputeWideView();
        /* Samus's close-up: its generated picture (WIDE + AI) fills the margins over the room's
         * layers. Canvas in BG0 px; the frame's top-left is BG0's scroll. */
        extern int PortPpuMzm_WideCloseUpActive(void);
        extern int16_t gMainGameMode;
        if (PortPpuMzm_WideCloseUpActive()) {
            sScenePic = PortScenePic_Find(gMainGameMode, 0);
            if (sScenePic) {
                const int ox = (int)(gIoMem[0x10] | (gIoMem[0x11] << 8)) & 0x1FF;
                const int oy = (int)(gIoMem[0x12] | (gIoMem[0x13] << 8)) & 0x1FF;
                sScenePicX = sScenePic->canvasX - ox;
                sScenePicY = sScenePic->canvasY - oy;
                sScenePicOnTop = true;
            }
        }
    }
    /* The scene's picture, painted with this frame's palette (it fades with
     * the game's); released as soon as no scene shows it. */
    sScenePicTex = sScenePic ? PortScenePic_Texture(sScenePic, (const uint16_t*)(PortScenePic_UsesObjPalette(sScenePic) ? gObjPltt : gBgPltt))
                             : NULL;
    for (int i = 0; i < sCutPicCount; ++i) sCutPicTex[i] = PortScenePic_Texture(sCutPics[i], (const uint16_t*)gBgPltt);
    PortScenePic_ReleaseUnused(); /* the scene, or the stage, is over */
    /* The texture holds the game's own picture too (built from the game's
     * memory): the BG draws only the tile lines of the GBA frame, the one
     * part its VRAM is sure to hold while the scene streams the rest. */
    if (sScenePicTex && PortScenePic_HasGameArt(sScenePic)) {
        const int bg = sScenePic->bg;
        const uint16_t cnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
        const int w = (cnt & 0x4000) ? 512 : 256, h = (cnt & 0x8000) ? 512 : 256;
        const int ox = (int)(gIoMem[0x10 + bg * 4] | (gIoMem[0x11 + bg * 4] << 8)) & (w - 1);
        const int oy = (int)(gIoMem[0x12 + bg * 4] | (gIoMem[0x13 + bg * 4] << 8)) & (h - 1);
        SceneSpan* sp = &sSceneSpan[bg];
        sp->loX = (ox >> 3) * 8; sp->hiX = (((ox + 239) >> 3) + 1) * 8;
        sp->loY = (oy >> 3) * 8; sp->hiY = (((oy + 159) >> 3) + 1) * 8;
    }
    /* The visible range in frame coordinates is [-margin + shift, 240 + margin
     * + shift] (likewise vertically). */
    sExtL = sWideMarginX - sWideView.shiftX;
    sExtR = sWideMarginX + sWideView.shiftX;
    sExtT = sWideMarginY - sWideView.shiftY;
    sExtB = sWideMarginY + sWideView.shiftY;

    /* The BG palette the tiles are decoded from (see PalFadeBeginFrame), then
     * its change stamps and hashes. A palette fade goes to the GPU only when
     * every BG layer is drawn through a layer map and the per-tile pass,
     * which are what apply it: not with the layer maps off (block passes),
     * an 8bpp text layer (one palette for the whole layer), the affine BG2
     * or the BG3 haze pass. */
    {
        bool fadeAllowed = !sObjWindowActive && !sHazeActive && !sAffineBg2Active;
        for (int bg = 0; bg < 4 && fadeAllowed; ++bg) {
            if (!(dispcnt & (1u << (8 + bg)))) continue;
            const uint16_t cnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
            if (!sLmReady[bg] || (cnt & 0x80u)) fadeAllowed = false;
        }
        PalFadeBeginFrame(fadeAllowed);
    }
    BgPaletteStampsBeginFrame();
    for (int b = 0; b < 16; ++b) sBgPalBankHash[b] = HashBytes((const uint8_t*)sBgPalEff + b * 32, 32);
    sBgPalFullHash = HashBytes((const uint8_t*)sBgPalEff, 512);

    {
        const uint64_t now = PortGpu_Ticks();
        PortGpu_PerfPhaseAdd(PERF_PHASE_COLLECT_REST, now - tPhase);
        tPhase = now;
    }
    sHazeFromMap = false;
    if (sHazeActive) {
        const uint64_t tHaze = PortGpu_Ticks();
        CollectHazeBg3();
        sPerfCount[PERF_COUNT_HAZE_US] += TicksToUs(PortGpu_Ticks() - tHaze);
    }

#ifdef PORT_DEBUG_TOOLS_ACTIVE
    sDiagAffineDrawn[0] = sDiagAffineDrawn[1] = 0;
    sDiagBlendDrawn[0] = sDiagBlendDrawn[1] = 0;
    sDiagSemiTransColl = sDiagAffineColl = sDiagMosaicColl = 0;
    sDiagSemiTransX = sDiagSemiTransOam = -1;
#endif
    /* Sprites first. The item table and the tile atlas both have a ceiling,
     * and the WIDE view's extra background tiles come close to it; whatever is
     * collected last is what gets dropped, and a missing enemy is far worse
     * than a missing patch of far-off scenery. Draw order comes from the sort
     * keys, not from collection order, so this changes nothing else. */
    {
        const uint64_t now = PortGpu_Ticks();
        PortGpu_PerfPhaseAdd(PERF_PHASE_BG, now - tPhase); /* the haze BG3 */
        tPhase = now;
    }
    sPushFx = 0; /* only BG layers set it */
    if (dispcnt & (1u << 12)) {
        bool hide[128] = { false };
        CollectSceneSprite(obj1D, hide);
        for (int i = 127; i >= 0; --i)
            if (!hide[i]) CollectSprite(i, obj1D);
    } else {
        PortSceneSprite_Release();
    }
    {
        const uint64_t now = PortGpu_Ticks();
        PortGpu_PerfPhaseAdd(PERF_PHASE_SPRITES, now - tPhase);
        tPhase = now;
    }
    sCollectOffX = sCollectOffY = 0.0f;
    for (int bg = 3; bg >= 0; --bg) {
        sCollectOffX = sCollectOffY = 0.0f; /* CollectBgLayer sets its own */
        sPushFx = 0;                         /* likewise */
        if (!(dispcnt & (1u << (8 + bg)))) continue;
        if (sHazeActive && bg == 3) continue; /* drawn via the offscreen strip pass */
        if (sAffineBg2Active && bg == 2) { CollectAffineBg2(); continue; }
        const uint64_t tLayer = PortGpu_Ticks();
        CollectCutscenePictures(bg); /* behind the layer's own tiles */
        CollectBgLayer(bg);
        sPerfCount[PERF_COUNT_BG_LAYERS_US] += TicksToUs(PortGpu_Ticks() - tLayer);
    }
    sCollectOffX = sCollectOffY = 0.0f; /* sprites, next frame, take no layer offset */
    sPushFx = 0;
    {
        const uint64_t now = PortGpu_Ticks();
        PortGpu_PerfPhaseAdd(PERF_PHASE_BG, now - tPhase);
        tPhase = now;
    }
    sOpaqueCount = 0;
    sBlendCount = 0;
    sDrawOrderCount = 0;
    for (int b = 0; b < SORT_KEY_BUCKETS; ++b) {
        for (int32_t i = sBucketHead[b]; i >= 0; i = sBucketNext[i]) {
            /* sDrawOrder keeps every item (opaque and blend) in one true
             * back-to-front sortKey sequence -- see its declaration and the
             * draw loop for why this replaced two fully separate passes.
             * sOpaqueOrder/sBlendOrder are still built for the stats/diag
             * log below (sBlendCount) and are otherwise unused now. */
            sDrawOrder[sDrawOrderCount++] = i;
            if (sDrawItems[i].blendAlpha) {
                sBlendOrder[sBlendCount++] = i;
            } else {
                sOpaqueOrder[sOpaqueCount++] = i;
            }
        }
    }

    {
        int objItems = 0;
        for (int i = 0; i < sDrawItemCount; ++i) {
            if (sDrawItems[i].depthTier == 4 || sDrawItems[i].depthTier == 7 ||
                    sDrawItems[i].depthTier == 8 || sDrawItems[i].depthTier == 10) ++objItems;
        }
        sLastObjItemCount = objItems;
    }

#ifdef PORT_DEBUG_TOOLS_ACTIVE
    {
        static unsigned sDiagCounter;
        if ((sDiagCounter++ % 5u) == 0u) {
            char msg[900];
            int objItems = 0, cacheSlots = sCacheCount;
            float minY = 999.0f, maxY = -999.0f;
            for (int i = 0; i < sDrawItemCount; ++i) {
                if (sDrawItems[i].depthTier == 4 || sDrawItems[i].depthTier == 7 ||
                    sDrawItems[i].depthTier == 8 || sDrawItems[i].depthTier == 10) ++objItems;
                if (sDrawItems[i].y < minY) minY = sDrawItems[i].y;
                if (sDrawItems[i].y > maxY) maxY = sDrawItems[i].y;
            }
            int blendItems = sBlendCount;
            int off = __builtin_snprintf(msg, sizeof(msg),
                                         "GPUDIAG dispcnt=%04x items=%d obj=%d cache=%d yrange=[%.0f,%.0f] "
                                         "bldcnt=%04x eff=%d eva=%d evb=%d blend=%d",
                                         dispcnt, sDrawItemCount, objItems, cacheSlots, (double)minY, (double)maxY,
                                         sIoBldcnt, sBldEffect, sBldEva, sBldEvb, blendItems);
            for (int bg = 0; bg < 4; ++bg) {
                if (!(dispcnt & (1u << (8 + bg)))) continue;
                uint16_t bgcnt = (uint16_t)(gIoMem[0x08 + bg * 2] | (gIoMem[0x09 + bg * 2] << 8));
                int hofsAddr = 0x10 + bg * 4, vofsAddr = 0x12 + bg * 4;
                uint16_t hofs = (uint16_t)(gIoMem[hofsAddr] | (gIoMem[hofsAddr + 1] << 8)) & 0x1FFu;
                uint16_t vofs = (uint16_t)(gIoMem[vofsAddr] | (gIoMem[vofsAddr + 1] << 8)) & 0x1FFu;
                off += __builtin_snprintf(msg + off, sizeof(msg) - (size_t)off, " bg%d[cnt=%04x h=%u v=%u]", bg,
                                          bgcnt, hofs, vofs);
                if (off >= (int)sizeof(msg)) break;
            }
            {
                extern uint8_t gCurrentArea; extern uint8_t gCurrentRoom;
                off += __builtin_snprintf(msg + off, sizeof(msg) - (size_t)off,
                                          " room=%u,%u haze=%d semiT=%d aff=%d mos=%d stX=%d stOam=%d",
                                          gCurrentArea, gCurrentRoom, sHazeActive,
                                          sDiagSemiTransColl, sDiagAffineColl, sDiagMosaicColl,
                                          sDiagSemiTransX, sDiagSemiTransOam);
            }
            for (int bg = 0; bg < 4 && off < (int)sizeof(msg); ++bg)
                off += __builtin_snprintf(msg + off, sizeof(msg) - (size_t)off, " LM%d[ops=%d]", bg,
                                          sLmOpCount[bg]);
            Port_DebugLog(msg);
        }
    }
#endif

    /* Split out from the rest of collectMs (see PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC's
     * comment) so a hardware session can tell apart tile collection/hash/
     * decode/sort cost from the atlas cache-flush below. Placed AFTER the
     * GPUDIAG block above, not before it: an earlier version of this
     * timestamp sat before that block, silently folding its
     * Port_DebugLog() call (real file I/O to the SD card, on 1-in-5
     * frames) into "upload" -- which stayed ~18-26ms across two different
     * flush-primitive fixes (section 15) simply because neither fix
     * touched the actual cost being measured. Moved here so "upload"
     * finally isolates just the flush call itself. */
    uint64_t tBeforeUpload = PortGpu_Ticks();
    sLastTileCollectMs = (float)((double)(tBeforeUpload - tStart) / PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC);


    uint64_t tAfterCollect = PortGpu_Ticks();
    PortGpu_PerfPhaseAdd(PERF_PHASE_COLLECT_REST, tAfterCollect - tPhase);
    for (int c = 0; c < PERF_COUNT_COUNT; ++c) {
        PortGpu_PerfCountAdd((PerfCounter)c, sPerfCount[c]);
        sPerfCount[c] = 0;
    }
    sLastCollectMs = (float)((double)(tAfterCollect - tStart) / PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC);
    sLastAtlasUploadMs = (float)((double)(tAfterCollect - tBeforeUpload) / PORT_GPU_RENDERER_CPU_TICKS_PER_MSEC);
    sFrameCollected = true;
}

void Port_GpuRenderer_RenderFrame(void) {
    Port_GpuRenderer_CollectFrame();
    Port_GpuRenderer_DrawFrame();
}

/* Snapshot of the most recently rendered frame's item counts, for the
 * bottom-screen debug overlay in platform_gpu_3ds.c (PlatformGpu3DS_EndBottom)
 * -- lets a dev tell at a glance whether the GPU path is drawing a
 * reasonable scene or something degenerate (e.g. way too many items, which
 * was the tell for the citro2d buffer-exhaustion bug in section 2.5 of
 * docs/3ds-port-gpu-renderer-status-2026-08-20.md). Values hold their last
 * value between RenderFrame calls, which is fine since the overlay is only
 * read once per presented frame anyway. */
/* The WIDE view this frame was drawn with, for the scene recorder: slide
 * x/y, room masks left/right/top/bottom (GBA frame px), and flags (bit 0
 * widened, 1 leaving a room, 2 following the door tunnel). */
void Port_GpuRenderer_GetWideRecord(int16_t out[7]) {
    out[0] = (int16_t)sWideView.shiftX;
    out[1] = (int16_t)sWideView.shiftY;
    out[2] = (int16_t)sWideView.maskL;
    out[3] = (int16_t)sWideView.maskR;
    out[4] = (int16_t)sWideView.maskT;
    out[5] = (int16_t)sWideView.maskB;
    out[6] = (int16_t)((sWideOn ? 1 : 0) | (sLeaving ? 2 : 0) | (sTunnelStarted ? 4 : 0));
}

void Port_GpuRenderer_GetLastFrameStats(int* outItems, int* outObjItems, int* outCacheSlots) {
    if (outItems) *outItems = sDrawItemCount;
    if (outObjItems) *outObjItems = sLastObjItemCount;
    if (outCacheSlots) *outCacheSlots = sCacheCount;
}

/* Why the scene cost what it cost, for the perf/scene recorders -- see the
 * sLastDrawCalls declaration. windowActive doubles the pass over the whole
 * draw order (the scissor in/out split), so a frame with it set submits
 * roughly twice the quads for the same scene; hazeActive adds an offscreen
 * render-to-texture pass of hazeTiles tiles plus a 160-strip blit per eye. */
void Port_GpuRenderer_GetLastFrameDrawStats(PortGpuRendererDrawStats* out) {
    if (!out) return;
    out->drawCount = sLastDrawCalls;
    out->blendTransitions = sLastBlendTransitions;
    out->drawnPixels = sLastDrawnPixels;
    out->layerComposes = sLastLayerComposes;
    out->layerCacheOn = sLmReady[0] && sLmReady[1] && sLmReady[2] && sLmReady[3];
    out->hazeTiles = sHazeActive ? (uint32_t)sHazeTileCount : 0u;
    /* Collected items are per-eye: both eyes draw the same item list, so
     * drawCount is roughly eyesRendered * (bgItems + objItems) minus
     * whatever the window/HUD filters drop. */
    out->objItems = (uint32_t)sLastObjItemCount;
    out->bgItems = (sDrawItemCount > sLastObjItemCount)
                     ? (uint32_t)(sDrawItemCount - sLastObjItemCount) : 0u;
    out->cpuTileX100 = (sLastTileCollectMs > 0.0f) ? (uint32_t)(sLastTileCollectMs * 100.0f) : 0u;
    out->cpuUploadX100 = (sLastAtlasUploadMs > 0.0f) ? (uint32_t)(sLastAtlasUploadMs * 100.0f) : 0u;
    out->cpuDrawX100 = (sLastDrawMs > 0.0f) ? (uint32_t)(sLastDrawMs * 100.0f) : 0u;
    out->eyesRendered = sLastEyesRendered;
    out->scissorPasses = sWindowActive ? 2u : 1u;
    out->windowActive = sWindowActive;
    out->hazeActive = sHazeActive;
    out->hazeMode = sHazeRippleReady ? 3 : 0; /* RT, or the FULL fallback */
}