/* The GPU renderer's backend on the PS Vita (docs/gpu-renderer-common.md, step 6):
 * draws what the common half (port/gpu/port_gpu_collect.c) collected, with SceGxm
 * through vita_gxm.c. A port of the 3DS backend's DrawFrame
 * (platform/3ds/source/port_gpu_renderer.c), which stays the reference for every
 * "why": one eye, no stereo, and GXM in place of citro2d and the PICA's texenv.
 *
 *  - Textures are linear (no PICA swizzle): the atlas and the affine BG2 RGBA5551
 *    written by the CPU, the layer maps and the haze target RGBA8 render targets.
 *  - The 3DS's texenv fades (texel * A + B) and constant-colour GBA blend
 *    (src * EVA + dst * EVB) are the quad program's uniforms (vita_gxm.h).
 *  - The 3DS splits the frame (C3D_FrameSplit) before sampling a target drawn in
 *    the same frame; GXM runs a context's scenes in order, so here the layer maps
 *    and the haze target are drawn in their own scenes before the display's.
 *  - The CPU writes the atlas only once the GPU has finished every frame it was
 *    handed (VitaGxm_WaitIdle), as the 3DS does after C3D_FrameBegin. */
#ifdef __vita__

#include "port_gpu_internal.h"
#include "port_gpu_platform.h"
#include "port_gpu_renderer.h"
#include "port_gpu_vita.h"
#include "port_affine_subtile.h"
#include "port_wide_view.h"
#include "vita_gxm.h"
#include "port_trace_pc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/kernel/processmgr.h>

struct PortGpuTex {
    SceGxmTexture tex;
    VitaGxmBlock mem; /* none for a render target's texture */
    int width, height;
    uint16_t* paint;  /* paint textures: the texels the common half paints, PICA order */
};

bool sHazeRtReady;
bool sAffineBg2TexReady;
bool sHazeRippleReady;
bool sLmReady[4];

static PortGpuTex sAtlas;
static PortGpuTex sAffineBg2;
static VitaGxmTarget sLmTarget[4];
static PortGpuTex sLmTex[4];
static VitaGxmTarget sHazeTarget;
static PortGpuTex sHazeTex;
static bool sDepthTint;

/* PICA order inside an 8x8 block (Morton), as the 3DS backend's kSwizzleLUT:
 * kSwizzle[y * 8 + x] is the texel's index in the block. */
static const uint8_t kSwizzle[64] = {
    0,  1,  4,  5,  16, 17, 20, 21, 2,  3,  6,  7,  18, 19, 22, 23, 8,  9,  12, 13, 24, 25,
    28, 29, 10, 11, 14, 15, 26, 27, 30, 31, 32, 33, 36, 37, 48, 49, 52, 53, 34, 35, 38, 39,
    50, 51, 54, 55, 40, 41, 44, 45, 56, 57, 60, 61, 42, 43, 46, 47, 58, 59, 62, 63,
};
static uint8_t sUnswizzleX[64], sUnswizzleY[64];

static void InitTexture(PortGpuTex* t, void* data, int width, int height, SceGxmTextureFormat format, bool wrap) {
    sceGxmTextureInitLinear(&t->tex, data, format, (uint32_t)width, (uint32_t)height, 0);
    sceGxmTextureSetMinFilter(&t->tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&t->tex, SCE_GXM_TEXTURE_FILTER_POINT);
    const SceGxmTextureAddrMode mode = wrap ? SCE_GXM_TEXTURE_ADDR_REPEAT : SCE_GXM_TEXTURE_ADDR_CLAMP;
    sceGxmTextureSetUAddrMode(&t->tex, mode);
    sceGxmTextureSetVAddrMode(&t->tex, mode);
    t->width = width;
    t->height = height;
}

static bool CreateCpuTexture(PortGpuTex* t, int width, int height, bool cdram, const char* name) {
    memset(t, 0, sizeof(*t));
    t->mem = VitaGxm_Alloc((size_t)width * height * 2, cdram, false, name);
    if (!t->mem.cpu) return false;
    memset(t->mem.cpu, 0, (size_t)width * height * 2);
    InitTexture(t, t->mem.cpu, width, height, SCE_GXM_TEXTURE_FORMAT_U5U5U5U1_RGBA, false);
    return true;
}

