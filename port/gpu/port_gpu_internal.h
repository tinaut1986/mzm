#ifndef PORT_GPU_INTERNAL_H
#define PORT_GPU_INTERNAL_H

/*
 * The GPU renderer's two halves (docs/gpu-renderer-common.md): the common
 * one, port_gpu_collect.c, works out every frame what is drawn; a backend
 * (platform/3ds/source/port_gpu_renderer.c on the 3DS) draws it. This header
 * is the contract between them: the shared types, the state the collect half
 * leaves for the draw half, and what the draw half tells the collect half.
 * Not for anything outside the renderer.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port_gpu_types.h"
#include "port_stereo_depth.h"
#include "port_scene_pictures.h"

/* The consoles whose WIDE view reaches far past the 3DS's 400x240 GBA pixels: the PS Vita
 * (PIXEL PERFECT 1:1, 960x544), the Wii U (PIXEL PERFECT X2, 640x360) and the PC (up to 960x544,
 * platform/pc/source/screens_pc.h). The atlas, the layer maps, the haze target and the item list
 * are sized for them. */
#if defined(__vita__) || defined(__WIIU__) || defined(PORT_PC_GL)
#define PORT_GPU_LARGE_VIEW 1
#endif
/* The PC goes further: PIXEL PERFECT X1 on a Steam Deck shows its whole 1280x800 in GBA pixels
 * (PORT_PC_WIDE_MAX_X / Y, screens_pc.h). The layer maps, the haze target, the coverage grid and
 * the item list grow with it. */
#if defined(PORT_PC_GL)
#define PORT_GPU_HUGE_VIEW 1
#endif

/* Emulated GBA memory (port/port_gba_mem.c). */
extern uint8_t gIoMem[];
extern uint8_t gVram[];
extern uint8_t gBgPltt[];
extern uint8_t gObjPltt[];
extern uint8_t gOamMem[];

/* Tile atlas: every unique (source tile bytes + palette bank + hflip/vflip)
 * combination actually visible this frame gets decoded into one 8x8 slot,
 * shared by BG and OBJ (they live in disjoint gVram ranges in mode 0, so a
 * byte-offset-based key can't collide between them, but isObj is still part
 * of the key for clarity/robustness rather than relying on that). 4096
 * slots of 8x8 -- comfortably above a worst-case frame (4 BGs at
 * ~33x21 visible tiles each, worst case ~2772 tiles, realistically far
 * fewer unique combos due to tile reuse). */
/* The atlas: 1024x256, 128 x 32 slots of 8x8 = 4096 tile slots (see
 * DecodeTileIntoSlot: a slot is 64 contiguous texels, slots run row-major
 * with ATLAS_TILES_PER_ROW per row). RGBA5551, 512KB of linear memory. It
 * used to be 1024 tall, the rest holding 16x16 and 32x32 block regions for
 * the block passes that drew BG layers before the layer maps replaced them.
 *
 * One texture, deliberately: citro2d rebinds (and therefore breaks the
 * batch) whenever the texture pointer changes between draws, and the draw
 * order interleaves layers by priority. */
enum {
    ATLAS_W = 1024,
#ifdef PORT_GPU_LARGE_VIEW
    /* The Vita's PIXEL PERFECT 1:1 WIDE view is 960x544 GBA px, ~9x the GBA frame: a room
     * change there meets thousands of new tiles in one frame, and the 3DS's 4096 slots
     * (emptied once half full) would leave little headroom. */
    ATLAS_H = 1024,
#else
    ATLAS_H = 256,
#endif
    ATLAS_TILES_PER_ROW = ATLAS_W / 8,
    ATLAS_SLOT_ROWS = ATLAS_H / 8,
    ATLAS_MAX_SLOTS = ATLAS_TILES_PER_ROW * ATLAS_SLOT_ROWS,
    /* Sized for the WIDE view, which collects every layer over a 400x240
     * area instead of 240x160 (the Vita's 1:1, 960x544). */
#if defined(PORT_GPU_HUGE_VIEW)
    MAX_DRAW_ITEMS = 49152,
#elif defined(PORT_GPU_LARGE_VIEW)
    MAX_DRAW_ITEMS = 24576,
#else
    MAX_DRAW_ITEMS = 6144,
#endif
};


