/* The GPU renderer's backend on the Wii U (docs/gpu-renderer-common.md, step 7): draws what
 * the common half (port/gpu/port_gpu_collect.c) collected, with GX2 through wiiu_gx2.c. A port
 * of the Vita's backend (port_gpu_vita.c), which is a port of the 3DS's DrawFrame
 * (platform/3ds/source/port_gpu_renderer.c): see those for every "why". One eye, no stereo.
 *
 *  - The atlas, the affine BG2 and the paint textures are R5G5B5A1 rows the CPU writes, turned
 *    from the common half's texel to the GPU's as they are written (Gx2Texel), the layer maps
 *    and the haze target RGBA8 render targets.
 *  - The frame is composed at the GBA's own size in the canvas, an SDL texture of the TV's
 *    window (screens_pc.c), and SDL scales the GBA frame and its WIDE margins onto the TV, as
 *    the software frame is: drawing each tile scaled rounds tile edges on their own.
 *  - The fades (texel * A + B) and the GBA's blend (src * EVA + dst * EVB) go through the blend
 *    unit's constant colour, B in a second pass (wiiu_gx2.h).
 *  - The CPU writes the atlas only once the GPU has finished every frame it was handed
 *    (WiiuGx2_WaitIdle), as the Vita and the 3DS do. */
#ifdef __WIIU__

#include "port_gpu_internal.h"
#include "port_gpu_platform.h"
#include "port_gpu_renderer.h"
#include "port_gpu_vram.h"
#include "port_gpu_wiiu.h"
#include "port_affine_subtile.h"
#include "port_wide_view.h"
#include "port_trace_pc.h"
#include "screens_pc.h"
#include "wiiu_gx2.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/time.h>

struct PortGpuTex {
    WiiuGx2Tex t;
    uint16_t* paint; /* paint textures: the texels the common half paints, PICA order */
};

bool sHazeRtReady;
bool sAffineBg2TexReady;
bool sHazeRippleReady;
bool sLmReady[4];

static PortGpuTex sAtlas;
static PortGpuTex sAffineBg2;
static PortGpuTex sLm[4];
static PortGpuTex sHaze;
static PortGpuTex sCanvas;
static unsigned sCanvasGeneration;
static bool sCanvasReady;
static bool sDepthTint;
static bool sFrameDrawn; /* this frame's canvas holds a GPU frame (PortGpuWiiu_Present) */

/* A texel of the common half (RGBA5551, red in the top bits) as the GPU reads it: GX2 leaves
 * 16-bit textures without an endian swap, so the GPU takes the halfword little-endian, and its
 * R5_G5_B5_A1 has red in the low bits and alpha in the top one. */
static inline uint16_t Gx2Texel(AtlasTexel c) {
    const unsigned v = (c >> 11) | (((c >> 6) & 0x1Fu) << 5) | (((c >> 1) & 0x1Fu) << 10) | ((c & 1u) << 15);
    return (uint16_t)((v >> 8) | (v << 8));
}

/* PICA order inside an 8x8 block (Morton), as the 3DS backend's kSwizzleLUT. */
static const uint8_t kSwizzle[64] = {
    0,  1,  4,  5,  16, 17, 20, 21, 2,  3,  6,  7,  18, 19, 22, 23, 8,  9,  12, 13, 24, 25,
    28, 29, 10, 11, 14, 15, 26, 27, 30, 31, 32, 33, 36, 37, 48, 49, 52, 53, 34, 35, 38, 39,
    50, 51, 54, 55, 40, 41, 44, 45, 56, 57, 60, 61, 42, 43, 46, 47, 58, 59, 62, 63,
};
static uint8_t sUnswizzleX[64], sUnswizzleY[64];

/* The frame is composed at the GBA's own size into the canvas, the GBA frame at (CANVAS_FX,
 * CANVAS_FY). 1024x576 holds the widest view (WIDE PIXEL PERFECT X2: 640x360 GBA px). */
enum { CANVAS_W = 1024, CANVAS_H = 576, CANVAS_FX = 392, CANVAS_FY = 208 };
enum { TV_W = 1280, TV_H = 720 };
static const float kBlack[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

bool Port_GpuRenderer_Init(void) {
    if (sInitialized) return true;
    if (!WiiuGx2_Ready()) return false;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            sUnswizzleX[kSwizzle[y * 8 + x]] = (uint8_t)x;
            sUnswizzleY[kSwizzle[y * 8 + x]] = (uint8_t)y;
        }
    if (!WiiuGx2_TexCreate(&sAtlas.t, ATLAS_W, ATLAS_H, false, false)) return false;
    sAffineBg2TexReady = WiiuGx2_TexCreate(&sAffineBg2.t, AFF_BG2_DIM, AFF_BG2_DIM, false, false);
    for (int i = 0; i < 4; ++i) sLmReady[i] = WiiuGx2_TexCreate(&sLm[i].t, LM_W, LM_H, true, true);
    sHazeRtReady = WiiuGx2_TexCreate(&sHaze.t, HAZE_RT_W, HAZE_RT_H, true, false);
    /* The ripple reads BG3 straight from its layer map when it has one (sHazeFromMap). */
    sHazeRippleReady = true;

    gPortGpuAtlasTex = &sAtlas;
    gPortGpuAffineBg2Tex = &sAffineBg2;
    for (int i = 0; i < 4; ++i) gPortGpuLayerTex[i] = &sLm[i];
    PortGpuCollect_Init();
    fprintf(stderr, "[GPU] renderer up: haze=%d layermaps=%d%d%d%d affine=%d\n", (int)sHazeRtReady, (int)sLmReady[0],
            (int)sLmReady[1], (int)sLmReady[2], (int)sLmReady[3], (int)sAffineBg2TexReady);
    sInitialized = true;
    return true;
}