bool Port_GpuRenderer_Init(void) {
    if (sInitialized) return true;
    if (!VitaGxm_Ready()) return false;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            sUnswizzleX[kSwizzle[y * 8 + x]] = (uint8_t)x;
            sUnswizzleY[kSwizzle[y * 8 + x]] = (uint8_t)y;
        }
    if (!CreateCpuTexture(&sAtlas, ATLAS_W, ATLAS_H, true, "mzm_atlas")) return false;
    sAffineBg2TexReady = CreateCpuTexture(&sAffineBg2, AFF_BG2_DIM, AFF_BG2_DIM, false, "mzm_affine_bg2");
    for (int i = 0; i < 4; ++i) {
        sLmReady[i] = VitaGxm_TargetCreate(&sLmTarget[i], LM_W, LM_H, true, "mzm_layer_map");
        memset(&sLmTex[i], 0, sizeof(sLmTex[i]));
        sLmTex[i].tex = sLmTarget[i].tex;
        sLmTex[i].width = LM_W;
        sLmTex[i].height = LM_H;
        sLmTex[i].mem.uid = -1;
    }
    sHazeRtReady = VitaGxm_TargetCreate(&sHazeTarget, HAZE_RT_W, HAZE_RT_H, false, "mzm_haze");
    sHazeTex.tex = sHazeTarget.tex;
    sHazeTex.width = HAZE_RT_W;
    sHazeTex.height = HAZE_RT_H;
    sHazeTex.mem.uid = -1;
    /* The ripple reads BG3 straight from its layer map when it has one (sHazeFromMap):
     * the strips go onto the screen in one pass, no ripple target needed. */
    sHazeRippleReady = true;

    gPortGpuAtlasTex = &sAtlas;
    gPortGpuAffineBg2Tex = &sAffineBg2;
    for (int i = 0; i < 4; ++i) gPortGpuLayerTex[i] = &sLmTex[i];
    PortGpuCollect_Init();
    fprintf(stderr, "[GPU] renderer up: haze=%d layermaps=%d%d%d%d affine=%d\n", (int)sHazeRtReady, (int)sLmReady[0],
           (int)sLmReady[1], (int)sLmReady[2], (int)sLmReady[3], (int)sAffineBg2TexReady);

    sInitialized = true;
    return true;
}

void Port_GpuRenderer_Shutdown(void) {
    if (!sInitialized) return;
    VitaGxm_WaitIdle();
    sInitialized = false;
    sGpuRendererActive = false;
}

void Port_GpuRenderer_SetDepthTint(bool on) { sDepthTint = on; }
bool Port_GpuRenderer_DepthTintEnabled(void) { return sDepthTint; }

/* ---- port_gpu_platform.h ---- */

uint64_t PortGpu_Ticks(void) { return (uint64_t)sceKernelGetProcessTimeWide(); }
uint32_t PortGpu_TicksToUs(uint64_t ticks) { return (uint32_t)ticks; }
double PortGpu_TicksPerMs(void) { return 1000.0; }
/* Where a frame's time goes, to the log every 300 frames with the frame rate (frontend_vita.c's
 * LogPace): the collector's phases and counters (port_gpu_platform.h), this file's draw, and what
 * GXM waited for (vita_gxm.c: an arena slot the GPU still reads, the display queue -- the wait
 * for the display, idle time --, a scene to begin). */
static uint64_t sPerfUs[PERF_PHASE_COUNT];
static uint64_t sPerfCnt[PERF_COUNT_COUNT];
static uint64_t sPerfItems, sPerfMapOps;
void PortGpu_PerfPhaseAdd(PerfPhase phase, uint64_t ticks) { sPerfUs[phase] += ticks; }
void PortGpu_PerfCountAdd(PerfCounter counter, unsigned count) { sPerfCnt[counter] += count; }
void PortGpuVita_PerfReport(unsigned frames) {
    extern uint64_t VitaGxm_PerfWaitUs(int which);
    const double f = frames ? (double)frames : 1.0;
    fprintf(stderr, "[PERF] ms/frame: vramdiff %.2f sprites %.2f bg %.2f (tiles %.2f) rest %.2f | apply+maps %.2f items %.2f "
            "display %.2f | gxm wait arena %.2f queue %.2f begin %.2f | items %.0f mapcells %.0f\n",
            sPerfUs[PERF_PHASE_VRAM_DIFF] / 1000.0 / f, sPerfUs[PERF_PHASE_SPRITES] / 1000.0 / f,
            sPerfUs[PERF_PHASE_BG] / 1000.0 / f, sPerfUs[PERF_PHASE_BG_TILES] / 1000.0 / f,
            sPerfUs[PERF_PHASE_COLLECT_REST] / 1000.0 / f, sPerfUs[PERF_PHASE_DRAW_MAPS] / 1000.0 / f,
            sPerfUs[PERF_PHASE_DRAW_ITEMS] / 1000.0 / f, sPerfUs[PERF_PHASE_FRAME_END] / 1000.0 / f,
            VitaGxm_PerfWaitUs(0) / 1000.0 / f, VitaGxm_PerfWaitUs(1) / 1000.0 / f, VitaGxm_PerfWaitUs(2) / 1000.0 / f,
            sPerfItems / f, sPerfMapOps / f);
    fprintf(stderr, "[PERF] per frame: lm walk %.2f ms, lm %.2f ms, bg layers %.2f ms, haze %.2f ms, lookups %.0f, decodes %.0f, "
            "positions %.0f, wide rebuilt %.0f\n",
            sPerfCnt[PERF_COUNT_LM_WALK_US] / 1000.0 / f, sPerfCnt[PERF_COUNT_LM_US] / 1000.0 / f,
            sPerfCnt[PERF_COUNT_BG_LAYERS_US] / 1000.0 / f, sPerfCnt[PERF_COUNT_HAZE_US] / 1000.0 / f,
            sPerfCnt[PERF_COUNT_TILE_LOOKUPS] / f, sPerfCnt[PERF_COUNT_TILE_DECODES] / f,
            sPerfCnt[PERF_COUNT_TILE_POSITIONS] / f, sPerfCnt[PERF_COUNT_WIDE_REBUILT] / f);
    memset(sPerfUs, 0, sizeof(sPerfUs));
    memset(sPerfCnt, 0, sizeof(sPerfCnt));
    sPerfItems = sPerfMapOps = 0;
}