typedef struct TileCacheKey {
    uint32_t byteOffset; /* offset of the tile's first byte within gVram */
    uint8_t bpp8;
    uint8_t palBank; /* 0 for 8bpp (single 256-color palette, no banking) */
    uint8_t hflip;
    uint8_t vflip;
    uint8_t isObj;
    uint8_t brightAdjust; /* BrightAdjust -- deliberately NOT keyed on evy
                           * (see sCacheEvy below): an earlier attempt at
                           * putting evy in this key fixed a stale-brightness
                           * bug but caused a WORSE regression on real
                           * hardware -- during a fade (evy ramping every
                           * frame) it minted a brand-new atlas slot per
                           * distinct evy value for every affected tile,
                           * exhausting the whole 4096-slot atlas (confirmed
                           * via GPUDIAG showing cache=4096 exactly, twice, in
                           * one hardware session) within a single fade,
                           * after which every further tile that frame
                           * aliased to slot 0's stale content -- the actual
                           * cause of "scenery/menus missing" reported after
                           * that fix. evy is tracked per-slot instead (see
                           * sCacheEvy) and treated as a staleness condition
                           * that redecodes IN PLACE (same slot), not a key
                           * that mints a new one. */
} TileCacheKey;

/* Per-layer visibility relative to the single active GBA window (WIN0 xor
 * WIN1 -- see sWindowActive/sLayerWinVis in Port_GpuRenderer_RenderFrame).
 * WIN_VIS_NEVER means the whole layer is disabled while the window is
 * active (neither WININ's inside bit nor WINOUT's outside bit set for it) --
 * items are never pushed for such a layer at all (see ComputeLayerWinVis),
 * so it never appears on a DrawItem. */
typedef enum { WIN_VIS_ALWAYS, WIN_VIS_INSIDE_ONLY, WIN_VIS_OUTSIDE_ONLY, WIN_VIS_NEVER } WindowVis;

typedef struct DrawItem {
    PortGpuImage img;
    /* Non-affine item: x,y is the top-left corner in GBA screen space, w/h
     * are always 8 (one atlas tile). Affine OBJ item (affine=true): x,y is
     * instead this subtile's already-transformed CENTER in GBA screen space
     * (see CollectSprite's affine path), w/h are the subtile's rotation-
     * decomposed scaled size, and angle is the sprite's decomposed rotation
     * -- see the big comment on affine OBJ handling in CollectSprite for why
     * per-subtile rotation about the sprite's own pivot reproduces the whole
     * sprite's rotation exactly for the common rotate+uniform-scale case. */
    float x, y, w, h;
    float angle;
    int sortKey;   /* ascending draw order: lower = drawn first (further back) */
    int8_t depthTier; /* stereo parallax tier, see kTierEyeOffsetScale */
    bool blendAlpha; /* BLDCNT effect 1 (alpha blend) active for this item's
                      * layer -- drawn in a second pass with GPU blending
                      * against whatever's already in the framebuffer,
                      * approximating GBA's 1st-target/2nd-target blend
                      * (see Port_GpuRenderer_RenderFrame). */
    bool affine;
    /* Affine subtiles only: which of this subtile's four edges face another
     * subtile of the SAME sprite (bit0 left, bit1 right, bit2 top, bit3
     * bottom, in the sprite's texture-grid orientation). BuildDrawParams
     * grows the quad outward only on those edges, to overlap the neighbour
     * and hide the per-subtile rounding gap, while leaving the sprite's
     * OUTER silhouette edges exactly where they were. */
    uint8_t affBleedEdges;
    WindowVis winVis;
    bool isHud;
    /* Stays put on the screen instead of moving with the world -- the HUD and
     * the overlay text. Only matters when the WIDE view slides the world
     * (see ComputeWideView). */
    bool screenFixed;
    /* The quad samples a render target (a layer map) rather than the atlas.
     * Both are pass-through texenvs now; the draw loop still switches on it,
     * which costs a batch break per switch -- a handful per eye. */
    bool plainEnv;
    /* ITEM_FX_* applied at draw time (ConfigureFxTextureEnv): BG tiles are
     * decoded without the frame's brightness fade or palette fade. */
    uint8_t gpuFx;
} DrawItem;
/* One atlas texel: GPU_RGBA5551 (see Bgr555ToRgba5551). */
typedef uint16_t AtlasTexel;