bool PortGpuWiiu_Start(void) {
    if (!WiiuGx2_Init()) return false;
    if (!Port_GpuRenderer_Init()) return false;
    Port_GpuRenderer_SetActive(true);
    return true;
}

void Port_GpuRenderer_Shutdown(void) {
    if (!sInitialized) return;
    WiiuGx2_WaitIdle();
    sInitialized = false;
    sGpuRendererActive = false;
}

void Port_GpuRenderer_SetDepthTint(bool on) { sDepthTint = on; }
bool Port_GpuRenderer_DepthTintEnabled(void) { return sDepthTint; }

/* ---- port_gpu_platform.h ---- */

uint64_t PortGpu_Ticks(void) { return (uint64_t)OSGetSystemTime(); }
uint32_t PortGpu_TicksToUs(uint64_t ticks) { return (uint32_t)OSTicksToMicroseconds(ticks); }
double PortGpu_TicksPerMs(void) { return (double)OSTimerClockSpeed / 1000.0; }
void PortGpu_PerfPhaseAdd(PerfPhase phase, uint64_t ticks) { (void)phase; (void)ticks; }
void PortGpu_PerfCountAdd(PerfCounter counter, unsigned count) { (void)counter; (void)count; }

const PortGpuTex* PortGpu_PaintTexCreate(int width, int height, uint16_t** outTexels) {
    *outTexels = NULL;
    PortGpuTex* t = (PortGpuTex*)calloc(1, sizeof(PortGpuTex));
    if (!t) return NULL;
    if (!WiiuGx2_TexCreate(&t->t, width, height, false, false)) {
        free(t);
        return NULL;
    }
    t->paint = (uint16_t*)calloc((size_t)width * height, sizeof(uint16_t));
    if (!t->paint) {
        WiiuGx2_TexDestroy(&t->t);
        free(t);
        return NULL;
    }
    *outTexels = t->paint;
    return t;
}

void PortGpu_PaintTexUpdate(const PortGpuTex* tex, uint32_t firstTexel, uint32_t lastTexel) {
    if (!tex || !tex->paint) return;
    WiiuGx2_WaitIdle(); /* a frame in flight may still sample it */
    uint16_t* dst = (uint16_t*)WiiuGx2_TexPixels(&tex->t);
    const uint32_t pitch = (uint32_t)tex->t.pitch;
    const uint32_t blocksPerRow = (uint32_t)tex->t.width / 8u;
    const uint32_t count = (uint32_t)tex->t.width * (uint32_t)tex->t.height;
    if (lastTexel >= count) lastTexel = count - 1;
    if (firstTexel > lastTexel) return;
    uint32_t minY = 0xFFFFFFFFu, maxY = 0;
    for (uint32_t i = firstTexel; i <= lastTexel; ++i) {
        const uint32_t block = i >> 6, m = i & 63u;
        const uint32_t x = (block % blocksPerRow) * 8u + sUnswizzleX[m];
        const uint32_t y = (block / blocksPerRow) * 8u + sUnswizzleY[m];
        dst[y * pitch + x] = Gx2Texel(tex->paint[i]);
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }
    WiiuGx2_TexCpuWritten(&tex->t, (size_t)minY * pitch * 2u, (size_t)(maxY - minY + 1) * pitch * 2u);
}

void PortGpu_PaintTexDelete(const PortGpuTex* tex) {
    if (!tex) return;
    PortGpuTex* t = (PortGpuTex*)tex;
    WiiuGx2_WaitIdle();
    WiiuGx2_TexDestroy(&t->t);
    free(t->paint);
    free(t);
}

/* ---- Where the frame goes ---- */

/* The GBA pixel's size on the TV: PIXEL PERFECT X4 (style 0), X3 (3), X2 (4); SCALED and BLUR
 * (1, 2) fill the 720 rows, 4.5x. X3 and X2 are for play only: menus and scenes draw at X4
 * (PortWide_DisplayStyle). */