const PortGpuTex* PortGpu_PaintTexCreate(int width, int height, uint16_t** outTexels) {
    *outTexels = NULL;
    PortGpuTex* t = (PortGpuTex*)calloc(1, sizeof(PortGpuTex));
    if (!t) return NULL;
    if (!CreateCpuTexture(t, width, height, false, "mzm_paint")) {
        free(t);
        return NULL;
    }
    t->paint = (uint16_t*)calloc((size_t)width * height, sizeof(uint16_t));
    if (!t->paint) {
        VitaGxm_Free(&t->mem);
        free(t);
        return NULL;
    }
    *outTexels = t->paint;
    return t;
}

void PortGpu_PaintTexUpdate(const PortGpuTex* tex, uint32_t firstTexel, uint32_t lastTexel) {
    if (!tex || !tex->paint) return;
    uint16_t* dst = (uint16_t*)tex->mem.cpu;
    const uint32_t blocksPerRow = (uint32_t)tex->width / 8u;
    const uint32_t count = (uint32_t)tex->width * (uint32_t)tex->height;
    if (lastTexel >= count) lastTexel = count - 1;
    for (uint32_t i = firstTexel; i <= lastTexel; ++i) {
        const uint32_t block = i >> 6, m = i & 63u;
        const uint32_t x = (block % blocksPerRow) * 8u + sUnswizzleX[m];
        const uint32_t y = (block / blocksPerRow) * 8u + sUnswizzleY[m];
        dst[y * (uint32_t)tex->width + x] = tex->paint[i];
    }
}

void PortGpu_PaintTexDelete(const PortGpuTex* tex) {
    if (!tex) return;
    PortGpuTex* t = (PortGpuTex*)tex;
    VitaGxm_WaitIdle();
    VitaGxm_Free(&t->mem);
    free(t->paint);
    free(t);
}

/* ---- the draw half ---- */

/* The GBA pixel's size on screen: PIXEL PERFECT X3 (style 0), X2 (3), 1:1 (4); SCALED and BLUR
 * (1, 2) fill the 544 rows, 3.4x. X2 and 1:1 are for play only: menus and scenes draw at X3
 * (PortWide_DisplayStyle). */
static float StyleScale(void) {
    switch (PortWide_DisplayStyle()) {
        case 0: return 3.0f;
        case 3: return 2.0f;
        case 4: return 1.0f;
        default: return (float)VITA_GXM_DISPLAY_H / 160.0f;
    }
}

void PortGpuVita_FrameRect(float* baseX, float* baseY, float* scale) {
    const float s = StyleScale();
    *scale = s;
    *baseX = floorf(((float)VITA_GXM_DISPLAY_W - 240.0f * s) * 0.5f);
    *baseY = floorf(((float)VITA_GXM_DISPLAY_H - 160.0f * s) * 0.5f);
}

/* The frame is composed at the GBA's own size into this target, the GBA frame at
 * (CANVAS_FX, CANVAS_FY), and scaled onto the screen as one quad, exactly as the
 * software frame is (VitaGxm_DrawSoftFrame): drawing each 8x8 tile scaled by 3.4
 * rounds every tile's edges on its own, a pixel off here and there against the
 * PPU's picture. 1024x576 holds the widest view (WIDE PIXEL PERFECT 1:1, the whole
 * 960x544 screen: 360 a side, 192 above and below). */