/* --- issue #29: per-scanline BG3 ripple (water / lava / acid / heat haze) ---
 *
 * The GBA rewrites REG_BG3HOFS every scanline via an HBlank DMA; this port
 * has neither HBlank DMA nor per-line IO, so BG3 renders flat. Option C:
 * render BG3 once into an offscreen texture at the frame-level scroll, then
 * blit it to the screen as 160 one-scanline horizontal strips, each shifted
 * by rowDelta[y] from port_haze. BG3 is the backmost layer
 * in every affected room, so the strip blit is laid down first (opaque) and
 * the normal BG0-2 / OBJ pass composites on top -- including BG0's alpha
 * blend, which reads BG3 back from the framebuffer.
 *
 * Only the single-layer BG3 case exists in the shipped game (every
 * EFFECT_WATER / LAVA / WEAK_ACID / STRONG_ACID / LAVA_HEAT_HAZE room);
 * PortHaze_Bg3RowScroll() returns false for anything else and BG3 then
 * renders normally (flat) as before. */
/* 512 wide so the WIDE view fits: 400 px plus HAZE_MARGIN on each side.
 * 256 rows hold its 240. A plain frame just uses the top-left 256x160.
 * The Vita's WIDE PIXEL PERFECT 1:1 is 960x544: 1024 by 576. HAZE_RT_H also
 * sizes sHazeRowDelta, one entry per row of the view; at 256 the Vita's 544
 * rows ran past it into the atlas's staging index, and the tiles decoded
 * after a haze room (the attract demos, the title after them) never reached
 * the atlas. */
enum {
#if defined(PORT_GPU_HUGE_VIEW)
    HAZE_RT_W = 2048, HAZE_RT_H = 1024,
#elif defined(PORT_GPU_LARGE_VIEW)
    HAZE_RT_W = 1024, HAZE_RT_H = 576,
#else
    HAZE_RT_W = 512, HAZE_RT_H = 256,
#endif
    HAZE_MARGIN = 8,
    /* WIDE Pixel Perfect reaches 54 tile columns by 32 rows (see
     * CollectHazeBg3), the Vita's 1:1 124 by 71; the plain frame needs 34 by 21. */
#if defined(PORT_GPU_HUGE_VIEW)
    HAZE_MAX_TILES = 172 * 104,
#elif defined(PORT_GPU_LARGE_VIEW)
    HAZE_MAX_TILES = 124 * 71,
#else
    HAZE_MAX_TILES = 56 * 33,
#endif
};

/* --- Affine BG2 (GBA mode 1) -- see Port_GpuRenderer_SetAffineBg ---------
 * The Tourian-escape "Samus surrounded" sub-scene is the one frame class MZM
 * puts in mode 1 (DISPCNT 0x1501: BG0 text + BG2 affine + OBJ). Measured
 * (docs/3ds-gpu-affine-bg-and-obj-seams-feasibility-2026-09-09.md): a 256x256
 * BG2, overflow-transparent, PURE SCALE (PB=PC=0), zoom only, no rotation,
 * matrix written once per VBlank. So: CPU-decode the 256x256 8bpp affine
 * tilemap into one texture (same Bgr555ToRgba5551 + swizzle path the atlas
 * uses), draw it as ONE scaled quad at BG2's priority, with the usual
 * per-tier stereo eye offset. DetectAffineBg2() gates on exactly that
 * config; anything else in mode 1+ still falls back to the CPU renderer. */