static float StyleScale(void) {
    switch (PortWide_DisplayStyle()) {
        case 0: return 4.0f;
        case 3: return 3.0f;
        case 4: return 2.0f;
        default: return (float)TV_H / 160.0f;
    }
}

void PortGpuWiiu_FrameRect(float* baseX, float* baseY, float* scale, bool* smooth) {
    const float s = StyleScale();
    *scale = s;
    *baseX = floorf(((float)TV_W - 240.0f * s) * 0.5f);
    *baseY = floorf(((float)TV_H - 160.0f * s) * 0.5f);
    *smooth = PortWide_DisplayStyle() == 2;
}

/* ---- The draw half ---- */

/* AtlasApplyStaged, linear: slot (col, row) is the 8x8 texels at (col * 8, row * 8). */
static void AtlasApplyStaged(void) {
    if (sStageCount == 0 && !sAffineBg2ComposePending) return;
    WiiuGx2_WaitIdle(); /* the frames in flight may still sample these slots */
    uint16_t* atlas = (uint16_t*)WiiuGx2_TexPixels(&sAtlas.t);
    const size_t pitch = (size_t)sAtlas.t.pitch;
    int minRow = ATLAS_SLOT_ROWS, maxRow = -1;
    for (int i = 0; i < sStageCount; ++i) {
        const int slot = sStageSlot[i];
        const int row = slot / ATLAS_TILES_PER_ROW;
        uint16_t* dst = atlas + (size_t)row * 8 * pitch + (size_t)(slot % ATLAS_TILES_PER_ROW) * 8;
        const AtlasTexel* src = sStageTexels[i];
        for (int y = 0; y < 8; ++y)
            for (int px = 0; px < 8; ++px) dst[(size_t)y * pitch + px] = Gx2Texel(src[y * 8 + px]);
        sStageIndex[slot] = -1;
        if (row < minRow) minRow = row;
        if (row > maxRow) maxRow = row;
    }
    if (maxRow >= minRow)
        WiiuGx2_TexCpuWritten(&sAtlas.t, (size_t)minRow * 8 * pitch * 2, (size_t)(maxRow - minRow + 1) * 8 * pitch * 2);
    sStageCount = 0;
    memset(sDirtyRowMask, 0, sizeof(sDirtyRowMask));
    sAnyDirtySlot = false;
    if (sAffineBg2ComposePending && sAffineBg2TexReady) {
        const uint16_t* pal = (const uint16_t*)gBgPltt;
        const uint8_t* map = gVram + sAffineBg2ScreenBase;
        const uint8_t* chr = gVram + sAffineBg2CharBase;
        uint16_t* dst = (uint16_t*)WiiuGx2_TexPixels(&sAffineBg2.t);
        const size_t apitch = (size_t)sAffineBg2.t.pitch;
        for (int cy = 0; cy < 32; ++cy)
            for (int cx = 0; cx < 32; ++cx) {
                const uint8_t* g = chr + (uint32_t)PortGpu_GbaByte(map, (uint32_t)(cy * 32 + cx)) * 64u;
                for (int py = 0; py < 8; ++py)
                    for (int px = 0; px < 8; ++px) {
                        const uint8_t idx = PortGpu_GbaByte(g, (uint32_t)(py * 8 + px));
                        dst[(cy * 8 + py) * apitch + cx * 8 + px] =
                            Gx2Texel(Bgr555ToRgba5551(pal[idx], idx == 0));
                    }
            }
        WiiuGx2_TexCpuWritten(&sAffineBg2.t, 0, apitch * AFF_BG2_DIM * 2);
    }
    sAffineBg2ComposePending = false;
}

/* The item's fades (the 3DS's ConfigureFxTextureEnv): rgb * a + b. */
static void FxCoefficients(int fx, float* a, float* b) {
    *a = 1.0f;
    *b = 0.0f;
    if (fx & ITEM_FX_PALFADE) {
        *a = sPalFadeA;
        *b = sPalFadeB;
    }
    if ((fx & ITEM_FX_BRIGHT) && (sBldEffect == 2 || sBldEffect == 3)) {
        const float e = (float)sBldEvy / 16.0f;
        *a *= 1.0f - e;
        *b = *b * (1.0f - e) + (sBldEffect == 2 ? e : 0.0f);
    }
}

/* A state for `tex` with fades `fx`, opaque or GBA-blended. */
static WiiuGx2State ItemState(const PortGpuTex* tex, int fx, bool gbaBlend) {
    WiiuGx2State s = WiiuGx2_PlainState(&tex->t);
    float a, b;
    FxCoefficients(fx, &a, &b);
    if (gbaBlend) {
        /* GBATEK: out = min(31, src * EVA/16 + dst * EVB/16). */
        const float eva = (float)sBldEva / 16.0f;
        a *= eva;
        b *= eva;
        s.blend = WIIU_GX2_BLEND_GBA;
        s.alpha = (float)sBldEvb / 16.0f;
    }
    s.mul[0] = s.mul[1] = s.mul[2] = a;
    s.add[0] = s.add[1] = s.add[2] = b;
    return s;
}