enum { CANVAS_W = 1024, CANVAS_H = 576, CANVAS_FX = 392, CANVAS_FY = 208 };
static const float kBlack[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

/* SCALED (SHARP) and BLUR (SMOOTH) enlarge the frame by 3.4: SHARP keeps the pixels even
 * (VITA_GXM_SCALE_SHARP), SMOOTH is bilinear. The PIXEL PERFECT sizes are whole multiples. */
static VitaGxmScaleFilter StyleFilter(void) {
    switch (PortWide_DisplayStyle()) {
        case 1: return VITA_GXM_SCALE_SHARP;
        case 2: return VITA_GXM_SCALE_SMOOTH;
        default: return VITA_GXM_SCALE_NEAREST;
    }
}

void PortGpuVita_DrawSoftFrame(const uint32_t* pixels) {
    float baseX, baseY, scale;
    PortGpuVita_FrameRect(&baseX, &baseY, &scale);
    VitaGxmScaled pic = { NULL, 0.0f, 0.0f, 1.0f, 1.0f };
    if (pixels) {
        /* Before the display scene: SHARP draws a scene of its own. */
        const SceGxmTexture* tex = VitaGxm_SoftTexture(pixels, 240, 160);
        pic = VitaGxm_PrepareScaled(tex, 240, 160, 0.0f, 0.0f, 240.0f, 160.0f, scale, StyleFilter());
    }
    VitaGxm_BeginDisplayScene();
    VitaGxm_FillRect(0.0f, 0.0f, (float)VITA_GXM_DISPLAY_W, (float)VITA_GXM_DISPLAY_H, kBlack);
    if (pic.tex) {
        VitaGxmState s = VitaGxm_PlainState(pic.tex);
        s.alphaRef = 0.0f;
        VitaGxm_SetState(&s);
        VitaGxm_Rect(baseX, baseY, 240.0f * scale, 160.0f * scale, pic.u0, pic.v0, pic.u1, pic.v1);
        VitaGxm_Flush();
    }
    PortWide_SetFrameDrawn(false);
}

/* AtlasApplyStaged, linear: slot (col, row) is the 8x8 texels at (col * 8, row * 8). */
static void AtlasApplyStaged(void) {
    if (sStageCount == 0 && !sAffineBg2ComposePending) return;
    VitaGxm_WaitIdle(); /* the frames in flight may still sample these slots */
    uint16_t* atlas = (uint16_t*)sAtlas.mem.cpu;
    for (int i = 0; i < sStageCount; ++i) {
        const int slot = sStageSlot[i];
        uint16_t* dst = atlas + (size_t)(slot / ATLAS_TILES_PER_ROW) * 8 * ATLAS_W + (size_t)(slot % ATLAS_TILES_PER_ROW) * 8;
        const AtlasTexel* src = sStageTexels[i];
        for (int y = 0; y < 8; ++y) memcpy(dst + (size_t)y * ATLAS_W, src + y * 8, 8 * sizeof(uint16_t));
        sStageIndex[slot] = -1;
    }
    sStageCount = 0;
    memset(sDirtyRowMask, 0, sizeof(sDirtyRowMask));
    sAnyDirtySlot = false;
    if (sAffineBg2ComposePending) {
        const uint16_t* pal = (const uint16_t*)gBgPltt;
        const uint8_t* map = gVram + sAffineBg2ScreenBase;
        const uint8_t* chr = gVram + sAffineBg2CharBase;
        uint16_t* dst = (uint16_t*)sAffineBg2.mem.cpu;
        for (int cy = 0; cy < 32; ++cy)
            for (int cx = 0; cx < 32; ++cx) {
                const uint8_t* g = chr + (uint32_t)map[cy * 32 + cx] * 64u;
                for (int py = 0; py < 8; ++py)
                    for (int px = 0; px < 8; ++px) {
                        const uint8_t idx = g[py * 8 + px];
                        dst[(cy * 8 + py) * AFF_BG2_DIM + cx * 8 + px] = Bgr555ToRgba5551(pal[idx], idx == 0);
                    }
            }
        sAffineBg2ComposePending = false;
    }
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
static VitaGxmState ItemState(const PortGpuTex* tex, int fx, bool gbaBlend) {
    VitaGxmState s = VitaGxm_PlainState(&tex->tex);
    float a, b;
    FxCoefficients(fx, &a, &b);
    if (gbaBlend) {
        /* GBATEK: out = min(31, src * EVA/16 + dst * EVB/16). */
        const float eva = (float)sBldEva / 16.0f, evb = (float)sBldEvb / 16.0f;
        a *= eva;
        b *= eva;
        s.blend = VITA_GXM_BLEND_GBA;
        s.mul[3] = evb;
        s.add[3] = 0.0f;
    }
    s.mul[0] = s.mul[1] = s.mul[2] = a;
    s.add[0] = s.add[1] = s.add[2] = b;
    return s;
}

/* An item's quad, with the 3DS's BuildDrawParams geometry: plain tiles snapped
 * to whole screen pixels edge by edge, affine subtiles rotated about their centre. */
/* A rectangle the tile quads are cut to, in canvas pixels (the window passes, DrawFrame). Exact,
 * where the GXM region clip works in whole 32-pixel tiles. Affine quads are left to the region
 * clip. */
static bool sQuadClipOn;
static float sQuadClip[4]; /* x0, y0, x1, y1 */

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
        VitaGxm_Quad(px, py, us, vs);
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
        /* The texture coordinates follow the cut (a flip is in their order, so this holds for it too). */
        const float du = (u1 - u0) / (right - left), dv = (v1 - v0) / (bottom - top);
        const float nu0 = u0 + (cl - left) * du, nu1 = u0 + (cr - left) * du;
        const float nv0 = v0 + (ct - top) * dv, nv1 = v0 + (cb - top) * dv;
        u0 = nu0; u1 = nu1; v0 = nv0; v1 = nv1;
        left = cl; right = cr; top = ct; bottom = cb;
    }
    VitaGxm_Rect(left, top, right - left, bottom - top, u0, v0, u1, v1);
}