#define AFF_BG2_DIM 256
typedef struct { PortGpuImage img; float x, y; } HazeTile;

/* ---- Layer maps: each BG layer kept in a wrapping render target ----------
 *
 * On an Old 3DS the collection was bound by walking thousands of tiles every
 * frame through cold memory (no L2): ~20 us per 32x32 group, 7-9 ms a frame
 * in WIDE, however cheap each step was made. The layer map stops redoing
 * that work. Each text BG layer lives in a 512x256 render target that works
 * the way the GBA's own tilemap does: it wraps (GPU_REPEAT), layer pixel
 * (x, y) sits at texel (x mod 512, y mod 256), and every 8x8 cell remembers
 * which tilemap entry it holds, the frame it was drawn in and the layer
 * state it was drawn under. Each frame only the cells whose entry, tile
 * pixels (the VRAM change stamps) or palette bank changed are redrawn -- the
 * column scrolling in, an animated tile, a broken block -- and the layer is
 * drawn on screen as one quad.
 *
 * 512x256 holds the widest view there is (WIDE Pixel Perfect: 400 px + a
 * tile each side for the stereo shift, by 240 + a tile), so a cell is never
 * needed twice at once. RGBA5551 like the atlas: lossless for GBA colours,
 * and half the VRAM. Tiles that carry a per-tile correction (layer fix,
 * visible tank, door depth) are left transparent here and drawn as their own
 * items, as before. */
/* The PS Vita's WIDE PIXEL PERFECT 1:1 shows the whole 960x544 screen in GBA pixels
 * (port_wide_view.c): its layers need 1024x1024. */
enum {
#if defined(PORT_GPU_HUGE_VIEW)
    LM_W = 2048, LM_H = 1024,
#elif defined(PORT_GPU_LARGE_VIEW)
    LM_W = 1024, LM_H = 1024,
#else
    LM_W = 512, LM_H = 256,
#endif
    LM_COLS = LM_W / 8, LM_ROWS = LM_H / 8,
    LM_MAX_OPS = LM_COLS * LM_ROWS,
    LM_TRANSPARENT_SLOT = ATLAS_MAX_SLOTS - 1, /* never allocated: stays all zero */
    LM_CELL_CORRECTED = 1,                      /* cell kept transparent on purpose */
};

/* Atlas subtexture UVs.
 *
 * The span is exactly n texels for an n-texel slot, SHIFTED by an eighth of
 * a texel. Both halves of that matter, and both were learned the hard way on
 * hardware (2026-09-05):
 *
 *   - The span must be n, not the n-1 a half-texel inset on each edge gives.
 *     An n-1 span is exact at 1:1 and wrong at every other scale, by an
 *     amount that depends on the span -- so one 16x16 block quad and the four
 *     8x8 tile quads it replaces chose DIFFERENT texels once the display was
 *     scaled, and the GPU tile renderer disagreed with the CPU scanline
 *     renderer for the same reason (the CPU path draws the whole 240-wide
 *     frame as one quad, so its sequence was the ideal one).
 *
 *   - The span must not be pinned at the texel edges either. At 3:2 that puts
 *     every third sample EXACTLY on a texel boundary, where which side it
 *     lands is up to the hardware's rounding; a real PICA200 lands low often
 *     enough to pull in the neighbouring atlas slot, seen as dirt crawling
 *     along tile edges. The shift breaks those ties the same way every time.
 *
 * Any shift between about 1/64 and 5/16 of a texel works; an eighth is the
 * middle of that range, and leaves the outermost samples ~0.46 texels inside
 * the slot at the widest quads in use. PlatformGpu3DS's presentation quad
 * uses the same shift on purpose -- that is what makes the two renderers
 * agree pixel for pixel at 3:2, which is what lets one be the other's
 * oracle. */
#define ATLAS_UV_TIE_SHIFT 0.125f