/* A rectangle the tile quads are cut to, in canvas pixels (the window passes, DrawFrame). */
static bool sQuadClipOn;
static float sQuadClip[4]; /* x0, y0, x1, y1 */

/* An item's quad, with the 3DS's BuildDrawParams geometry: plain tiles snapped to whole
 * pixels edge by edge, affine subtiles rotated about their centre. */
static void ItemQuad(const DrawItem* item, float baseX, float baseY, float scale, float clipRightGba) {
    const PortGpuSubtex* st = item->img.subtex;
    float u0 = st->u0, v0 = st->v0, u1 = st->u1, v1 = st->v1;
    if (item->affine) {
        const PortAffineQuad q = PortAffine_SubtileQuad(baseX + item->x * scale, baseY + item->y * scale, item->w * scale,
                                                        item->h * scale, item->affBleedEdges, 1.0f);
        const float x0 = -q.cx, y0 = -q.cy, x1 = x0 + q.w, y1 = y0 + q.h;
        float px[4] = { x0, x0, x1, x1 };
        float py[4] = { y0, y1, y1, y0 };
        if (item->angle != 0.0f) {
            const float s = sinf(item->angle), c = cosf(item->angle);
            for (int k = 0; k < 4; ++k) {
                const float rx = px[k] * c - py[k] * s, ry = py[k] * c + px[k] * s;
                px[k] = rx;
                py[k] = ry;
            }
        }
        for (int k = 0; k < 4; ++k) {
            px[k] += q.x;
            py[k] += q.y;
        }
        const float us[4] = { u0, u0, u1, u1 }, vs[4] = { v0, v1, v1, v0 };
        WiiuGx2_Quad(px, py, us, vs);
        return;
    }
    float w = item->w;
    if (item->x + w > clipRightGba) {
        /* The minimap sprite overhangs the GBA frame; the GBA cuts it off. */
        if (item->x >= clipRightGba) return;
        const float visible = clipRightGba - item->x;
        u1 = u0 + (u1 - u0) * (visible / item->w);
        w = visible;
    }
    float left = floorf(baseX + item->x * scale + 0.5f);
    float top = floorf(baseY + item->y * scale + 0.5f);
    float right = floorf(baseX + (item->x + w) * scale + 0.5f);
    float bottom = floorf(baseY + (item->y + item->h) * scale + 0.5f);
    if (sQuadClipOn) {
        const float cl = left < sQuadClip[0] ? sQuadClip[0] : left, cr = right > sQuadClip[2] ? sQuadClip[2] : right;
        const float ct = top < sQuadClip[1] ? sQuadClip[1] : top, cb = bottom > sQuadClip[3] ? sQuadClip[3] : bottom;
        if (cr <= cl || cb <= ct) return;
        const float du = (u1 - u0) / (right - left), dv = (v1 - v0) / (bottom - top);
        const float nu0 = u0 + (cl - left) * du, nu1 = u0 + (cr - left) * du;
        const float nv0 = v0 + (ct - top) * dv, nv1 = v0 + (cb - top) * dv;
        u0 = nu0; u1 = nu1; v0 = nv0; v1 = nv1;
        left = cl; right = cr; top = ct; bottom = cb;
    }
    WiiuGx2_Rect(left, top, right - left, bottom - top, u0, v0, u1, v1);
}

/* Layer maps: redraw the stale cells, replacing them outright (transparent texels included),
 * as the 3DS does with ONE/ZERO and no alpha test. */
static void DrawLayerMaps(void) {
    for (int li = 0; li < 4; ++li) {
        const int ops = sLmOpCount[li];
        if (ops == 0 || !sLmReady[li]) continue;
        sLmOpCount[li] = 0;
        WiiuGx2_BeginTarget(&sLm[li].t);
        WiiuGx2State s = WiiuGx2_PlainState(&sAtlas.t);
        s.blend = WIIU_GX2_BLEND_REPLACE;
        s.alphaTest = false;
        WiiuGx2_SetState(&s);
        for (int i = 0; i < ops; ++i) {
            const int cell = sLmOps[li][i];
            const PortGpuSubtex* sub = &sSlotSubtexTable[sLmOpSlot[li][i]];
            WiiuGx2_Rect((float)((cell % LM_COLS) * 8), (float)((cell / LM_COLS) * 8), 8.0f, 8.0f, sub->u0, sub->v0,
                         sub->u1, sub->v1);
        }
        WiiuGx2_EndTarget();
        ++sLastLayerComposes;
    }
}

/* Issue #29's BG3 ripple, the strips straight onto the canvas: from BG3's layer map, or from
 * the haze target the tiles were drawn into this frame. */