static void ClearTarget(void) {
    VitaGxmState s = VitaGxm_PlainState(VitaGxm_WhiteTexture());
    s.mul[0] = s.mul[1] = s.mul[2] = s.mul[3] = 0.0f;
    s.add[0] = s.add[1] = s.add[2] = s.add[3] = 0.0f;
    s.alphaRef = 0.0f;
    VitaGxm_SetState(&s);
    VitaGxm_Rect(0.0f, 0.0f, 4096.0f, 4096.0f, 0.25f, 0.25f, 0.75f, 0.75f);
}

/* Layer maps: redraw the stale cells, replacing them outright (transparent
 * texels included), as the 3DS does with ONE/ZERO and no alpha test. */
static void DrawLayerMaps(void) {
    for (int li = 0; li < 4; ++li) {
        const int ops = sLmOpCount[li];
        if (ops == 0 || !sLmReady[li]) continue;
        sLmOpCount[li] = 0;
        VitaGxm_BeginTargetScene(&sLmTarget[li]);
        VitaGxmState s = VitaGxm_PlainState(&sAtlas.tex);
        s.alphaRef = 0.0f;
        VitaGxm_SetState(&s);
        for (int i = 0; i < ops; ++i) {
            const int cell = sLmOps[li][i];
            const PortGpuSubtex* sub = &sSlotSubtexTable[sLmOpSlot[li][i]];
            VitaGxm_Rect((float)((cell % LM_COLS) * 8), (float)((cell / LM_COLS) * 8), 8.0f, 8.0f, sub->u0, sub->v0,
                         sub->u1, sub->v1);
        }
        VitaGxm_EndScene();
        ++sLastLayerComposes;
    }
}

/* Issue #29's BG3 ripple, the strips straight onto the screen: from BG3's layer
 * map, or from the haze target the tiles were drawn into this frame. */
static void DrawHaze(float baseX, float baseY, float scale) {
    const int rows = sHazeRows;
    const float width = 240.0f + 2.0f * (float)sHazeMarginX;
    const bool bright = (sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, 3);
    const PortGpuTex* src = sHazeFromMap ? &sLmTex[3] : &sHazeTex;
    VitaGxmState s = ItemState(src, bright ? ITEM_FX_BRIGHT : 0, false);
    VitaGxm_SetState(&s);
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
        VitaGxm_Rect(x, top, width * scale, bottom - top, u, v, u + du, v + dv);
    }
}

static void DrawHazeTarget(void) {
    VitaGxm_BeginTargetScene(&sHazeTarget);
    ClearTarget();
    VitaGxmState s = VitaGxm_PlainState(&sAtlas.tex);
    for (int i = 0; i < sHazeTileCount; ++i) {
        const PortGpuSubtex* st = sHazeTiles[i].img.subtex;
        s.tex = &sHazeTiles[i].img.tex->tex;
        VitaGxm_SetState(&s);
        VitaGxm_Rect((float)HAZE_MARGIN + sHazeTiles[i].x, sHazeTiles[i].y, 8.0f, 8.0f, st->u0, st->v0, st->u1, st->v1);
    }
    VitaGxm_EndScene();
}

/* A scene picture: behind the scene (with its BG's brighten / darken) or, for
 * the close-up, over the WIDE margins at BLDALPHA's EVA. */