static inline AtlasTexel Bgr555ToRgba5551(uint16_t color, bool transparent) {
    if (transparent) return 0u;
    const unsigned r = color & 0x1Fu;
    const unsigned g = (color >> 5) & 0x1Fu;
    const unsigned b = (color >> 10) & 0x1Fu;
    /* GPU_RGBA5551: RRRRRGGGGGBBBBBA, most significant bit first. */
    return (AtlasTexel)((r << 11) | (g << 6) | (b << 1) | 1u);
}

static inline bool BldIsFirstTarget(uint16_t bldcnt, int layerId) { return ((bldcnt >> layerId) & 1u) != 0u; }

/* ---- Fades applied on the GPU --------------------------------------------
 * Two kinds of whole-screen fade step every frame, and baked into the tiles
 * each step made every cell of every layer map stale -- a full redraw of
 * every map, every frame of the fade (15-18 ms of BG work on an Old 3DS):
 *
 *  - BLDY brighten / darken (BLDCNT effect 2/3) on a first-target layer.
 *  - The game's palette fades (door transitions, flashes, fades to/from
 *    black): src/color_effects.c ApplySpecialBackgroundFadingColor writes
 *    T(source) into the palette every frame, where source is the game's own
 *    unfaded copy (COLOR_DATA_BG_EWRAM2) and T scales each 5-bit channel
 *    toward black or white by a step k/32.
 *
 * Both are per-channel affine maps, out = in * A + B, so BG tiles are
 * decoded without them and the map is applied by the texenv when the tiles
 * (or a layer map) are drawn. For palette fades that means decoding from
 * the source copy instead of the palette: it does not change while the
 * fade runs, so nothing goes stale. The fade is only taken when the
 * palette is EXACTLY T(source) under the game's integer arithmetic, bank by
 * bank (PalFadeBeginFrame); a bank that is not (the door transition leaves
 * the hatch bank lit) keeps its own colours and its tiles are drawn per
 * tile, outside the layer maps. The GPU result is within one 5-bit level of
 * the GBA's. */
enum { ITEM_FX_BRIGHT = 1, ITEM_FX_PALFADE = 2 };

/* WIDE view geometry for the frame -- see ComputeWideView. */
typedef struct WideView {
    int originX, originY;   /* room px at the GBA frame's top-left */
    int shiftX, shiftY;
    int loX, hiX, loY, hiY; /* room extent, room px */
    /* The room extent in GBA frame px (extent minus origin): what
     * DrawWideRoomMasks blacks out beyond. */
    int maskL, maskR, maskT, maskB;
} WideView;

/* ---- Textures the backend owns, named for the collect half ---------------
 * Set by the backend's Port_GpuRenderer_Init. */
extern const PortGpuTex* gPortGpuAtlasTex;
extern const PortGpuTex* gPortGpuLayerTex[4];
extern const PortGpuTex* gPortGpuAffineBg2Tex;

/* ---- Common half --------------------------------------------------------- */
/* Empties the tile cache and builds the atlas slot table; the backend's
 * Port_GpuRenderer_Init calls it once its textures exist. */
void PortGpuCollect_Init(void);

/* ---- Shared state ---------------------------------------------------------
 * (generated list follows) */