static void DrawHaze(float baseX, float baseY, float scale) {
    const int rows = sHazeRows;
    const float width = 240.0f + 2.0f * (float)sHazeMarginX;
    const bool bright = (sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, 3);
    const PortGpuTex* src = sHazeFromMap ? &sLm[3] : &sHaze;
    WiiuGx2State s = ItemState(src, bright ? ITEM_FX_BRIGHT : 0, false);
    WiiuGx2_SetState(&s);
    const float x = baseX - (float)sHazeMarginX * scale;
    const float y0 = baseY - (float)sHazeMarginY * scale;
    for (int y = 0; y < rows; ++y) {
        int delta = (int)sHazeRowDelta[y];
        if (delta < -HAZE_MARGIN) delta = -HAZE_MARGIN;
        else if (delta > HAZE_MARGIN) delta = HAZE_MARGIN;
        float u, v, du, dv;
        if (sHazeFromMap) {
            u = (float)(sHazeMapScrollX - sHazeMapEL + delta) / (float)LM_W;
            v = (float)(sHazeMapScrollY - sHazeMapET + y) / (float)LM_H;
            du = width / (float)LM_W;
            dv = 1.0f / (float)LM_H;
        } else {
            u = (float)(HAZE_MARGIN + delta) / (float)HAZE_RT_W;
            v = (float)y / (float)HAZE_RT_H;
            du = width / (float)HAZE_RT_W;
            dv = 1.0f / (float)HAZE_RT_H;
        }
        const float top = floorf(y0 + (float)y * scale + 0.5f);
        const float bottom = floorf(y0 + (float)(y + 1) * scale + 0.5f);
        WiiuGx2_Rect(x, top, width * scale, bottom - top, u, v, u + du, v + dv);
    }
}

static void DrawHazeTarget(void) {
    WiiuGx2_BeginTarget(&sHaze.t);
    {
        /* Cleared to transparent: a flat REPLACE of nothing. */
        WiiuGx2State c = WiiuGx2_PlainState(&sAtlas.t);
        c.blend = WIIU_GX2_BLEND_REPLACE;
        c.alphaTest = false;
        WiiuGx2_SetState(&c);
        /* The atlas's last slot is never allocated and stays all zero (LM_TRANSPARENT_SLOT). */
        const PortGpuSubtex* clear = &sSlotSubtexTable[LM_TRANSPARENT_SLOT];
        WiiuGx2_Rect(0.0f, 0.0f, (float)HAZE_RT_W, (float)HAZE_RT_H, clear->u0, clear->v0, clear->u0, clear->v0);
    }
    for (int i = 0; i < sHazeTileCount; ++i) {
        const PortGpuSubtex* st = sHazeTiles[i].img.subtex;
        WiiuGx2State s = WiiuGx2_PlainState(&sHazeTiles[i].img.tex->t);
        WiiuGx2_SetState(&s);
        WiiuGx2_Rect((float)HAZE_MARGIN + sHazeTiles[i].x, sHazeTiles[i].y, 8.0f, 8.0f, st->u0, st->v0, st->u1, st->v1);
    }
    WiiuGx2_EndTarget();
}

/* A scene picture: behind the scene (with its BG's brighten / darken) or, for the close-up,
 * over the WIDE margins at BLDALPHA's EVA. */
static void DrawScenePicture(float x, float y, float scale, int fx, int eva) {
    const PortScenePictureDef* pic = sScenePic;
    WiiuGx2State s = ItemState(sScenePicTex, fx, false);
    if (eva < 16) {
        s.blend = WIIU_GX2_BLEND_ALPHA;
        s.alpha = (float)eva / 16.0f;
    }
    WiiuGx2_SetState(&s);
    WiiuGx2_Rect(x, y, (float)pic->width * scale, (float)pic->height * scale, 0.0f, 0.0f,
                 (float)pic->width / (float)pic->texWidth, (float)pic->height / (float)pic->texHeight);
}

/* DrawWideRoomMasks: black beyond the room, or the close-up's picture. */
static void DrawWideRoomMasks(float baseX, float baseY, float scale) {
    const WideView* v = &sWideView;
    if (sScenePicOnTop && sScenePicTex) {
        const int eva = (sBldEffect == 1 && BldIsFirstTarget(sIoBldcnt, 0)) ? sBldEva : 16;
        if (eva > 0)
            DrawScenePicture(baseX + (float)(sScenePicX - v->shiftX) * scale,
                             baseY + (float)(sScenePicY - v->shiftY) * scale, scale, 0, eva);
        return;
    }
    int left = v->maskL - v->shiftX, top = v->maskT - v->shiftY;
    int right = v->maskR - v->shiftX, bottom = v->maskB - v->shiftY;
    if (left > -v->shiftX) left = -v->shiftX;
    if (top > -v->shiftY) top = -v->shiftY;
    if (right < 240 - v->shiftX) right = 240 - v->shiftX;
    if (bottom < 160 - v->shiftY) bottom = 160 - v->shiftY;
    const float W = (float)CANVAS_W, H = (float)CANVAS_H;
    const float x0 = baseX + (float)left * scale, x1 = baseX + (float)right * scale;
    const float y0 = baseY + (float)top * scale, y1 = baseY + (float)bottom * scale;
    if (x0 > 0.0f) WiiuGx2_FillRect(0.0f, 0.0f, x0, H, kBlack);
    if (x1 < W) WiiuGx2_FillRect(x1, 0.0f, W - x1, H, kBlack);
    if (y0 > 0.0f) WiiuGx2_FillRect(0.0f, 0.0f, W, y0, kBlack);
    if (y1 < H) WiiuGx2_FillRect(0.0f, y1, W, H - y1, kBlack);
}