static void DrawScenePicture(float x, float y, float scale, int fx, int eva) {
    const PortScenePictureDef* pic = sScenePic;
    VitaGxmState s = ItemState(sScenePicTex, fx, false);
    if (eva < 16) {
        s.blend = VITA_GXM_BLEND_ALPHA;
        s.mul[3] = (float)eva / 16.0f;
        s.add[3] = 0.0f;
    }
    VitaGxm_SetState(&s);
    VitaGxm_Rect(x, y, (float)pic->width * scale, (float)pic->height * scale, 0.0f, 0.0f,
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
    if (x0 > 0.0f) VitaGxm_FillRect(0.0f, 0.0f, x0, H, kBlack);
    if (x1 < W) VitaGxm_FillRect(x1, 0.0f, W - x1, H, kBlack);
    if (y0 > 0.0f) VitaGxm_FillRect(0.0f, 0.0f, W, y0, kBlack);
    if (y1 < H) VitaGxm_FillRect(0.0f, y1, W, H - y1, kBlack);
}

/* Issue #28: translucent black outside the power bomb's bright ellipse. */
static void DrawPowerBombFlash(float worldBaseX, float worldBaseY, float scale) {
    VitaGxmState s = VitaGxm_PlainState(VitaGxm_WhiteTexture());
    s.blend = VITA_GXM_BLEND_ALPHA;
    s.mul[0] = s.mul[1] = s.mul[2] = 0.0f;
    s.mul[3] = (float)sPbFlashEvy / 16.0f;
    s.add[3] = 0.0f;
    VitaGxm_SetState(&s);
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
            VitaGxm_Quad(xs, ys, uv, uv);
        }
        pix = ix; piy = iy; pox = ox; poy = oy;
    }
}

static inline bool ItemPassesWindow(bool windowActive, WindowVis winVis, bool insidePass) {
    if (!windowActive) return true;
    if (winVis == WIN_VIS_ALWAYS) return true;
    return insidePass ? (winVis == WIN_VIS_INSIDE_ONLY) : (winVis == WIN_VIS_OUTSIDE_ONLY);
}

static VitaGxmTarget sCanvas;
static char sShotPath[128];         /* PortGpuVita_RequestShot */
static bool sShotPending, sShotDrawn;
static bool sCanvasTried, sCanvasReady;