extern bool sGpuRendererActive; /* port_gpu_collect.c */
extern bool sInitialized; /* port_gpu_collect.c */
extern TileCacheKey sCacheKeys[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern int sCacheCount; /* port_gpu_collect.c */
extern DrawItem sDrawItems[MAX_DRAW_ITEMS]; /* port_gpu_collect.c */
extern bool sAnyDirtySlot; /* port_gpu_collect.c */
extern bool sAffineBg2ComposePending; /* port_gpu_collect.c */
extern uint32_t sAffineBg2CharBase, sAffineBg2ScreenBase; /* port_gpu_collect.c */
extern bool sHazeActive; /* port_gpu_collect.c */
extern int16_t sHazeRowDelta[HAZE_RT_H]; /* port_gpu_collect.c */
extern int sHazeRows; /* port_gpu_collect.c */
extern int sHazeMarginX, sHazeMarginY; /* port_gpu_collect.c */
extern bool sHazeFromMap; /* port_gpu_collect.c */
extern int sHazeMapScrollX, sHazeMapScrollY, sHazeMapEL, sHazeMapET; /* port_gpu_collect.c */
extern uint16_t sLmOps[4][LM_MAX_OPS]; /* port_gpu_collect.c */
extern int16_t sLmOpSlot[4][LM_MAX_OPS]; /* port_gpu_collect.c */
extern int sLmOpCount[4]; /* port_gpu_collect.c */
extern int sDiagAffineDrawn[2], sDiagBlendDrawn[2]; /* port_gpu_collect.c */
extern unsigned sLastLayerComposes; /* port_gpu_collect.c */
extern uint32_t sLastDrawnPixels; /* port_gpu_collect.c */
extern HazeTile sHazeTiles[HAZE_MAX_TILES]; /* port_gpu_collect.c */
extern int sHazeTileCount; /* port_gpu_collect.c */
extern uint32_t sCachePalHash[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern uint8_t sCacheEvy[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern AtlasTexel sStageTexels[ATLAS_MAX_SLOTS][64]; /* port_gpu_collect.c */
extern int16_t sStageSlot[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern int16_t sStageIndex[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern int sStageCount; /* port_gpu_collect.c */
extern int32_t sDrawOrder[MAX_DRAW_ITEMS]; /* port_gpu_collect.c */
extern int sDrawOrderCount; /* port_gpu_collect.c */
extern PortStereoDepthState sDepthState; /* port_gpu_collect.c */
extern PortGpuSubtex sSlotSubtexTable[ATLAS_MAX_SLOTS]; /* port_gpu_collect.c */
extern uint8_t sBldEffect; /* port_gpu_collect.c */
extern uint16_t sIoBldcnt; /* port_gpu_collect.c */
extern int sBldEva, sBldEvb, sBldEvy; /* port_gpu_collect.c */
extern float sPalFadeA, sPalFadeB; /* port_gpu_collect.c */
extern bool sWindowActive; /* port_gpu_collect.c */
extern int sWinLeft, sWinTop, sWinRight, sWinBottom; /* port_gpu_collect.c */
extern bool sForceWinScissor; /* port_gpu_collect.c */
extern bool sPbFlashActive; /* port_gpu_collect.c */
extern float sPbFlashCxGba, sPbFlashCyGba, sPbFlashRxGba, sPbFlashRyGba; /* port_gpu_collect.c */
extern int sPbFlashEvy; /* port_gpu_collect.c */
extern bool sWideOn; /* port_gpu_collect.c */
extern const PortScenePictureDef* sScenePic; /* port_gpu_collect.c */
extern const PortGpuTex* sScenePicTex; /* port_gpu_collect.c */
extern int sScenePicX, sScenePicY; /* port_gpu_collect.c */
extern bool sScenePicOnTop; /* port_gpu_collect.c */
extern WideView sWideView; /* port_gpu_collect.c */
extern float sLastCollectMs, sLastDrawMs; /* port_gpu_collect.c */
extern float sLastTileCollectMs, sLastAtlasUploadMs; /* port_gpu_collect.c */
extern uint32_t sLastDrawCalls; /* port_gpu_collect.c */
extern uint32_t sLastBlendTransitions; /* port_gpu_collect.c */
extern uint8_t sLastEyesRendered; /* port_gpu_collect.c */
extern bool sFrameCollected; /* port_gpu_collect.c */
extern bool sHazeRtReady; /* the backend (platform/3ds/source/port_gpu_renderer.c) */
extern bool sAffineBg2TexReady; /* the backend (platform/3ds/source/port_gpu_renderer.c) */
extern bool sHazeRippleReady; /* the backend (platform/3ds/source/port_gpu_renderer.c) */
extern bool sLmReady[4]; /* the backend (platform/3ds/source/port_gpu_renderer.c) */
extern uint64_t sDirtyRowMask[(ATLAS_SLOT_ROWS + 63) / 64]; /* port_gpu_collect.c */

#endif /* PORT_GPU_INTERNAL_H */