/* Issue #28: translucent black outside the power bomb's bright ellipse. */
static void DrawPowerBombFlash(float worldBaseX, float worldBaseY, float scale) {
    WiiuGx2State s = WiiuGx2_PlainState(WiiuGx2_WhiteTexture());
    s.blend = WIIU_GX2_BLEND_ALPHA;
    s.mul[0] = s.mul[1] = s.mul[2] = 0.0f;
    s.alpha = (float)sPbFlashEvy / 16.0f;
    WiiuGx2_SetState(&s);
    const float cx = worldBaseX + sPbFlashCxGba * scale, cy = worldBaseY + sPbFlashCyGba * scale;
    float rx = sPbFlashRxGba * scale, ry = sPbFlashRyGba * scale;
    if (rx < 1.0f) rx = 1.0f;
    if (ry < 1.0f) ry = 1.0f;
    const int kSeg = 64;
    float pix = 0, piy = 0, pox = 0, poy = 0;
    const float uv[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
    for (int i = 0; i <= kSeg; ++i) {
        const float a = (float)i * (2.0f * (float)M_PI / (float)kSeg);
        const float ca = cosf(a), sa = sinf(a);
        const float ix = cx + rx * ca, iy = cy + ry * sa;
        float m = fabsf(ca) > fabsf(sa) ? fabsf(ca) : fabsf(sa);
        if (m < 1e-4f) m = 1e-4f;
        const float ox = cx + 1000.0f * ca / m, oy = cy + 1000.0f * sa / m;
        if (i > 0) {
            const float xs[4] = { pix, pox, ox, ix }, ys[4] = { piy, poy, oy, iy };
            WiiuGx2_Quad(xs, ys, uv, uv);
        }
        pix = ix; piy = iy; pox = ox; poy = oy;
    }
}

static inline bool ItemPassesWindow(bool windowActive, WindowVis winVis, bool insidePass) {
    if (!windowActive) return true;
    if (winVis == WIN_VIS_ALWAYS) return true;
    return insidePass ? (winVis == WIN_VIS_INSIDE_ONLY) : (winVis == WIN_VIS_OUTSIDE_ONLY);
}

static char sShotPath[128]; /* PortGpuWiiu_RequestShot */
static bool sShotPending, sShotDrawn;

/* The canvas is an SDL texture of the TV's window; a new window (a layout change) makes a new
 * one. */
static bool CanvasReady(void) {
    void* image;
    int w, h, pitch;
    unsigned generation;
    if (!Screens_GpuCanvas(&image, &w, &h, &pitch, &generation)) return false;
    if (sCanvasReady && generation == sCanvasGeneration) return true;
    sCanvasGeneration = generation;
    sCanvasReady = w >= CANVAS_W && h >= CANVAS_H && WiiuGx2_TexWrapTarget(&sCanvas.t, image, w, h, pitch);
    if (!sCanvasReady) fprintf(stderr, "[GPU] the canvas cannot be drawn into\n");
    return sCanvasReady;
}

void Port_GpuRenderer_DrawFrame(void) {
    sFrameDrawn = false;
    if (!sInitialized || !CanvasReady()) return;
    if (!sFrameCollected) Port_GpuRenderer_CollectFrame();
    sFrameCollected = false;
    const uint64_t tStart = PortGpu_Ticks();
    AtlasApplyStaged();
    WiiuGx2_BeginFrame();

    const float screenBaseX = (float)CANVAS_FX, screenBaseY = (float)CANVAS_FY, scale = 1.0f;
    const float worldBaseX = screenBaseX - (float)sWideView.shiftX;
    const float worldBaseY = screenBaseY - (float)sWideView.shiftY;
    const float hudBaseY = screenBaseY - (float)PortWide_MarginY();
    const bool hudOverMasks = sWideOn || PortWide_MarginY() > 0;

    /* Offscreen first: their own targets, finished before the canvas samples them. */
    DrawLayerMaps();
    if (sHazeActive && !sHazeFromMap) DrawHazeTarget();

    sLastDrawCalls = 0;
    sLastBlendTransitions = 0;
    sLastDrawnPixels = 0;

    WiiuGx2_BeginTarget(&sCanvas.t);
    /* The backdrop (BG palette entry 0) everywhere. */
    {
        const uint16_t c = ((const uint16_t*)gBgPltt)[0];
        const float rgba[4] = { (float)(c & 31u) / 31.0f, (float)((c >> 5) & 31u) / 31.0f,
                                (float)((c >> 10) & 31u) / 31.0f, 1.0f };
        WiiuGx2_FillRect(0.0f, 0.0f, (float)CANVAS_W, (float)CANVAS_H, rgba);
    }

    if (sHazeActive) DrawHaze(screenBaseX, screenBaseY, scale);

    if (sScenePicTex && !sScenePicOnTop) {
        const int bg = sScenePic->bg;
        const bool bright = (sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, bg);
        DrawScenePicture(worldBaseX + (float)sScenePicX, worldBaseY + (float)sScenePicY, scale,
                         bright ? ITEM_FX_BRIGHT : 0, 16);
    }

    int drawCount = 0;
    /* With a window, the layers are drawn once inside it and once in each of the four strips
     * around it; every pass cuts its quads to its rectangle (port_gpu_vita.c says why), and the
     * scissor catches the affine quads, which are not cut. Without a scissor, one pass. */
    const bool windowPasses = sWindowActive && sForceWinScissor;
    const int wx0 = (int)worldBaseX + sWinLeft, wy0 = (int)worldBaseY + sWinTop;
    const int wx1 = (int)worldBaseX + sWinRight, wy1 = (int)worldBaseY + sWinBottom;
    const int strips[4][4] = {
        { 0, 0, CANVAS_W, wy0 },        /* above */
        { 0, wy1, CANVAS_W, CANVAS_H }, /* below */
        { 0, wy0, wx0, wy1 },           /* left */
        { wx1, wy0, CANVAS_W, wy1 },    /* right */
    };
    const int scissorPasses = windowPasses ? 5 : 1;
    bool blendActive = false;
    for (int sp = 0; sp < scissorPasses; ++sp) {
        const bool insidePass = (sp == 0);
        if (windowPasses) {
            const int inside[4] = { wx0, wy0, wx1, wy1 };
            const int* r = insidePass ? inside : strips[sp - 1];
            if (r[2] <= r[0] || r[3] <= r[1]) continue; /* nothing on that side */
            WiiuGx2_Clip(r[0], r[1], r[2], r[3]);
            sQuadClipOn = true;
            for (int k = 0; k < 4; ++k) sQuadClip[k] = (float)r[k];
        }
        for (int oi = 0; oi < sDrawOrderCount; ++oi) {
            const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
            if (!ItemPassesWindow(windowPasses, item->winVis, insidePass)) continue;
            if (hudOverMasks && item->isHud) continue; /* over the masks, below */
            if (item->blendAlpha != blendActive) {
                ++sLastBlendTransitions;
                blendActive = item->blendAlpha;
            }
            const WiiuGx2State s = ItemState(item->img.tex, item->gpuFx, item->blendAlpha);
            WiiuGx2_SetState(&s);
            const float baseX = item->screenFixed ? screenBaseX : worldBaseX;
            const float baseY = item->screenFixed ? (item->isHud ? hudBaseY : screenBaseY) : worldBaseY;
            ItemQuad(item, baseX, baseY, scale, 1e9f);
            ++drawCount;
        }
    }
    sQuadClipOn = false;
    if (windowPasses) WiiuGx2_ClipNone();

    if (sPbFlashActive && sPbFlashEvy > 0) DrawPowerBombFlash(worldBaseX, worldBaseY, scale);

    if (sWideOn) DrawWideRoomMasks(screenBaseX, screenBaseY, scale);

    if (hudOverMasks) {
        /* The HUD goes to the view's corners: energy and ammo (GBA x < 176) to the left edge, the
         * minimap to the right one. */
        const float hudShiftX = sWideOn ? (float)PortWide_MarginX() : 0.0f;
        for (int oi = 0; oi < sDrawOrderCount; ++oi) {
            const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
            if (!item->isHud) continue;
            const WiiuGx2State s = ItemState(item->img.tex, 0, false);
            WiiuGx2_SetState(&s);
            const float side = item->x < 176.0f ? -hudShiftX : hudShiftX;
            ItemQuad(item, screenBaseX + side, hudBaseY, scale, 240.0f);
            ++drawCount;
        }
    }
    WiiuGx2_EndTarget();
    WiiuGx2_EndFrame();
    if (sShotPending) sShotDrawn = true;
    sFrameDrawn = true;

    sLastDrawCalls = (uint32_t)drawCount;
    sLastEyesRendered = 1;
    sLastDrawMs = (float)((double)(PortGpu_Ticks() - tStart) / PortGpu_TicksPerMs());
}

bool PortGpuWiiu_Present(const uint32_t* bottom) {
    if (!sFrameDrawn) return false;
    sFrameDrawn = false;
    /* Onto the TV: the GBA frame, plus the WIDE margins when this frame has them. */
    const int mx = sWideOn ? PortWide_MarginX() : 0;
    const int my = (sWideOn || PortWide_MarginY() > 0) ? PortWide_MarginY() : 0;
    float baseX, baseY, s;
    bool smooth;
    PortGpuWiiu_FrameRect(&baseX, &baseY, &s, &smooth);
    const float src[4] = { (float)(CANVAS_FX - mx), (float)(CANVAS_FY - my), (float)(240 + 2 * mx),
                           (float)(160 + 2 * my) };
    const float dst[4] = { baseX - (float)mx * s, baseY - (float)my * s, src[2] * s, src[3] * s };
    const float frame[4] = { (float)CANVAS_FX, (float)CANVAS_FY, 240.0f, 160.0f };
    Screens_PresentCanvas(src, dst, frame, smooth, bottom);
    return true;
}

void PortGpuWiiu_RequestShot(const char* path) {
    snprintf(sShotPath, sizeof(sShotPath), "%s", path);
    sShotPending = true;
    sShotDrawn = false;
}

/* The canvas holds 0xRRGGBBAA words; the shots take the PPU's 0xAABBGGRR. */
static uint32_t CanvasToAbgr(uint32_t c) {
    return 0xFF000000u | ((c >> 24) & 0xFFu) | (((c >> 16) & 0xFFu) << 8) | (((c >> 8) & 0xFFu) << 16);
}

void PortGpuWiiu_TakeShot(void) {
    if (!sShotPending || !sShotDrawn) return;
    sShotPending = false;
    WiiuGx2_WaitIdle();
    static uint32_t frame[240 * 160];
    const uint32_t* canvas = (const uint32_t*)WiiuGx2_TexPixels(&sCanvas.t);
    const int pitch = sCanvas.t.pitch;
    for (int y = 0; y < 160; ++y)
        for (int x = 0; x < 240; ++x)
            frame[y * 240 + x] = CanvasToAbgr(canvas[(size_t)(CANVAS_FY + y) * pitch + CANVAS_FX + x]);
    if (!Trace_WritePpm(sShotPath, frame)) fprintf(stderr, "[GPU] cannot write %s\n", sShotPath);
    /* With WIDE, the whole view as well (f...-gpu-wide.ppm). */
    const int mx = sWideOn ? PortWide_MarginX() : 0, my = sWideOn ? PortWide_MarginY() : 0;
    if (mx > 0 || my > 0) {
        int x0 = CANVAS_FX - mx, y0 = CANVAS_FY - my, x1 = CANVAS_FX + 240 + mx, y1 = CANVAS_FY + 160 + my;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > CANVAS_W) x1 = CANVAS_W;
        if (y1 > CANVAS_H) y1 = CANVAS_H;
        const int w = x1 - x0, h = y1 - y0;
        uint32_t* wide = (uint32_t*)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (wide) {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    wide[(size_t)y * w + x] = CanvasToAbgr(canvas[(size_t)(y0 + y) * pitch + x0 + x]);
            char path[160];
            snprintf(path, sizeof(path), "%.*s-wide.ppm", (int)(strlen(sShotPath) - 4), sShotPath);
            Trace_WritePpmSized(path, wide, w, h);
            free(wide);
        }
    }
}