void Port_GpuRenderer_DrawFrame(void) {
    if (!sInitialized) return;
    if (!sCanvasTried) {
        sCanvasTried = true;
        sCanvasReady = VitaGxm_TargetCreate(&sCanvas, CANVAS_W, CANVAS_H, false, "mzm_canvas");
    }
    if (!sCanvasReady) return;
    if (!sFrameCollected) Port_GpuRenderer_CollectFrame();
    sFrameCollected = false;
    const uint64_t tStart = PortGpu_Ticks();
    for (int li = 0; li < 4; ++li) sPerfMapOps += (uint64_t)sLmOpCount[li];
    AtlasApplyStaged();

    const float screenBaseX = (float)CANVAS_FX, screenBaseY = (float)CANVAS_FY, scale = 1.0f;
    const float worldBaseX = screenBaseX - (float)sWideView.shiftX;
    const float worldBaseY = screenBaseY - (float)sWideView.shiftY;
    const float hudBaseY = screenBaseY - (float)PortWide_MarginY();
    const bool hudOverMasks = sWideOn || PortWide_MarginY() > 0;
    /* PIXEL PERFECT 1:1 in WIDE or WIDE + AI (in play only: PortWide_DisplayStyle): the HUD and
     * the overlay text (item and area banners, the escape countdown) are too small to read at the
     * GBA's own size on a view as wide as the screen. They are left out of the canvas and drawn on
     * the screen at X2 afterwards. In ORIGINAL the picture stays the GBA's 240x160, text included. */
    const bool textX2 = PortWide_DisplayStyle() == 4 && PortWide_Selected();

    /* Offscreen first: their own scenes, finished before a later scene samples them. */
    DrawLayerMaps();
    if (sHazeActive && !sHazeFromMap) DrawHazeTarget();

    sLastDrawCalls = 0;
    sLastBlendTransitions = 0;
    sLastDrawnPixels = 0;

    const uint64_t tItems = PortGpu_Ticks();
    PortGpu_PerfPhaseAdd(PERF_PHASE_DRAW_MAPS, tItems - tStart);
    VitaGxm_BeginTargetScene(&sCanvas);
    /* The backdrop (BG palette entry 0) everywhere. */
    {
        const uint16_t c = (uint16_t)(gBgPltt[0] | ((uint16_t)gBgPltt[1] << 8));
        const float rgba[4] = { (float)(c & 31u) / 31.0f, (float)((c >> 5) & 31u) / 31.0f,
                                (float)((c >> 10) & 31u) / 31.0f, 1.0f };
        VitaGxm_FillRect(0.0f, 0.0f, (float)CANVAS_W, (float)CANVAS_H, rgba);
    }

    if (sHazeActive) DrawHaze(screenBaseX, screenBaseY, scale);

    if (sScenePicTex && !sScenePicOnTop) {
        const int bg = sScenePic->bg;
        const bool bright = (sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, bg);
        DrawScenePicture(worldBaseX + (float)sScenePicX, worldBaseY + (float)sScenePicY, scale,
                         bright ? ITEM_FX_BRIGHT : 0, 16);
    }

    int drawCount = 0;
    /* With a window, the layers are drawn once inside it and once outside, and only a scissor
     * tells the two apart (sForceWinScissor: Samus's close-up, whose BG1 and BG2 show only in
     * the WIDE margins). Otherwise the window rect clips nothing in this renderer (see
     * port_gpu_collect.c), and a second unclipped pass would paint the layers shown both inside
     * and outside over the first pass's; the 3DS's depth test hides such a redraw, the Vita draws
     * in order, so it takes every layer once.
     *
     * The outside is drawn as the four strips around the window, and every pass cuts its quads
     * to its rectangle (sQuadClip): the GXM region clip works in 32-pixel tiles, and the frame
     * does not sit on them, so its inverse clip (SCE_GXM_REGION_CLIP_INSIDE) let the outside
     * pass draw over the window, and the close-up's face went behind the room. The region clip
     * stays on for the affine quads, which are not cut. */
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
            const int* r = insidePass ? (const int[4]){ wx0, wy0, wx1, wy1 } : strips[sp - 1];
            if (r[2] <= r[0] || r[3] <= r[1]) continue; /* nothing on that side */
            VitaGxm_Clip(r[0], r[1], r[2], r[3], true);
            sQuadClipOn = true;
            for (int k = 0; k < 4; ++k) sQuadClip[k] = (float)r[k];
        }
        for (int oi = 0; oi < sDrawOrderCount; ++oi) {
            const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
            if (!ItemPassesWindow(windowPasses, item->winVis, insidePass)) continue;
            if (hudOverMasks && item->isHud) continue; /* over the masks, below */
            if (textX2 && item->screenFixed) continue; /* on the screen, at X2 */
            if (item->blendAlpha != blendActive) {
                ++sLastBlendTransitions;
                blendActive = item->blendAlpha;
            }
            const VitaGxmState s = ItemState(item->img.tex, item->gpuFx, item->blendAlpha);
            VitaGxm_SetState(&s);
            const float baseX = item->screenFixed ? screenBaseX : worldBaseX;
            const float baseY = item->screenFixed ? (item->isHud ? hudBaseY : screenBaseY) : worldBaseY;
            ItemQuad(item, baseX, baseY, scale, 1e9f);
            ++drawCount;
        }
    }
    sQuadClipOn = false;
    if (sForceWinScissor) VitaGxm_ClipNone();

    if (sPbFlashActive && sPbFlashEvy > 0) DrawPowerBombFlash(worldBaseX, worldBaseY, scale);

    if (sWideOn) DrawWideRoomMasks(screenBaseX, screenBaseY, scale);

    if (hudOverMasks && !textX2) {
        /* The HUD goes to the view's corners: energy and ammo (GBA x < 176) to the left edge, the
         * minimap to the right one. At X3 that is the GBA frame's place give or take the 40-px
         * margin; at X2 and 1:1 the frame sits far from the screen's edges. */
        const float hudShiftX = sWideOn ? (float)PortWide_MarginX() : 0.0f;
        for (int oi = 0; oi < sDrawOrderCount; ++oi) {
            const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
            if (!item->isHud) continue;
            const VitaGxmState s = ItemState(item->img.tex, 0, false);
            VitaGxm_SetState(&s);
            const float side = item->x < 176.0f ? -hudShiftX : hudShiftX;
            ItemQuad(item, screenBaseX + side, hudBaseY, scale, 240.0f);
            ++drawCount;
        }
    }
    VitaGxm_EndScene();
    if (sShotPending) sShotDrawn = true;
    const uint64_t tDisplay = PortGpu_Ticks();
    PortGpu_PerfPhaseAdd(PERF_PHASE_DRAW_ITEMS, tDisplay - tItems);
    sPerfItems += (uint64_t)drawCount;

    /* Onto the screen: the GBA frame, plus the WIDE margins when this frame has them. */
    const int mx = sWideOn ? PortWide_MarginX() : 0;
    const int my = (sWideOn || PortWide_MarginY() > 0) ? PortWide_MarginY() : 0;
    float baseX, baseY, displayScale;
    PortGpuVita_FrameRect(&baseX, &baseY, &displayScale);
    const float cx = (float)(CANVAS_FX - mx), cy = (float)(CANVAS_FY - my);
    const float cw = (float)(240 + 2 * mx), ch = (float)(160 + 2 * my);
    /* Before the display scene: SHARP draws a scene of its own. */
    const VitaGxmScaled pic =
        VitaGxm_PrepareScaled(&sCanvas.tex, CANVAS_W, CANVAS_H, cx, cy, cw, ch, displayScale, StyleFilter());
    VitaGxm_BeginDisplayScene();
    VitaGxm_FillRect(0.0f, 0.0f, (float)VITA_GXM_DISPLAY_W, (float)VITA_GXM_DISPLAY_H, kBlack);
    VitaGxmState s = VitaGxm_PlainState(pic.tex);
    s.alphaRef = 0.0f;
    VitaGxm_SetState(&s);
    VitaGxm_Rect(baseX - (float)mx * displayScale, baseY - (float)my * displayScale, cw * displayScale,
                 ch * displayScale, pic.u0, pic.v0, pic.u1, pic.v1);
    if (textX2) {
        /* The text left out of the canvas (textX2), twice the GBA's size. The HUD in the view's
         * corners as at the other sizes: energy and ammo (GBA x < 176) from its left edge, the
         * minimap from its right one. The banners stay centred on the GBA frame. */
        const float ts = 2.0f * displayScale;
        const float viewL = baseX - (float)mx * displayScale, viewT = baseY - (float)my * displayScale;
        const float viewR = viewL + cw * displayScale;
        const float frameCx = baseX + 120.0f * displayScale, frameCy = baseY + 80.0f * displayScale;
        /* HUD pieces above the GBA's top row (a minimap sprite at y -6) stay hidden there; at X2
         * they would show above a view that does not reach the screen's top (ORIGINAL). */
        bool hudClip = false;
        for (int oi = 0; oi < sDrawOrderCount; ++oi) {
            const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
            if (!item->screenFixed) continue;
            if (item->isHud) {
                if (!hudClip) {
                    VitaGxm_Clip(0, (int)viewT, VITA_GXM_DISPLAY_W, VITA_GXM_DISPLAY_H, true);
                    hudClip = true;
                }
                const VitaGxmState hs = ItemState(item->img.tex, 0, false);
                VitaGxm_SetState(&hs);
                ItemQuad(item, item->x < 176.0f ? viewL : viewR - 240.0f * ts, viewT, ts, 240.0f);
            } else {
                if (hudClip) {
                    VitaGxm_ClipNone();
                    hudClip = false;
                }
                const VitaGxmState ts2 = ItemState(item->img.tex, item->gpuFx, item->blendAlpha);
                VitaGxm_SetState(&ts2);
                ItemQuad(item, frameCx - 120.0f * ts, frameCy - 80.0f * ts, ts, 1e9f);
            }
            ++drawCount;
        }
        if (hudClip) VitaGxm_ClipNone();
    }
    VitaGxm_Flush();
    /* The display scene stays open: the frontend closes it (VitaGxm_EndDisplay). */

    sLastDrawCalls = (uint32_t)drawCount;
    sLastEyesRendered = 1;
    sLastDrawMs = (float)((double)(PortGpu_Ticks() - tStart) / PortGpu_TicksPerMs());
    PortGpu_PerfPhaseAdd(PERF_PHASE_FRAME_END, PortGpu_Ticks() - tDisplay);
}