void Port_GpuRenderer_DumpAtlas(const char* ppmPath, const char* csvPath) {
    WiiuGx2_WaitIdle();
    FILE* f = fopen(ppmPath, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", ATLAS_W, ATLAS_H);
        const uint16_t* px = (const uint16_t*)WiiuGx2_TexPixels(&sAtlas.t);
        for (int y = 0; y < ATLAS_H; ++y)
            for (int x = 0; x < ATLAS_W; ++x) {
                const unsigned t = px[(size_t)y * sAtlas.t.pitch + x];
                const unsigned r5 = (t >> 11) & 31u, g5 = (t >> 6) & 31u, b5 = (t >> 1) & 31u;
                const uint8_t rgb[3] = { (uint8_t)((r5 << 3) | (r5 >> 2)), (uint8_t)((g5 << 3) | (g5 >> 2)),
                                         (uint8_t)((b5 << 3) | (b5 >> 2)) };
                fwrite(rgb, 1, 3, f);
            }
        fclose(f);
    }
    FILE* c = fopen(csvPath, "w");
    if (c) {
        fprintf(c, "slot,byteOffset,bpp8,palBank,hflip,vflip,isObj,brightAdjust,palHash,evy\n");
        for (int slot = 0; slot < sCacheCount; ++slot) {
            const TileCacheKey* k = &sCacheKeys[slot];
            fprintf(c, "%d,0x%05lX,%u,%u,%u,%u,%u,%u,0x%08lX,%u\n", slot, (unsigned long)k->byteOffset, k->bpp8,
                    k->palBank, k->hflip, k->vflip, k->isObj, k->brightAdjust, (unsigned long)sCachePalHash[slot],
                    sCacheEvy[slot]);
        }
        fclose(c);
    }
}

#endif /* __WIIU__ */