void PortGpuVita_RequestShot(const char* path) {
    snprintf(sShotPath, sizeof(sShotPath), "%s", path);
    sShotPending = true;
    sShotDrawn = false;
}

void PortGpuVita_TakeShot(void) {
    if (!sShotPending || !sShotDrawn) return;
    sShotPending = false;
    VitaGxm_WaitIdle();
    static uint32_t frame[240 * 160];
    const uint32_t* canvas = (const uint32_t*)sCanvas.mem.cpu;
    for (int y = 0; y < 160; ++y)
        memcpy(frame + y * 240, canvas + (size_t)(CANVAS_FY + y) * CANVAS_W + CANVAS_FX, 240 * sizeof(uint32_t));
    if (!Trace_WritePpm(sShotPath, frame)) fprintf(stderr, "[GPU] cannot write %s\n", sShotPath);
    /* With WIDE, the whole view as well (f...-gpu-wide.ppm): the margins have no PPU picture
     * to compare with, but a still of them, unlike a screen capture, is not torn by motion. */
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
                memcpy(wide + (size_t)y * w, canvas + (size_t)(y0 + y) * CANVAS_W + x0, (size_t)w * sizeof(uint32_t));
            char path[160];
            snprintf(path, sizeof(path), "%.*s-wide.ppm", (int)(strlen(sShotPath) - 4), sShotPath);
            Trace_WritePpmSized(path, wide, w, h);
            free(wide);
        }
    }
}

void Port_GpuRenderer_DumpAtlas(const char* ppmPath, const char* csvPath) {
    FILE* f = fopen(ppmPath, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", ATLAS_W, ATLAS_H);
        const uint16_t* px = (const uint16_t*)sAtlas.mem.cpu;
        for (int i = 0; i < ATLAS_W * ATLAS_H; ++i) {
            const unsigned t = px[i];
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

#endif /* __vita__ */
