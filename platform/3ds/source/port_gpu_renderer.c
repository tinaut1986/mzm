/*
 * The 3DS backend of the GPU renderer: draws, with citro2d/citro3d, what the
 * common half (port/gpu/port_gpu_collect.c, see docs/gpu-renderer-common.md)
 * collected for the frame. What follows is the renderer's original
 * description, which still holds for the two halves together.
 *
 * Native GPU (PICA200) tile/sprite compositor for GBA mode 0 (all-tiled,
 * no affine BG). Replaces the CPU-side per-pixel scanline renderer
 * (port/ppu/src/mode1.c, still the correctness-verified fallback) for the
 * common case, to free the ARM11 for game logic/audio instead of spending
 * ~18-20ms/frame decoding+compositing pixels in software (see the PERF log
 * instrumentation in port_ppu_mzm.c that measured this).
 *
 * Deliberately narrow scope for this first cut -- see
 * Port_GpuRenderer_CanRenderFrame() for the exact eligibility gate. Anything
 * outside it (affine BG2, alpha blending, windows, mosaic, affine OBJ) falls
 * back to the CPU renderer for that frame rather than drawing it wrong.
 * Correctness over coverage: a frame that silently falls back is fine, a
 * frame that renders with the wrong palette bank or wrong sprite size is not.
 */
#include "port_gpu_renderer.h"
#include "port_stereo_depth.h"
#include "port_cutscene_depth.h"
#include "port_affine_subtile.h"   /* shared with tools/affine_probe */
#include "port_layer_fixes.h"
#include "port_sprite_depth_oam.h"
#include "port_haze.h"
#include "port_gba_bezel.h"
#include "port_wide_view.h"
#include "port_scene_pictures.h"
#include "port_scene_sprites.h"
#include "platform_gpu_3ds.h"
#include "port_debug_tools.h" /* PORT_DEBUG_TOOLS_ACTIVE */

#include <3ds.h>
#include <citro2d.h>
#include <citro3d.h>
#include "tilequad_shbin.h" /* generated from source/tilequad.v.pica */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "port_gpu_types.h"
#include "port_gpu_internal.h"
#include "port_gpu_platform.h"

/* The collect half names textures and sub-rectangles with the neutral types
 * of port_gpu_types.h (docs/gpu-renderer-common.md); here they are citro2d's.
 * A PortGpuTex is a C3D_Tex, and a PortGpuSubtex has its v measured from the
 * top row, where the PICA200's texture origin is the bottom row. */
#define GPU_TEX(c3dTex) ((const PortGpuTex*)(c3dTex))
static inline C3D_Tex* GpuTexC3D(const PortGpuTex* tex) { return (C3D_Tex*)tex; }
static inline Tex3DS_SubTexture GpuSubtexC3D(const PortGpuSubtex* s) {
    return (Tex3DS_SubTexture){ .width = s->width, .height = s->height,
                                .left = s->u0, .top = 1.0f - s->v0,
                                .right = s->u1, .bottom = 1.0f - s->v1 };
}
/* The C2D_Image for a neutral image; `scratch` holds its subtexture. */
static inline C2D_Image GpuImageC2D(PortGpuImage img, Tex3DS_SubTexture* scratch) {
    *scratch = GpuSubtexC3D(img.subtex);
    return (C2D_Image){ .tex = GpuTexC3D(img.tex), .subtex = scratch };
}

#ifdef PORT_DEBUG_TOOLS_ACTIVE
#include <stdio.h>
/* Route every diagnostic line in this file through the GPU log stream: it is
 * buffered (per-frame path, not a boot/hang checkpoint -- see
 * port_debug_log.h, and section 16 of
 * docs/3ds-port-gpu-renderer-status-2026-08-20.md for why the unbuffered
 * fopen/fwrite/fclose cost mattered) AND it only writes when DEBUG ->
 * HERRAMIENTAS -> LOG mode is ALL or GPU, so a session chasing e.g. PBFLASH
 * is not drowned by audio/perf lines. */
#include "port_debug_log.h"
#define Port_DebugLog Port_DebugLog_Gpu
#endif

/* The atlas (and the affine BG2 texture) are GPU_RGBA5551, packed by
 * Bgr555ToRgba5551 in the order the PICA200 reads that format, so they sample
 * straight: colour and alpha pass through from texture 0. (They used to be
 * RGBA8 with the channels in reverse byte order, which took a three-stage
 * TEV to put back together.) Index-0 palette entries carry alpha 0 and are
 * dropped by the alpha test. */
static void ConfigureAtlasTextureEnv(void) {
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
}

/* Debug: flat-colour every layer/sprite by its stereo tier (see sDepthTint /
 * Port_GpuRenderer_SetDepthTint). RGB comes straight from the TEV constant,
 * which the draw loop sets per tier; alpha still comes from the source so a
 * layer keeps its silhouette and transparent pixels are AlphaTest'd away.
 * Both sources now carry straight alpha (the atlas is RGBA5551); the two
 * functions stay separate so the draw loop's per-source switch is unchanged. */
static void ConfigureDepthTintAtlasTexEnv(void) {
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_TEXTURE0, GPU_TEXTURE0);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
    C3D_TexEnvColor(env, C2D_Color32(255, 0, 255, 255)); /* draw loop overrides per tier */
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
}
static void ConfigureDepthTintPlainTexEnv(void) {
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_TEXTURE0, GPU_TEXTURE0);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
    C3D_TexEnvColor(env, C2D_Color32(255, 0, 255, 255));
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
}

/* Tier -> flat colour, same palette as the layer workbench's TIER_MARKER_COLOR
 * (tools/layer-workbench/index.html) so the on-device view and the PC tool
 * read alike. Index by PORT_TIER_* (port_stereo_depth.h). Literal ABGR8888
 * (0xAABBGGRR) since C2D_Color32 is a function, not constant-foldable here. */
static const u32 kDepthTintColor[PORT_TIER_COUNT] = {
    0xffd68f5bu, /* 0 BG_FAR     #5b8fd6 */
    0xff52ae6fu, /* 1 BG_MID     #6fae52 */
    0xff3ba1e9u, /* 2 BG_PLAY    #e9a13b */
    0xff4f4fd2u, /* 3 BG_OVERLAY #d24f4f */
    0xfff2f2f2u, /* 4 OBJ_P1     #f2f2f2 */
    0xffd66fb0u, /* 5 OBJ_HUD    #b06fd6 */
    0xffc7c74fu, /* 6 OBJ_MAP    #4fc7c7 */
};

/* Plain pass-through texenv: output = texture0, verbatim, single stage.
 * Used by the issue #29 strip blit. sHazeTex is a GPU render target: the
 * rasterizer writes GPU_RGBA8 in the byte order that re-samples straight
 * (the RGBA5551 atlas now samples straight too -- see
 * ConfigureAtlasTextureEnv, which is the same pass-through). */
static void ConfigurePlainTextureEnv(void) {
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
}

/* ---- Batched quads -------------------------------------------------------
 * The scene's items used to go through C2D_DrawImage one by one, which works
 * out rotation, per-corner tints and texture state for every call: measured
 * on an Old 3DS at ~6 us a quad, 5-8 ms a frame in WIDE. The items need none
 * of that -- straight quads (or plainly rotated ones), no tint, a texenv set
 * by the caller -- so they are written here as four vertices each into one
 * buffer and drawn with a minimal shader (tilequad.v.pica), one draw call per
 * run of the same texture / blend / texenv state.
 *
 * Mirrors C2D_DrawImage's geometry exactly (see BatchQuad) so nothing moves.
 * Used only for the main item loop; everything else keeps using citro2d, and
 * BatchEnd hands the GPU state back to it with C2D_Prepare. */
/* tier: the item's stereo tier, which picks this eye's horizontal offset
 * from the shader's tierOffset[] (BATCH_TIER_NONE: no offset). */
typedef struct { float x, y, u, v, tier; } BatchVertex;
enum { BATCH_TIERS = 8, BATCH_TIER_NONE = BATCH_TIERS - 1 };
enum { BATCH_MAX_QUADS = 12288 }; /* both eyes of a full item table */
static BatchVertex* sBatchVerts;  /* linear, 4 per quad, rewritten every frame */
static u16* sBatchIndices;        /* linear, 6 per quad, fixed */
static DVLB_s* sBatchDvlb;
static shaderProgram_s sBatchProgram;
static int sBatchProjectionLoc;
static int sBatchTierOffsetLoc;
/* Device px added to x per tier, for the eye being drawn; zero for targets
 * that are not an eye. Uploaded with the projection (citro2d's shader uses
 * the same uniform registers). */
static float sBatchTierOffset[BATCH_TIERS];
static C3D_AttrInfo sBatchAttr;
static C3D_BufInfo sBatchBuf;
static bool sBatchReady;
static int sBatchUsed;            /* quads written this frame */
/* Replaying: BatchQuad only advances over quads an earlier pass wrote (the
 * second eye re-issuing the first eye's quads, see the eye loop). */
static bool sBatchReplay;
static int sBatchDrawn;           /* quads already submitted */
static const PortGpuTex* sBatchTex;

static bool BatchInit(void) {
    sBatchVerts = (BatchVertex*)linearAlloc(BATCH_MAX_QUADS * 4 * sizeof(BatchVertex));
    sBatchIndices = (u16*)linearAlloc(BATCH_MAX_QUADS * 6 * sizeof(u16));
    if (!sBatchVerts || !sBatchIndices) return false;
    for (int q = 0; q < BATCH_MAX_QUADS; ++q) {
        u16* i = sBatchIndices + q * 6;
        const u16 v = (u16)(q * 4);
        i[0] = v; i[1] = (u16)(v + 1); i[2] = (u16)(v + 2);
        i[3] = v; i[4] = (u16)(v + 2); i[5] = (u16)(v + 3);
    }
    GSPGPU_FlushDataCache(sBatchIndices, BATCH_MAX_QUADS * 6 * sizeof(u16));

    sBatchDvlb = DVLB_ParseFile((u32*)tilequad_shbin, tilequad_shbin_size);
    if (!sBatchDvlb) return false;
    shaderProgramInit(&sBatchProgram);
    shaderProgramSetVsh(&sBatchProgram, &sBatchDvlb->DVLE[0]);
    sBatchProjectionLoc = shaderInstanceGetUniformLocation(sBatchProgram.vertexShader, "projection");
    sBatchTierOffsetLoc = shaderInstanceGetUniformLocation(sBatchProgram.vertexShader, "tierOffset");
    if (sBatchProjectionLoc < 0 || sBatchTierOffsetLoc < 0) return false;

    AttrInfo_Init(&sBatchAttr);
    AttrInfo_AddLoader(&sBatchAttr, 0, GPU_FLOAT, 2); /* v0: position */
    AttrInfo_AddLoader(&sBatchAttr, 1, GPU_FLOAT, 2); /* v1: texcoord */
    AttrInfo_AddLoader(&sBatchAttr, 2, GPU_FLOAT, 1); /* v2: tier */
    BufInfo_Init(&sBatchBuf);
    BufInfo_Add(&sBatchBuf, sBatchVerts, sizeof(BatchVertex), 3, 0x210);
    return true;
}

/* Start of a frame's drawing: the GPU has finished the previous frame
 * (C3D_FrameBegin waited for it), so the vertex buffer is free to reuse. */
static void BatchNewFrame(void) {
    sBatchUsed = 0;
    sBatchDrawn = 0;
}

/* Switch the GPU over from citro2d to the batch for a run of quads drawn
 * into the target the current scene is on: a width x height target, tilted
 * for a screen (stored rotated) -- the same projection citro2d builds. */
static void BatchBeginTarget(float width, float height, bool tilt) {
    C2D_Flush();
    C3D_BindProgram(&sBatchProgram);
    C3D_SetAttrInfo(&sBatchAttr);
    C3D_SetBufInfo(&sBatchBuf);
    C3D_Mtx projection;
    if (tilt) Mtx_OrthoTilt(&projection, 0.0f, width, height, 0.0f, 1.0f, -1.0f, true);
    else Mtx_Ortho(&projection, 0.0f, width, height, 0.0f, 1.0f, -1.0f, true);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, sBatchProjectionLoc, &projection);
    for (int t = 0; t < BATCH_TIERS; ++t)
        C3D_FVUnifSet(GPU_VERTEX_SHADER, sBatchTierOffsetLoc + t, sBatchTierOffset[t], 0.0f, 0.0f, 0.0f);
    C3D_CullFace(GPU_CULL_NONE);
    sBatchTex = NULL;
    sBatchDrawn = sBatchUsed;
}

/* The per-tier offsets the next BatchBeginTarget uploads; NULL for none. */
static void BatchSetTierOffsets(const float* offsets) {
    for (int t = 0; t < BATCH_TIERS; ++t) sBatchTierOffset[t] = offsets ? offsets[t] : 0.0f;
}

/* The top screen, 400x240. */
static void BatchBegin(void) {
    BatchBeginTarget(400.0f, 240.0f, true);
}

/* Submit the quads written since the last flush. Call before any GPU state
 * change (blend, texenv) so the change applies to the right quads. */
static void BatchFlush(void) {
    if (sBatchUsed > sBatchDrawn) {
        C3D_DrawElements(GPU_TRIANGLES, (sBatchUsed - sBatchDrawn) * 6, C3D_UNSIGNED_SHORT,
                         sBatchIndices + sBatchDrawn * 6);
        sBatchDrawn = sBatchUsed;
    }
}

/* One item, with C2D_DrawImage's own geometry: the rectangle offset by
 * -center, rotated by angle about the origin, then moved to pos; texture
 * corners from the (non-rotated) subtexture. `tier` picks the eye offset
 * (BATCH_TIER_NONE for none). False when the buffer is full. While
 * replaying, p and st are not read (NULL is fine): the quad is already
 * there. */
static bool BatchQuad(const PortGpuTex* tex, const PortGpuSubtex* st, const C2D_DrawParams* p, int tier) {
    if (sBatchUsed >= BATCH_MAX_QUADS) return false;
    if (tex != sBatchTex) {
        BatchFlush();
        C3D_TexBind(0, GpuTexC3D(tex));
        sBatchTex = tex;
    }
    if (sBatchReplay) {
        ++sBatchUsed;
        return true;
    }
    const float x0 = -p->center.x, y0 = -p->center.y;
    const float x1 = x0 + p->pos.w, y1 = y0 + p->pos.h;
    float px[4] = { x0, x0, x1, x1 }; /* TL, BL, BR, TR */
    float py[4] = { y0, y1, y1, y0 };
    if (p->angle != 0.0f) {
        const float s = sinf(p->angle), c = cosf(p->angle);
        for (int k = 0; k < 4; ++k) {
            const float rx = px[k] * c - py[k] * s;
            const float ry = py[k] * c + px[k] * s;
            px[k] = rx;
            py[k] = ry;
        }
    }
    BatchVertex* v = sBatchVerts + sBatchUsed * 4;
    const float t = (float)tier;
    const float top = 1.0f - st->v0, bottom = 1.0f - st->v1; /* the PICA200's v runs up */
    v[0] = (BatchVertex){ p->pos.x + px[0], p->pos.y + py[0], st->u0, top, t };
    v[1] = (BatchVertex){ p->pos.x + px[1], p->pos.y + py[1], st->u0, bottom, t };
    v[2] = (BatchVertex){ p->pos.x + px[2], p->pos.y + py[2], st->u1, bottom, t };
    v[3] = (BatchVertex){ p->pos.x + px[3], p->pos.y + py[3], st->u1, top, t };
    ++sBatchUsed;
    return true;
}

/* Back to citro2d for whatever the scene draws next. C2D_Prepare rebinds its
 * shader and buffers and resets texenv and depth test; the depth test is put
 * back the way the eye pass runs (off). */
static void BatchEnd(void) {
    BatchFlush();
    C2D_Prepare();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
}

/* The CPU wrote this frame's vertices through the data cache; the GPU reads
 * memory. Once, after the last eye. */
static void BatchFrameDone(void) {
    if (sBatchUsed > 0)
        GSPGPU_FlushDataCache(sBatchVerts, (u32)sBatchUsed * 4u * sizeof(BatchVertex));
}

static C3D_Tex sAtlasTexture;
/* Double-buffered: frame N renders BG3 into sHaze*[N&1^...] and the eye
 * passes SAMPLE the other buffer -- the one rendered last frame, so a full
 * C3D_FrameEnd/FrameBegin has flushed it and both eyes see identical,
 * complete data (an in-frame render-to-texture then sample raced the GPU
 * write: one eye got 8x8-block garbage). sHazeCur = buffer the eyes read
 * this frame; the offscreen pass writes sHazeCur^1, then sHazeCur flips at
 * end of frame. */
static C3D_Tex sHazeTex[2];
static C3D_RenderTarget *sHazeRT[2];
bool sHazeRtReady;
static int sHazeCur;
static bool sHazeBufReady[2];
static C3D_Tex  sAffineBg2Tex;
bool     sAffineBg2TexReady;
static int16_t sHazeBakedRowDelta[2][HAZE_RT_H]; /* per-line shift baked with each buffer */
/* Geometry each buffer was baked with: rows used, and the WIDE margins the
 * bake extends past the GBA frame (0 on a plain frame). The ripple and the
 * blit read these, not the current frame's, because they draw the buffer
 * baked LAST frame. */
static int sHazeBakedRows[2];
static int sHazeBakedMarginX[2], sHazeBakedMarginY[2];
static Tex3DS_SubTexture sHazeStripSubtex; /* mutated per strip by HazeBlitStrips */

/* ---- Haze mode 3: ripple once into a target, blit one quad per eye ------
 *
 * The per-scanline blit is 6 ms of the frame -- measured 2026-09-05 by
 * splitting the pass three ways: composing the 640-660 tiles is only 1,27 ms
 * of it, and the rest is the 160 strips, drawn TWICE because each eye blits
 * them itself.
 *
 * So do the ripple once, offscreen, and give each eye a single quad. Two
 * things get smaller at once: the strip count halves (160 per frame instead
 * of 160 per eye), and each strip shrinks from 240x1 GBA pixels scaled onto
 * the screen (360x1,5 at 3:2) to 240x1 in a 256x256 target.
 *
 * Written and sampled in the same frame, so it needs C3D_FrameSplit -- the
 * double-buffering trick the compose uses is not available here without
 * putting the ripple a frame behind the scene it belongs to. That sync is
 * the risk in this change, and the reason it is a MODE rather than the
 * default: if the split costs more than the strips saved, the numbers will
 * say so. */
static C3D_Tex sHazeRippleTex;
static C3D_RenderTarget* sHazeRippleRT;
bool sHazeRippleReady;
static Tex3DS_SubTexture sHazeRippleSubtex;
static C3D_Tex sLmTex[4];
static C3D_RenderTarget* sLmRT[4];
bool sLmReady[4];

static void LayerMapInit(void) {
    for (int i = 0; i < 4; ++i) {
        sLmReady[i] = false;
        if (!C3D_TexInitVRAM(&sLmTex[i], LM_W, LM_H, GPU_RGBA5551)) continue;
        C3D_TexSetFilter(&sLmTex[i], GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&sLmTex[i], GPU_REPEAT, GPU_REPEAT);
        sLmRT[i] = C3D_RenderTargetCreateFromTex(&sLmTex[i], GPU_TEXFACE_2D, 0, -1);
        if (!sLmRT[i]) { C3D_TexDelete(&sLmTex[i]); continue; }
        sLmReady[i] = true; /* cells start at stamp 0: older than any state */
    }
}


/* Debug aid: flat-colour every drawn layer and sprite by its resolved stereo
 * tier (kDepthTintColor), so on a fast cutscene you can see at a glance which
 * plane each layer landed on. Only the main draw loop honours it; the
 * outside-border HUD pass is left readable. Costs one bool test when off, and
 * needs no cache reset -- it swaps the texenv, it never touches atlas texels. */
static bool sDepthTint = false;
void Port_GpuRenderer_SetDepthTint(bool on) { sDepthTint = on; }
bool Port_GpuRenderer_DepthTintEnabled(void) { return sDepthTint; }

/* Cache-maintenance for CPU-written texture memory (see
 * Port_GpuRenderer_Init's comment on why sAtlasTexture is CPU-writable
 * linear memory now). svcFlushProcessDataCache is a KERNEL SYSCALL --
 * costs at most a few microseconds for a region this size -- unlike
 * GSPGPU_FlushDataCache, which despite the similar name is an IPC call to
 * the gsp::Gpu *service process* (it returns a Result, ctrulib's
 * convention for service calls): a real round trip through another
 * process, which is what turned out to still cost ~18-30ms/frame on
 * hardware even after removing the actual C3D_SyncDisplayTransfer -- the
 * exact same class of cost this whole change was meant to eliminate,
 * just hiding behind a deceptively similar-sounding function name.
 * citro3d's own C3D_TexFlush() (which this could have called instead)
 * wraps this same syscall but only flushes a whole texture at once; this
 * wrapper keeps the dirty-row-range granularity from sDirtyRowMask. */
static inline void FlushAtlasRange(void* addr, size_t size) {
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)addr, (u32)size);
}

bool Port_GpuRenderer_Init(void) {
    if (sInitialized) return true;

    /* C3D_TexInit (NOT C3D_TexInitVRAM) -- allocates the texture's backing
     * store in regular linear (FCRAM) memory via linearAlloc internally,
     * which the CPU can write directly. Deliberate: see
     * DecodeTileIntoSlot's comment for why this lets tile decoding skip
     * C3D_SyncDisplayTransfer (the GX/GSP-IPC-bound blocking call that
     * measured as ~19-20ms/frame on real hardware, dominating collectMs,
     * independent of how little data actually changed -- see
     * docs/3ds-port-gpu-renderer-status-2026-08-20.md section 14)
     * entirely, in favor of writing already-swizzled pixels straight into
     * the texture and a plain cache-maintenance syscall (see
     * FlushAtlasRange below) -- no GSP IPC round trip. No separate
     * CPU-side staging buffer needed either -- sAtlasTexture.data itself
     * is written directly now. VRAM-backed textures trade this
     * CPU-writability for a separate memory bus (less FCRAM/GPU
     * contention), not worth it here given the transfer step's cost
     * dwarfed any bandwidth benefit. */
    /* RGBA5551: a GBA colour is 15 bits plus "transparent", so this holds
     * exactly what RGBA8 did at half the bytes -- and the GPU reads every
     * texel of every quad from here, in FCRAM. Measured on an Old 3DS, the
     * GPU's frame time tracks the pixels drawn (~94 ns each), i.e. it is
     * bound by these texture reads. */
    if (!C3D_TexInit(&sAtlasTexture, ATLAS_W, ATLAS_H, GPU_RGBA5551)) return false;
    memset(sAtlasTexture.data, 0, (size_t)ATLAS_W * ATLAS_H * sizeof(AtlasTexel));
    FlushAtlasRange(sAtlasTexture.data, (size_t)ATLAS_W * ATLAS_H * sizeof(AtlasTexel));
    C3D_TexSetFilter(&sAtlasTexture, GPU_NEAREST, GPU_NEAREST);

    /* Affine BG2 compose target -- CPU-written like the atlas (not a GPU
     * render target), so C3D_TexInit, not VRAM. Non-fatal on failure:
     * DetectAffineBg2 checks sAffineBg2TexReady and the scene just keeps
     * falling back to the CPU renderer. */
    sAffineBg2TexReady = false;
    if (C3D_TexInit(&sAffineBg2Tex, AFF_BG2_DIM, AFF_BG2_DIM, GPU_RGBA5551)) {
        memset(sAffineBg2Tex.data, 0, (size_t)AFF_BG2_DIM * AFF_BG2_DIM * sizeof(AtlasTexel));
        FlushAtlasRange(sAffineBg2Tex.data, (size_t)AFF_BG2_DIM * AFF_BG2_DIM * sizeof(AtlasTexel));
        C3D_TexSetFilter(&sAffineBg2Tex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&sAffineBg2Tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        sAffineBg2TexReady = true;
    }

    /* Offscreen BG3 target for the issue #29 per-scanline ripple. VRAM-backed
     * (it is a GPU render target, never CPU-written). Non-fatal on failure --
     * sHazeRtReady stays false and haze rooms just render BG3 flat. */
    sHazeRtReady = true;
    for (int b = 0; b < 2; ++b) {
        if (!C3D_TexInitVRAM(&sHazeTex[b], HAZE_RT_W, HAZE_RT_H, GPU_RGBA8)) { sHazeRtReady = false; break; }
        C3D_TexSetFilter(&sHazeTex[b], GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&sHazeTex[b], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        sHazeRT[b] = C3D_RenderTargetCreateFromTex(&sHazeTex[b], GPU_TEXFACE_2D, 0, -1);
        if (!sHazeRT[b]) { C3D_TexDelete(&sHazeTex[b]); sHazeRtReady = false; break; }
    }

    /* The rippled target -- see sHazeRippleTex. Optional: without it BG3 is
     * baked per tile and blitted a scanline strip at a time. */
    sHazeRippleReady = false;
    if (C3D_TexInitVRAM(&sHazeRippleTex, HAZE_RT_W, HAZE_RT_H, GPU_RGBA8)) {
        C3D_TexSetFilter(&sHazeRippleTex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&sHazeRippleTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        sHazeRippleRT = C3D_RenderTargetCreateFromTex(&sHazeRippleTex, GPU_TEXFACE_2D, 0, -1);
        if (sHazeRippleRT) sHazeRippleReady = true;
        else C3D_TexDelete(&sHazeRippleTex);
    }

    /* One wrapping target per BG layer. Not fatal if one fails: that layer
     * falls back to the per-tile pass. */
    LayerMapInit();

    gPortGpuAtlasTex = GPU_TEX(&sAtlasTexture);
    gPortGpuAffineBg2Tex = GPU_TEX(&sAffineBg2Tex);
    for (int i = 0; i < 4; ++i) gPortGpuLayerTex[i] = GPU_TEX(&sLmTex[i]);
    PortGpuCollect_Init();
    /* Not fatal: without it the items go through citro2d as before. */
    sBatchReady = BatchInit();

    {
        char msg[96];
        snprintf(msg, sizeof(msg), "GPU renderer init: haze=%d ripple=%d layermaps=%d%d%d%d batch=%d vramFree=%luKB",
                 (int)sHazeRtReady, (int)sHazeRippleReady, (int)sLmReady[0], (int)sLmReady[1],
                 (int)sLmReady[2], (int)sLmReady[3], (int)sBatchReady,
                 (unsigned long)(vramSpaceFree() / 1024u));
        Port_DebugLog_Note(msg);
    }

    sInitialized = true;
    return true;
}

void Port_GpuRenderer_Shutdown(void) {
    if (!sInitialized) return;
    C3D_TexDelete(&sAtlasTexture); /* also frees the linearAlloc'd backing store */
    if (sAffineBg2TexReady) { C3D_TexDelete(&sAffineBg2Tex); sAffineBg2TexReady = false; }
    if (sHazeRtReady) {
        for (int b = 0; b < 2; ++b) {
            C3D_RenderTargetDelete(sHazeRT[b]);
            C3D_TexDelete(&sHazeTex[b]);
            sHazeRT[b] = NULL;
        }
        sHazeRtReady = false;
    }
    sInitialized = false;
    sGpuRendererActive = false;
}

/* The GBA backdrop (BG palette entry 0) as a C2D clear colour. C2D_Color32
 * takes r,g,b,a as arguments, so unlike Bgr555ToRgba5551 -- which packs bits
 * for the atlas texture's own layout -- the channels go in straight. Same
 * 5->8 bit expansion, so a backdrop-coloured clear and a backdrop-coloured
 * tile match to the byte. */
static inline u32 BackdropClearColor(void) {
    const uint16_t color = (uint16_t)(gBgPltt[0] | ((uint16_t)gBgPltt[1] << 8));
    u32 r = color & 0x1Fu, g = (color >> 5) & 0x1Fu, b = (color >> 10) & 0x1Fu;
    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return C2D_Color32((u8)r, (u8)g, (u8)b, 255);
}

/* out = texture * A + B on RGB, alpha passed through (the alpha test still
 * drops index 0): the item's fades, palette fade first, then BLDY -- the
 * GBA's order (the palette is looked up, then the blend unit applies BLDY).
 * GBATEK: brighten I + (31 - I) * EVY / 16, darken I - I * EVY / 16. */
static void ConfigureFxTextureEnv(int fx) {
    float a = 1.0f, b = 0.0f;
    if (fx & ITEM_FX_PALFADE) {
        a = sPalFadeA;
        b = sPalFadeB;
    }
    if ((fx & ITEM_FX_BRIGHT) && (sBldEffect == 2 || sBldEffect == 3)) {
        const float e = (float)sBldEvy / 16.0f;
        a *= 1.0f - e;
        b = b * (1.0f - e) + (sBldEffect == 2 ? e : 0.0f);
    }
    const u8 a8 = (u8)(a * 255.0f + 0.5f), b8 = (u8)(b * 255.0f + 0.5f);
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
    C3D_TexEnvColor(env, C2D_Color32(a8, a8, a8, 255));
    env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env); /* previous, replace */
    if (b8 != 0) {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
        C3D_TexEnvColor(env, C2D_Color32(b8, b8, b8, 255));
    }
    C3D_TexEnvInit(C3D_GetTexEnv(2));
}

/* PICA200 8x8-texel tile swizzle (Z-order/Morton within the tile) -- the
 * exact per-texel reordering that GX_TRANSFER_OUT_TILED(1) used to apply
 * for us when tile pixels were decoded into a plain linear staging buffer
 * and then handed to C3D_SyncDisplayTransfer. Now that DecodeTileIntoSlot
 * writes straight into the (CPU-writable, see Port_GpuRenderer_Init)
 * texture memory, this table does that reordering by hand instead, so the
 * GX transfer step (and its ~19-20ms/frame blocking cost, independent of
 * how little data changed -- see
 * docs/3ds-port-gpu-renderer-status-2026-08-20.md section 14) isn't
 * needed at all. Standard table, widely reproduced across 3DS homebuild
 * texture tooling for exactly this format. */
static const uint8_t kSwizzleLUT[64] = {
    0,  1,  4,  5, 16, 17, 20, 21,
    2,  3,  6,  7, 18, 19, 22, 23,
    8,  9, 12, 13, 24, 25, 28, 29,
    10, 11, 14, 15, 26, 27, 30, 31,
    32, 33, 36, 37, 48, 49, 52, 53,
    34, 35, 38, 39, 50, 51, 54, 55,
    40, 41, 44, 45, 56, 57, 60, 61,
    42, 43, 46, 47, 58, 59, 62, 63,
};

/* CPU-decode the 256x256 8bpp affine tilemap (32x32 tiles, 1 index byte per
 * tile) into sAffineBg2Tex, swizzled, same colour path as the atlas. */
static void ComposeAffineBg2(void) {
    extern uint8_t gVram[];
    const uint16_t* pal = (const uint16_t*)gBgPltt;      /* 256 entries (8bpp) */
    const uint8_t* map  = gVram + sAffineBg2ScreenBase;   /* 32*32 index bytes */
    const uint8_t* chr  = gVram + sAffineBg2CharBase;
    AtlasTexel* dst = (AtlasTexel*)sAffineBg2Tex.data;
    for (int cy = 0; cy < 32; ++cy) {
        for (int cx = 0; cx < 32; ++cx) {
            const uint8_t* g = chr + (uint32_t)map[cy * 32 + cx] * 64u;
            int bx = cx * 8, by = cy * 8;
            for (int py = 0; py < 8; ++py) {
                for (int px = 0; px < 8; ++px) {
                    uint8_t idx = g[py * 8 + px];
                    int tx = bx + px, ty = by + py;
                    u32 tile = (uint32_t)(ty / 8) * (AFF_BG2_DIM / 8) + (uint32_t)(tx / 8);
                    dst[tile * 64u + kSwizzleLUT[(ty % 8) * 8 + (tx % 8)]] =
                        Bgr555ToRgba5551(pal[idx], idx == 0);
                }
            }
        }
    }
    FlushAtlasRange(sAffineBg2Tex.data, (size_t)AFF_BG2_DIM * AFF_BG2_DIM * sizeof(AtlasTexel));
}

/* Issue #29: draw the baked BG3 offscreen texture to `target` as 160
 * one-scanline horizontal strips, strip y sampled at U offset rowDelta[y]
 * (already relative to the scroll baked into the texture) so each line
 * scrolls independently -- the wobble the HBlank DMA produces on hardware.
 * Called first in the per-eye pass
 * (BG3 is backmost), opaque. */
/* Mode 3: the same 160 strips, but into a 256x256 target at 1:1 instead of
 * onto the screen at display scale, once per frame instead of once per eye.
 * The eyes then each draw HazeBlitRippled's single quad. */
static void HazeRippleIntoTarget(int buf) {
    const int16_t* rowDelta = sHazeBakedRowDelta[buf];
    const int rows = sHazeBakedRows[buf];
    const float width = 240.0f + 2.0f * (float)sHazeBakedMarginX[buf];

    C2D_SceneBegin(sHazeRippleRT);
    C3D_RenderTargetClear(sHazeRippleRT, C3D_CLEAR_COLOR, 0, 0);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    ConfigurePlainTextureEnv();

    C2D_Image img = { &sHazeTex[buf], &sHazeStripSubtex };
    bool reasserted = false;
    for (int y = 0; y < rows; ++y) {
        int delta = (int)rowDelta[y];
        if (delta < -HAZE_MARGIN) delta = -HAZE_MARGIN;
        else if (delta > HAZE_MARGIN) delta = HAZE_MARGIN;

        sHazeStripSubtex.width = (u16)width;
        sHazeStripSubtex.height = 1;
        sHazeStripSubtex.left = (float)(HAZE_MARGIN + delta) / (float)HAZE_RT_W;
        sHazeStripSubtex.right = ((float)(HAZE_MARGIN + delta) + width) / (float)HAZE_RT_W;
        sHazeStripSubtex.top = 1.0f - (float)y / (float)HAZE_RT_H;
        sHazeStripSubtex.bottom = 1.0f - (float)(y + 1) / (float)HAZE_RT_H;
        C2D_DrawParams p = { { 0.0f, (float)y, width, 1.0f }, { 0.0f, 0.0f }, 0.0f, 0.0f };
        C2D_DrawImage(img, &p, NULL);
        if (!reasserted) { ConfigurePlainTextureEnv(); reasserted = true; }
    }
    C2D_Flush();
}

/* HazeRippleIntoTarget, reading BG3 from its layer map (see sHazeFromMap):
 * the strips sample the wrapping map at the layer's own position, this
 * frame's scroll and wave. Leaves the geometry in buffer `buf`'s slot, which
 * is what HazeBlitRippled reads. */
static void HazeRippleFromMap(int buf) {
    memcpy(sHazeBakedRowDelta[buf], sHazeRowDelta, sizeof(sHazeBakedRowDelta[buf]));
    sHazeBakedRows[buf] = sHazeRows;
    sHazeBakedMarginX[buf] = sHazeMarginX;
    sHazeBakedMarginY[buf] = sHazeMarginY;
    sHazeBufReady[buf] = true;

    const int rows = sHazeRows;
    const float width = 240.0f + 2.0f * (float)sHazeMarginX;
    C2D_SceneBegin(sHazeRippleRT);
    C3D_RenderTargetClear(sHazeRippleRT, C3D_CLEAR_COLOR, 0, 0);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    ConfigurePlainTextureEnv();

    C2D_Image img = { &sLmTex[3], &sHazeStripSubtex };
    bool reasserted = false;
    for (int y = 0; y < rows; ++y) {
        int delta = (int)sHazeRowDelta[y];
        if (delta < -HAZE_MARGIN) delta = -HAZE_MARGIN;
        else if (delta > HAZE_MARGIN) delta = HAZE_MARGIN;
        const float u = (float)(sHazeMapScrollX - sHazeMapEL + delta) / (float)LM_W;
        const float v = (float)(sHazeMapScrollY - sHazeMapET + y) / (float)LM_H;
        sHazeStripSubtex.width = (u16)width;
        sHazeStripSubtex.height = 1;
        sHazeStripSubtex.left = u;
        sHazeStripSubtex.right = u + width / (float)LM_W;
        sHazeStripSubtex.top = 1.0f - v;
        sHazeStripSubtex.bottom = 1.0f - v - 1.0f / (float)LM_H;
        C2D_DrawParams p = { { 0.0f, (float)y, width, 1.0f }, { 0.0f, 0.0f }, 0.0f, 0.0f };
        C2D_DrawImage(img, &p, NULL);
        if (!reasserted) { ConfigurePlainTextureEnv(); reasserted = true; }
    }
    C2D_Flush();
}

/* Texenv for putting the rippled BG3 on screen: plain, or with the frame's
 * brighten/darken when BG3 is its first target. The BG3 bake and the layer
 * map both hold BG3 unfaded, so this is the only place a fade reaches it
 * (before, a haze room's BG3 stayed at full brightness through one). */
static void ConfigureHazeBlitTextureEnv(void) {
    if ((sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, 3)) ConfigureFxTextureEnv(ITEM_FX_BRIGHT);
    else ConfigurePlainTextureEnv();
}

/* Mode 3's per-eye half: one quad. Same shifted-full-span UV convention as
 * everything else that samples a target (see ATLAS_UV_TIE_SHIFT). baseX/Y is
 * the GBA frame's top-left; a WIDE bake reaches its margin past it. */
static void HazeBlitRippled(int buf, float baseX, float baseY, float scaleX, float scaleY) {
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    ConfigureHazeBlitTextureEnv();
    const float width = 240.0f + 2.0f * (float)sHazeBakedMarginX[buf];
    const float height = (float)sHazeBakedRows[buf];
    const float sh = ATLAS_UV_TIE_SHIFT;
    sHazeRippleSubtex = (Tex3DS_SubTexture){
        .width = (u16)width, .height = (u16)height,
        .left = sh / (float)HAZE_RT_W,
        .top = 1.0f - sh / (float)HAZE_RT_H,
        .right = (width + sh) / (float)HAZE_RT_W,
        .bottom = 1.0f - (height + sh) / (float)HAZE_RT_H,
    };
    C2D_Image img = { &sHazeRippleTex, &sHazeRippleSubtex };
    C2D_DrawParams p = { { baseX - (float)sHazeBakedMarginX[buf] * scaleX,
                           baseY - (float)sHazeBakedMarginY[buf] * scaleY,
                           width * scaleX, height * scaleY },
                         { 0.0f, 0.0f }, 0.5f, 0.0f };
    C2D_DrawImage(img, &p, NULL);
    ConfigureHazeBlitTextureEnv(); /* citro2d re-inits on a scene's first draw */
    C2D_Flush();
    ConfigureAtlasTextureEnv(); /* restore for the BG0-2 / OBJ pass that follows */
}

static void HazeBlitStrips(int buf, float baseX, float baseY, float scaleX, float scaleY) {
    const int16_t* rowDelta = sHazeBakedRowDelta[buf];
    const int rows = sHazeBakedRows[buf];
    const float width = 240.0f + 2.0f * (float)sHazeBakedMarginX[buf];
    baseX -= (float)sHazeBakedMarginX[buf] * scaleX;
    baseY -= (float)sHazeBakedMarginY[buf] * scaleY;

    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    ConfigureHazeBlitTextureEnv();

    C2D_Image img = { &sHazeTex[buf], &sHazeStripSubtex };
    bool reasserted = false;
    /* One quad per scanline. (Coalescing runs of equal shift was tried and
     * read as blocky "squares" instead of a wave -- a tall quad over a
     * multi-row V span sampled wrong with NEAREST; per-line is what looked
     * right in testing.) */
    for (int y = 0; y < rows; ++y) {
        int delta = (int)rowDelta[y];
        if (delta < -HAZE_MARGIN) delta = -HAZE_MARGIN;
        else if (delta > HAZE_MARGIN) delta = HAZE_MARGIN;

        float uL = (float)(HAZE_MARGIN + delta) / (float)HAZE_RT_W;
        float uR = ((float)(HAZE_MARGIN + delta) + width) / (float)HAZE_RT_W;
        float vT = (float)y / (float)HAZE_RT_H;
        float vB = (float)(y + 1) / (float)HAZE_RT_H;
        /* Non-rotated subtex; PICA texture origin is bottom-left, so the top
         * edge is the larger V. */
        sHazeStripSubtex.width = (u16)width;
        sHazeStripSubtex.height = 1;
        sHazeStripSubtex.left = uL;
        sHazeStripSubtex.right = uR;
        sHazeStripSubtex.top = 1.0f - vT;
        sHazeStripSubtex.bottom = 1.0f - vB;
        C2D_DrawParams p = {
            { baseX, baseY + (float)y * scaleY, width * scaleX, scaleY + 0.5f },
            { 0.0f, 0.0f }, 0.5f, 0.0f
        };
        C2D_DrawImage(img, &p, NULL);
        /* citro2d re-inits the texenv on the first C2D_DrawImage of a scene
         * (see the sDrawOrder loop's reassertedTexEnv workaround) -- undo
         * that stomp so the rest of the strips keep the plain env. */
        if (!reasserted) { ConfigureHazeBlitTextureEnv(); reasserted = true; }
    }
    C2D_Flush();
    ConfigureAtlasTextureEnv(); /* restore for the BG0-2 / OBJ pass that follows */
}

/* Builds this item's C2D_DrawParams. Non-affine items keep the original
 * top-left placement (center at the origin, no rotation); affine OBJ
 * subtiles (item->affine) are instead centered on their already-transformed
 * screen position (item->x/y, see CollectSprite) and rotated about their own
 * center by item->angle -- see DrawItem's comment for why x/y/w/h mean
 * different things depending on this flag. */
extern bool Port_Config_GetShowFps(void);
extern int Port_Config_Get3DSAspectRatio(void);
extern int Port_Config_Get3DSDisplayStyle(void);
extern bool Port_Config_GetHudOutside(void);
extern bool Port_Config_GetGbaBezel(void);
extern double Port_PPU_3DS_CurrentFps(void);

static inline C2D_DrawParams BuildDrawParams(const DrawItem* item, float screenBaseX, float screenBaseY, float eyeOffset, float scaleX, float scaleY, bool hudOutside) {
    C2D_DrawParams params;
    params.depth = (item->isHud && hudOutside) ? 0.7f : 0.5f;
    if (item->affine) {
        /* An affine sprite is drawn as one quad per 8x8 subtile, each centred
         * on its own matrix-transformed centre. Adjacent subtiles' centres
         * are exactly one subtile-span apart, but the origin snap below
         * rounds each one independently, so two neighbours can round apart by
         * up to a whole device pixel -- leaving a gap. With GPU_NEAREST and
         * an atlas slot that carries no apron, that gap shows straight
         * through as a transparent seam, and a scaled-up affine sprite reads
         * as a grid of detached squares (the "costuras" report).
         *
         * Fix: grow each subtile quad by kAffineBleed device px, but ONLY on
         * the edges that face another subtile of the same sprite
         * (item->affBleedEdges, set in CollectSprite). Those interior edges
         * then overlap their neighbour by ~2*kAffineBleed, covering the
         * <=1px rounding gap; the sprite's OUTER silhouette edges are not
         * grown, so it keeps its exact size and outline instead of gaining a
         * 1px smear of its own edge colour. The UV is unchanged, so a grown
         * edge just re-stretches this subtile's own outermost texels over ~1
         * extra px (invisible with nearest sampling) -- it never reaches into
         * an adjacent atlas tile. A 1x1 affine sprite has no interior edges
         * and is untouched. (The seamless answer is one quad for the whole
         * sprite off a scratch target -- see
         * docs/3ds-gpu-affine-bg-and-obj-seams-feasibility-2026-09-09.md.) */
        const float kAffineBleed = 1.0f;
        /* PortAffine_SubtileQuad does the pixel snap + the interior-edge
         * grow; the "keep the two eyes in phase" reasoning for the snap is
         * in that header. Screen base + eye offset fold into the centre. */
        PortAffineQuad q = PortAffine_SubtileQuad(
            screenBaseX + eyeOffset + item->x * scaleX,
            screenBaseY + item->y * scaleY,
            item->w * scaleX, item->h * scaleY,
            item->affBleedEdges, kAffineBleed);
        params.pos.x = q.x;
        params.pos.y = q.y;
        params.pos.w = q.w;
        params.pos.h = q.h;
        params.center.x = q.cx;
        params.center.y = q.cy;
        params.angle = item->angle;
    } else {
        /* Snap the quad to whole device pixels, deriving the size from the
         * snapped edges rather than rounding the size on its own.
         *
         * Every 8x8 tile is its own quad, so tile N's right edge and tile
         * N+1's left edge are computed independently. At a non-integer scale
         * (the 400/240 = 1.6667 stretch modes: 8 * 1.6667 = 13.333px per
         * tile) those two edges land on different fractional positions and
         * the rasterizer rounds each one on its own -- dropping or
         * duplicating a column of pixels at tile boundaries. On 8px-wide
         * text glyphs that reads as a letter losing a stroke.
         *
         * Computing right = round(x + w) and then w = right - x guarantees
         * tile N's right edge IS tile N+1's left edge, so the tiling is
         * seamless whatever the scale. Individual tiles end up 13 or 14
         * device px wide, which is what an honest nearest-neighbour upscale
         * of a 13.333px tile looks like.
         *
         * Affine items are deliberately left unsnapped: they are rotated or
         * scaled sprites where snapping the bounding quad would quantize the
         * rotation, and they carry no text. */
        float left = screenBaseX + eyeOffset + item->x * scaleX;
        float top;
        float right = screenBaseX + eyeOffset + (item->x + item->w) * scaleX;
        float bottom;
        if (item->isHud && hudOutside) {
            top = 2.0f + item->y;
            bottom = 2.0f + (item->y + item->h);
        } else {
            top = screenBaseY + item->y * scaleY;
            bottom = screenBaseY + (item->y + item->h) * scaleY;
        }
        float sl = floorf(left + 0.5f);
        float st = floorf(top + 0.5f);
        params.pos.x = sl;
        params.pos.y = st;
        params.pos.w = floorf(right + 0.5f) - sl;
        params.pos.h = floorf(bottom + 0.5f) - st;
        params.center.x = 0.0f;
        params.center.y = 0.0f;
        params.angle = 0.0f;
    }
    return params;
}

/* Whether this item should be drawn in the current window-clip scissor pass
 * -- see the two-pass NORMAL/INVERT scheme in Port_GpuRenderer_RenderFrame's
 * draw loop (an ALWAYS item is drawn in BOTH passes; since the two passes'
 * scissor rects are exact complements of each other, each on-screen pixel
 * only ever survives from one of the two draws, so this does not
 * double-composite anything -- it just lets a single ALWAYS item span both
 * the inside and outside regions correctly). When no window is active every
 * item passes unconditionally (the common case, single unscissored pass). */
static inline bool ItemPassesWindow(bool windowActive, WindowVis winVis, bool insidePass) {
    if (!windowActive) return true;
    if (winVis == WIN_VIS_ALWAYS) return true;
    return insidePass ? (winVis == WIN_VIS_INSIDE_ONLY) : (winVis == WIN_VIS_OUTSIDE_ONLY);
}

/* Blacks out whatever lies beyond the room extent (see WideView), which only
 * shows for a room smaller than the view. baseX/Y is where the shifted world
 * starts on screen. Clamped to stay clear of the 240x160 frame itself, so a
 * camera that is momentarily outside the extent (a transition) can never
 * black out the game or the HUD. */
static void DrawWideRoomMasks(float baseX, float baseY, float scaleX, float scaleY) {
    const WideView* v = &sWideView;
    /* Samus's close-up with its generated picture (sScenePicOnTop): the margins hold the room's
     * clean layers only (sForceWinScissor) and the picture goes over them as opaque as the game's
     * own picture: the close-up fades in and out over the room by BLDALPHA's EVA
     * (InGameCutsceneSamusCloseUp, stages 1-2 and 10-11), and the picture with it. Its middle is
     * transparent (the alpha test drops it), where the game's own picture shows. */
    if (sScenePicOnTop && sScenePicTex) {
        const PortScenePictureDef* pic = sScenePic;
        C2D_Flush();
        /* The first target's share; 16 when no blend is running. */
        const int eva = (sBldEffect == 1 && BldIsFirstTarget(sIoBldcnt, 0)) ? sBldEva : 16;
        const Tex3DS_SubTexture sub = {
            .width = (u16)pic->width,
            .height = (u16)pic->height,
            .left = 0.0f,
            .top = 1.0f,
            .right = (float)pic->width / (float)pic->texWidth,
            .bottom = 1.0f - (float)pic->height / (float)pic->texHeight,
        };
        const C2D_Image img = { .tex = GpuTexC3D(sScenePicTex), .subtex = &sub };
        const C2D_DrawParams prm = {
            .pos = { baseX + (float)(sScenePicX - v->shiftX) * scaleX, baseY + (float)(sScenePicY - v->shiftY) * scaleY,
                     (float)pic->width * scaleX, (float)pic->height * scaleY },
            .center = { 0.0f, 0.0f },
            .depth = 0.0f,
            .angle = 0.0f,
        };
        ConfigureAtlasTextureEnv();
        if (eva < 16) {
            C3D_BlendingColor(C2D_Color32(0, 0, 0, (u32)(eva * 255 / 16)));
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                           GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA);
        }
        if (eva > 0) {
            C2D_DrawImage(img, &prm, NULL);
            /* As for the picture behind the scene: the batch binds the atlas behind citro2d's back. */
            C3D_TexBind(0, GpuTexC3D(sScenePicTex));
            C2D_Flush();
        }
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        return;
    }
    /* The tile quads before this are still queued with the atlas texenv. A
     * solid rectangle drawn on top of that samples the atlas instead of being
     * flat black -- the repeating stray-tile pattern seen in the border of
     * small rooms. Flush them, then put the texenv back to plain colour (see
     * PlatformGpu3DS_ResetSolidTexEnv). */
    C2D_Flush();
    PlatformGpu3DS_ResetSolidTexEnv();
    int left = v->maskL - v->shiftX;
    int top = v->maskT - v->shiftY;
    int right = v->maskR - v->shiftX;
    int bottom = v->maskB - v->shiftY;
    if (left > -v->shiftX) left = -v->shiftX;
    if (top > -v->shiftY) top = -v->shiftY;
    if (right < 240 - v->shiftX) right = 240 - v->shiftX;
    if (bottom < 160 - v->shiftY) bottom = 160 - v->shiftY;

    const u32 black = C2D_Color32(0, 0, 0, 255);
    const float x0 = baseX + (float)left * scaleX;
    const float x1 = baseX + (float)right * scaleX;
    const float y0 = baseY + (float)top * scaleY;
    const float y1 = baseY + (float)bottom * scaleY;
    if (x0 > 0.0f) C2D_DrawRectSolid(0.0f, 0.0f, 0.6f, x0, 240.0f, black);
    if (x1 < 400.0f) C2D_DrawRectSolid(x1, 0.0f, 0.6f, 400.0f - x1, 240.0f, black);
    if (y0 > 0.0f) C2D_DrawRectSolid(0.0f, 0.0f, 0.6f, 400.0f, y0, black);
    if (y1 < 240.0f) C2D_DrawRectSolid(0.0f, y1, 0.6f, 400.0f, 240.0f - y1, black);
}
static bool sAtlasRebindPending;

/* Draw half, after C3D_FrameBegin (the GPU has finished the previous frame,
 * which may have been sampling these slots): copy the tiles collection
 * staged into the atlas (see sStageTexels), then flush the rows they touched. */
static void AtlasApplyStaged(void) {
    for (int i = 0; i < sStageCount; ++i) {
        const int slot = sStageSlot[i];
        /* Staged in plain row order (the common decode, docs/gpu-renderer-common.md);
         * the PICA200 reads an 8x8 block in its own order. */
        AtlasTexel* dst = (AtlasTexel*)sAtlasTexture.data + (size_t)slot * 64;
        const AtlasTexel* src = sStageTexels[i];
        for (int t = 0; t < 64; ++t) dst[kSwizzleLUT[t]] = src[t];
        sStageIndex[slot] = -1;
    }
    sStageCount = 0;
    if (sAnyDirtySlot) {
        /* The staged texels are now in sAtlasTexture.data (see kSwizzleLUT) -- no GX
         * transfer needed at all, just make sure the GPU sees the CPU's
         * writes via a plain cache flush. This is what actually removes
         * the ~19-20ms/frame blocking cost that C3D_SyncDisplayTransfer
         * had, independent of transferred size (see
         * docs/3ds-port-gpu-renderer-status-2026-08-20.md section 14) --
         * flushing each dirty row-run separately (same byte-offset math as
         * the old transfer-based version) rather than the whole atlas is
         * still worth doing, just far cheaper to begin with now. */
        size_t rowBytes = (size_t)ATLAS_W * sizeof(AtlasTexel);
        /* One word per 64 slot rows since the atlas grew past 64 rows tall
         * (see the ATLAS_* enum). Runs are found per word, so a run that
         * spans a word boundary is flushed as two, which costs one extra
         * syscall and nothing else. */
        for (size_t w = 0; w < sizeof(sDirtyRowMask) / sizeof(sDirtyRowMask[0]); ++w) {
            uint64_t mask = sDirtyRowMask[w];
            const int rowBase = (int)w * 64;
            while (mask != 0) {
                int startRow = __builtin_ctzll(mask);
                uint64_t shifted = mask >> startRow; /* bit 0 is guaranteed set */
                /* Run length = index of the first zero bit above startRow.
                 * __builtin_ctzll(~shifted) is undefined for an all-ones
                 * input in C, but shifted here is guaranteed non-zero and
                 * has at most 64 - startRow valid bits, so ~shifted is
                 * never 0 for any startRow > 0. For startRow == 0 and all
                 * 64 bits dirty, runLength = 64 directly. */
                int runLength = (~shifted == 0) ? 64 : __builtin_ctzll(~shifted);
                AtlasTexel* flushStart = (AtlasTexel*)sAtlasTexture.data + (size_t)(rowBase + startRow) * 8 * ATLAS_W;
                size_t flushBytes = (size_t)runLength * 8 * rowBytes;
                FlushAtlasRange(flushStart, flushBytes);
                mask &= ~(((1ull << runLength) - 1ull) << startRow);
            }
            sDirtyRowMask[w] = 0;
        }

        /* Issue #17: flushing the CPU data cache above only makes the new
         * texels visible in MEMORY -- it says nothing to the PICA200's own
         * texture cache, which sits in front of it. citro2d binds a texture
         * (C3D_TexBind) only when the texture POINTER changes between draw
         * calls, and every draw in this renderer uses this one atlas: so
         * after the very first frame the bind never happens again, and the
         * texture-unit config write it triggers -- the write that carries
         * GPUREG_TEXUNIT_CONFIG's texture-cache-clear bit -- is never
         * re-issued either. Any slot redecoded IN PLACE (see
         * GetOrDecodeTileSlot: changed VRAM bytes, changed palette colors,
         * or changed evy) then keeps drawing with whatever texels the GPU
         * cached the last time it sampled that slot.
         *
         * Normally invisible: a gameplay frame samples hundreds of distinct
         * atlas tiles spread over a 1MB texture, so the GPU's cache is
         * thrashed constantly and stale entries are evicted before anyone
         * notices. It becomes visible exactly when the working set is tiny
         * and the palette is what's changing -- which is Samus's death
         * animation: no BG layers at all, a handful of sprite tiles whose
         * VRAM bytes never change, and a palette rewritten every single
         * frame. Confirmed against the 2026-09-02 scene recording: within a
         * SINGLE captured frame, Samus's on-screen colors came from two
         * different earlier palette phases at once (some tiles frozen at
         * the recording's sample ~97-102, others at ~109-119), never the
         * current one -- per-slot staleness in the GPU's cache, not in
         * ours, whose palette-hash check (sCachePalHash) had already
         * redecoded them correctly in memory.
         *
         * Re-binding the atlas is the cheap fix: C3D_TexBind sets citro3d's
         * per-unit dirty flag, and the next draw re-emits the texture-unit
         * config -- cache-clear bit included -- before anything samples the
         * atlas this frame. Once per frame, and only on frames that
         * actually rewrote a slot. Done in the draw half, inside the frame. */
        sAtlasRebindPending = true;
        sAnyDirtySlot = false;
    }
    if (sAffineBg2ComposePending) {
        ComposeAffineBg2();
        sAffineBg2ComposePending = false;
    }
}

/* GPU half: everything from here on records GPU commands, so it must run
 * between C3D_FrameBegin and C3D_FrameEnd. */
void Port_GpuRenderer_DrawFrame(void) {
    if (!sInitialized) return;
    if (!sFrameCollected) Port_GpuRenderer_CollectFrame();
    sFrameCollected = false;
    AtlasApplyStaged();
    const u64 tAfterCollect = svcGetSystemTick();
    if (sAtlasRebindPending) {
        C3D_TexBind(0, &sAtlasTexture);
        sAtlasRebindPending = false;
    }
    BatchNewFrame();
    const uint16_t dispcnt = (uint16_t)(gIoMem[0] | (gIoMem[1] << 8));
    (void)dispcnt;

    float slider3d = PlatformGpu3DS_Get3DSlider();
    int style = Port_Config_Get3DSDisplayStyle();
    /* HUD-in-the-border needs the black border, which WIDE fills with world. */
    bool hudOutside = (style == 0 && Port_Config_GetHudOutside() && !PortWide_Selected());

    /* Emulated GBA main game mode (GM_INGAME == 4, GM_DEMO == 11, etc.) */
    extern s16 gMainGameMode;
    bool isGameplay = (gMainGameMode == 4 || gMainGameMode == 11);

    float scaleX = 1.5f;
    float scaleY = 1.5f;
    float screenBaseX = 20.0f;
    float screenBaseY = 0.0f;
    float nativeWidth = 240.0f;
    float nativeHeight = 160.0f;

    if (style == 0) { /* PIXEL PERFECT (1:1) */
        scaleX = 1.0f;
        scaleY = 1.0f;
        screenBaseX = 80.0f; /* (400 - 240) / 2 */
        screenBaseY = 40.0f; /* (240 - 160) / 2 */
    } else {
        /* SCALED: 3:2, 360x240. Must stay in lockstep with
         * PlatformGpu3DS_GetTopImageRect: the screen-space effects position
         * themselves off that rect, so a disagreement here misplaces them. */
        scaleX = 1.5f;
        scaleY = 1.5f;
        screenBaseX = 20.0f;
        screenBaseY = 0.0f;
    }

    /* Where things start on screen. The world slides by the WIDE view's shift
     * (ComputeWideView); screen-fixed items (HUD, overlay text) stay on the
     * GBA frame, and the HUD itself rides up to the top edge of the screen
     * along with the extra rows the view adds above the frame. All equal
     * screenBase when WIDE is off. */
    const float worldBaseX = screenBaseX - (float)sWideView.shiftX * scaleX;
    const float worldBaseY = screenBaseY - (float)sWideView.shiftY * scaleY;
    /* Keyed on the setting, not on this frame being widened: a door
     * transition draws a few plain frames (the room-settle window), and the
     * HUD must not jump down to the frame and back up for them. */
    const float hudBaseY = screenBaseY - (float)PortWide_MarginY() * scaleY;
    const bool hudOverMasks = sWideOn || PortWide_MarginY() > 0;

    C3D_RenderTarget* leftTarget = PlatformGpu3DS_GetTopLeftTarget();
    C3D_RenderTarget* rightTarget = (slider3d > 0.01f) ? PlatformGpu3DS_GetTopRightTarget() : NULL;

    /* Issue #29: render this frame's BG3 into the BACK buffer (sHazeCur^1).
     * The eye passes below sample the FRONT buffer (sHazeCur), which was
     * rendered last frame and is guaranteed finished. No in-frame
     * render-to-texture race, and both eyes read the same complete buffer.
     * The buffers flip at the end of the frame. */
    /* Layer maps: redraw the cells that went stale (see LayerMapInit). Blend
     * ONE/ZERO with the alpha test off, so a cell is replaced outright --
     * transparent texels included, which is what clears a cell whose tile
     * went transparent. Sampled later this frame, hence the frame split
     * below (sLastLayerComposes). */
    const u64 tMaps = svcGetSystemTick();
    for (int li = 0; li < 4; ++li) {
        const int ops = sLmOpCount[li];
        if (ops == 0 || !sLmReady[li]) continue;
        sLmOpCount[li] = 0;
        C2D_SceneBegin(sLmRT[li]);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        ConfigureAtlasTextureEnv();
        BatchSetTierOffsets(NULL);
        if (sBatchReady) BatchBeginTarget((float)LM_W, (float)LM_H, false);
        for (int i = 0; i < ops; ++i) {
            const int cellIndex = sLmOps[li][i];
            C2D_DrawParams p = { { (float)((cellIndex % LM_COLS) * 8), (float)((cellIndex / LM_COLS) * 8),
                                   8.0f, 8.0f }, { 0.0f, 0.0f }, 0.5f, 0.0f };
            const PortGpuSubtex* sub = &sSlotSubtexTable[sLmOpSlot[li][i]];
            if (!sBatchReady || !BatchQuad(GPU_TEX(&sAtlasTexture), sub, &p, BATCH_TIER_NONE)) {
                if (sBatchReady) { BatchFlush(); C2D_Prepare(); C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL); }
                Tex3DS_SubTexture subC3D;
                C2D_Image img = GpuImageC2D((PortGpuImage){ GPU_TEX(&sAtlasTexture), sub }, &subC3D);
                C2D_DrawImage(img, &p, NULL);
                C2D_Flush();
                ConfigureAtlasTextureEnv();
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                if (sBatchReady) BatchBeginTarget((float)LM_W, (float)LM_H, false);
            }
        }
        if (sBatchReady) BatchEnd();
        C2D_Flush();
        ++sLastLayerComposes;
    }
    PlatformGpu3DS_PerfPhaseAdd(PERF_PHASE_DRAW_MAPS, svcGetSystemTick() - tMaps);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    /* Sampled later this frame -- by the eye passes, and by the haze ripple
     * when BG3 comes from its map -- so split here, once: sampling a target
     * rendered in the same C3D frame without one is a read-after-write race
     * (one eye came back as 8x8-block garbage on hardware). Double buffering
     * would avoid the sync but lag the layer a frame behind everything else
     * every time a cell changes. */
    const bool lmSplit = sLastLayerComposes > 0;
    if (lmSplit) C3D_FrameSplit(0);

    const int sHazeBack = sHazeCur ^ 1;
    if (sHazeActive && !sHazeFromMap) {
        C2D_SceneBegin(sHazeRT[sHazeBack]);
        /* C3D_CLEAR_COLOR only -- no depth buffer on these targets. */
        C3D_RenderTargetClear(sHazeRT[sHazeBack], C3D_CLEAR_COLOR, 0, 0);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
        C3D_AlphaTest(true, GPU_GREATER, 0);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        ConfigureAtlasTextureEnv();
        for (int i = 0; i < sHazeTileCount; ++i) {
            Tex3DS_SubTexture subC3D;
            C2D_DrawImageAt(GpuImageC2D(sHazeTiles[i].img, &subC3D), (float)HAZE_MARGIN + sHazeTiles[i].x,
                            sHazeTiles[i].y, 0.0f, NULL, 1.0f, 1.0f);
            /* citro2d re-inits the texenv on the first draw of a scene --
             * without undoing that stomp, tiles 1..N land with citro2d's
             * default env, which channel-permutes our RGBA8 atlas (green/red
             * grid where BG3 should be). */
            if (i == 0) ConfigureAtlasTextureEnv();
        }
        C2D_Flush();
        memcpy(sHazeBakedRowDelta[sHazeBack], sHazeRowDelta, sizeof(sHazeBakedRowDelta[sHazeBack]));
        sHazeBakedRows[sHazeBack] = sHazeRows;
        sHazeBakedMarginX[sHazeBack] = sHazeMarginX;
        sHazeBakedMarginY[sHazeBack] = sHazeMarginY;
        sHazeBufReady[sHazeBack] = true;
    }

    /* Mode 3: ripple once into a target here, so each eye below draws one
     * quad instead of 160 strips. Samples the FRONT compose buffer, which
     * was finished last frame, exactly as the eye passes do -- so this adds
     * no lag of its own beyond the one the compose already has. */
    const bool hazeRippleRT = sHazeActive &&
                              sHazeRippleReady && (sHazeFromMap || sHazeBufReady[sHazeCur]);
    if (hazeRippleRT) {
        if (sHazeFromMap) HazeRippleFromMap(sHazeCur);
        else HazeRippleIntoTarget(sHazeCur);
        /* Written and sampled inside one frame -- see sHazeRippleTex. */
        C3D_FrameSplit(0);
    }


#ifdef PORT_DEBUG_TOOLS_ACTIVE
    {
        static unsigned sEyeLogCounter;
        if ((sEyeLogCounter++ % 30u) == 0u) {
            char msg[96];
            snprintf(msg, sizeof(msg), "STEREO slider=%.3f left=%p right=%p", (double)slider3d,
                     (void*)leftTarget, (void*)rightTarget);
            Port_DebugLog(msg);
        }
    }
#endif

    sLastDrawCalls = 0;
    sLastBlendTransitions = 0;
    sLastEyesRendered = 0;
    sLastDrawnPixels = 0;

    /* The scene's quads differ between the eyes only by each tier's
     * horizontal offset, which the batch shader adds from a uniform. So the
     * first eye drawn writes the vertices once, without offsets, and the
     * second re-issues the same quads and state changes with its own offsets
     * (sBatchReplay) instead of building them again -- the per-quad CPU work
     * was the cost of the second eye. The offsets are whole pixels, so
     * adding them after the pixel snap lands where snapping the offset
     * position did. */
    int replayStart = 0, replayEnd = 0;
    bool replayOk = false;
    uint32_t replayPixels = 0;

    for (int eye = 0; eye < 2; ++eye) {
        C3D_RenderTarget* target = (eye == 0) ? leftTarget : rightTarget;
        if (!target) continue;
        float eyeSign = (eye == 0) ? 1.0f : -1.0f;
        /* Whole device pixels, rounded ONCE per tier per eye.
         *
         * A fractional parallax offset cannot be drawn: with GPU_NEAREST
         * every tile quad rounds it independently, so part of a layer shifts
         * by a pixel and part of it doesn't. Within one layer that tears
         * glyphs apart -- and because the fractional part changes with the
         * slider, WHICH glyphs tear changes as the slider moves, which is the
         * "text gets cut when I change the depth" symptom exactly.
         *
         * Rounding here makes each tier shift rigidly, as one plane. The cost
         * is that a tier whose offset never reaches half a pixel (BG priority
         * 0's -0.3f at any slider position) renders with no parallax at all --
         * but it never really had any: what it had was per-tile rounding
         * noise that read as shimmer. */
        float tierOffset[BATCH_TIERS] = { 0 };
        for (int t = 0; t < PORT_TIER_COUNT && t < BATCH_TIER_NONE; ++t)
            tierOffset[t] = floorf(eyeSign * slider3d * PortStereoDepth_TierPx(t) + 0.5f);

        /* Issue #17: the GBA shows BG palette entry 0 -- the backdrop --
         * wherever no enabled layer draws, which this renderer used to
         * replace with a hardcoded black. Usually harmless (rooms fill the
         * screen with BG tiles), but Samus's death animation enables no BG
         * layer at all: the whole screen IS the backdrop, and the game
         * fades it to white through palette RAM. Clearing to black dropped
         * that entire fade. port/ppu/src/mode1.c uses mode1_bg_abgr_lut[0]
         * raw for the same purpose (no BLDCNT brighten/darken applied to
         * the backdrop), so this matches it exactly. The letterbox/
         * pillarbox masks drawn at the end of this pass re-blacken
         * everything outside the 240x160 GBA frame, so filling the whole
         * target here is safe for every display style. */
        C2D_TargetClear(target, BackdropClearColor());
        C2D_SceneBegin(target);
        ConfigureAtlasTextureEnv();
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
        C3D_AlphaTest(true, GPU_GREATER, 0);
        /* Opaque pass: all passing fragments have alpha=255. Use ONE/ZERO blend
         * to avoid reading back the destination framebuffer from VRAM, saving
         * massive memory bandwidth during scaled / full-screen rendering. */
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);

        /* Issue #29: lay the rippled BG3 down first (it is the backmost
         * layer in every affected room); BG0-2 / OBJ composite on top.
         * Give it the same stereo parallax offset BG3 would get in the
         * normal pass -- without it the strips sit at screen depth while the
         * parallaxed BG0-2 recede behind, so BG3 reads as being in FRONT. */
        if (sHazeActive && sHazeBufReady[sHazeCur]) {
            float eyeOffBg3 = floorf(eyeSign * slider3d *
                                     PortStereoDepth_TierPx(PortStereoDepth_BgTier(&sDepthState, 3)) + 0.5f);
            if (hazeRippleRT) {
                HazeBlitRippled(sHazeCur, screenBaseX + eyeOffBg3, screenBaseY, scaleX, scaleY);
            } else {
                HazeBlitStrips(sHazeCur, screenBaseX + eyeOffBg3, screenBaseY, scaleX, scaleY);
            }
        }

        /* WIDE scene picture: behind everything, on its BG's plane and with
         * that BG's brighten / darken. The BG's own tiles draw over it. */
        if (sScenePicTex && !sScenePicOnTop) {
            const PortScenePictureDef* pic = sScenePic;
            const int bg = pic->bg;
            /* The fuzz is made of the game's own sprites: the copy on the sides has to sit on the
             * sprites' plane, or the two halves part at the seam in 3D. */
            const int tier = PortScenePic_UsesObjPalette(pic) ? PortStereoDepth_ObjTier(&sDepthState, 0)
                                                             : PortStereoDepth_BgTier(&sDepthState, bg);
            const float eyeOff = (tier >= 0 && tier < BATCH_TIER_NONE) ? tierOffset[tier] : 0.0f;
            const Tex3DS_SubTexture sub = {
                .width = (u16)pic->width,
                .height = (u16)pic->height,
                .left = 0.0f,
                .top = 1.0f,
                .right = (float)pic->width / (float)pic->texWidth,
                .bottom = 1.0f - (float)pic->height / (float)pic->texHeight,
            };
            const C2D_Image img = { .tex = GpuTexC3D(sScenePicTex), .subtex = &sub };
            const C2D_DrawParams prm = {
                .pos = { worldBaseX + (float)sScenePicX * scaleX + eyeOff, worldBaseY + (float)sScenePicY * scaleY,
                         (float)pic->width * scaleX, (float)pic->height * scaleY },
                .center = { 0.0f, 0.0f },
                .depth = 0.0f,
                .angle = 0.0f,
            };
            const bool bright = (sBldEffect == 2 || sBldEffect == 3) && BldIsFirstTarget(sIoBldcnt, bg);
            if (bright) ConfigureFxTextureEnv(ITEM_FX_BRIGHT);
            C2D_DrawImage(img, &prm, NULL);
            /* citro2d skips binding a texture it believes is still bound, but
             * the batch binds the atlas behind its back (BatchQuad): bind it
             * for real, or the quad samples the atlas. */
            C3D_TexBind(0, GpuTexC3D(sScenePicTex));
            C2D_Flush();
            if (bright) ConfigureAtlasTextureEnv();
        }

        /* Single pass over sDrawOrder (true back-to-front GBA priority
         * order, opaque and blend items interleaved), toggling the GPU
         * blend equation per item instead of running two fully separate
         * passes (all opaque, then unconditionally all blend on top).
         * The old two-pass split always painted every blend (first-target)
         * item on top of the ENTIRE opaque scene, regardless of its real
         * priority -- so a blend layer behind a higher-priority opaque
         * layer (e.g. pause_screen.c's chozo-hint screen, where the grid
         * is BG1 at priority 2 behind the map's BG3 at priority 1) painted
         * over that opaque layer instead of being occluded by it. Confirmed
         * against a real-hardware VRAM dump: the grid must respect BG3's
         * priority, not always win. */
        int drawCount = 0;
        bool reassertedTexEnv = false;
        /* Texenv the items are being drawn with: bit 0 plainEnv, bits 1-2
         * gpuFx. Re-applied after anything citro2d may have reset. */
        int envActive = 0;
#define ITEM_ENV_KEY(ITEM) (((ITEM)->plainEnv ? 1 : 0) | ((int)(ITEM)->gpuFx << 1))
#define APPLY_ITEM_ENV(KEY)                                                         \
        do {                                                                        \
            if ((KEY) >> 1) ConfigureFxTextureEnv((KEY) >> 1);                      \
            else if ((KEY) & 1) ConfigurePlainTextureEnv();                         \
            else ConfigureAtlasTextureEnv();                                        \
        } while (0)
        int scissorPasses = sWindowActive ? 2 : 1;
        bool blendModeActive = false;
        /* Items go through the batch (see BatchQuad) unless it could not be
         * set up; either way the state changes below flush what came first. */
        const bool batched = sBatchReady;
        const u64 tItems = svcGetSystemTick();
        BatchSetTierOffsets(tierOffset);
        if (batched) BatchBegin();
        const bool replaying = batched && replayOk;
        if (replaying) {
            sBatchUsed = replayStart;
            sBatchDrawn = replayStart;
            sBatchReplay = true;
        } else {
            replayStart = sBatchUsed;
        }
        bool batchOverflowed = false;
        uint32_t eyePixels = 0;
#define FLUSH_ITEMS() do { if (batched) BatchFlush(); else C2D_Flush(); } while (0)
        for (int sp = 0; sp < scissorPasses; ++sp) {
            bool insidePass = (sp == 0);
            if (sForceWinScissor) {
                /* The window rect on the screen, then in the top screen's render target, which is
                 * 240x400 and turned a quarter (x = 240 - screen y, y = 400 - screen x). */
                FLUSH_ITEMS();
                int sx0 = (int)(worldBaseX + (float)sWinLeft * scaleX + 0.5f);
                int sx1 = (int)(worldBaseX + (float)sWinRight * scaleX + 0.5f);
                int sy0 = (int)(worldBaseY + (float)sWinTop * scaleY + 0.5f);
                int sy1 = (int)(worldBaseY + (float)sWinBottom * scaleY + 0.5f);
                if (sx0 < 0) sx0 = 0;
                if (sy0 < 0) sy0 = 0;
                if (sx1 > 400) sx1 = 400;
                if (sy1 > 240) sy1 = 240;
                C3D_SetScissor(insidePass ? GPU_SCISSOR_NORMAL : GPU_SCISSOR_INVERT, (u32)(240 - sy1),
                               (u32)(400 - sx1), (u32)(240 - sy0), (u32)(400 - sx0));
            }
            for (int oi = 0; oi < sDrawOrderCount; ++oi) {
                const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
                if (!ItemPassesWindow(sWindowActive, item->winVis, insidePass)) continue;
                if (hudOutside && item->isHud) continue;
                if (hudOverMasks && item->isHud) continue; /* drawn over the masks, below */
                /* item->blendAlpha already implies alpha mode: the BG/OBJ
                 * collect paths only set it when sBldEffect==1, and a
                 * Semi-Transparent OBJ sets it unconditionally (and must
                 * blend even if BLDCNT is left in another mode). */
                bool wantBlend = item->blendAlpha;
                if (wantBlend != blendModeActive) {
                    ++sLastBlendTransitions; /* each one is a batch break */
                    FLUSH_ITEMS();
                    if (wantBlend) {
                        /* GBA alpha blend (GBATEK): out = min(31, src*EVA/16 + dst*EVB/16),
                         * with EVA and EVB independent. Pack EVA/16 into the blend
                         * colour's RGB and EVB/16 into its alpha, then take the src
                         * side from GPU_CONSTANT_COLOR and the dst side from
                         * GPU_CONSTANT_ALPHA so each gets its own coefficient.
                         * GPU_BLEND_ADD saturates in [0,1], matching GBA's clamp to 31.
                         * The old code used dst factor 1-EVA/16 (a normalised lerp that
                         * ignored EVB) -- correct only where EVA+EVB==16, but wrong for
                         * the transparency 0x08-0x17 rooms where EVB is forced to 16
                         * (sum > 16, additive), which came out far too dark. */
                        u32 evaByte = (u32)((sBldEva * 255) / 16);
                        u32 evbByte = (u32)((sBldEvb * 255) / 16);
                        C3D_BlendingColor(C2D_Color32(evaByte, evaByte, evaByte, evbByte));
                        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_COLOR, GPU_CONSTANT_ALPHA,
                                       GPU_CONSTANT_COLOR, GPU_CONSTANT_ALPHA);
                    } else {
                        /* Opaque mode: ONE/ZERO, see the comment above the
                         * initial C3D_AlphaBlend call before this loop. */
                        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                    }
                    blendModeActive = wantBlend;
                }
                const int tier = (item->depthTier >= 0 && item->depthTier < BATCH_TIER_NONE)
                                     ? item->depthTier : BATCH_TIER_NONE;
                /* Render target or atlas, and the fades applied at draw
                 * time (see ConfigureFxTextureEnv). */
                const int envKey = ITEM_ENV_KEY(item);
                if (envKey != envActive) {
                    FLUSH_ITEMS();
                    APPLY_ITEM_ENV(envKey);
                    envActive = envKey;
                    reassertedTexEnv = true;
                }
                const float baseX = item->screenFixed ? screenBaseX : worldBaseX;
                const float baseY = item->screenFixed ? (item->isHud ? hudBaseY : screenBaseY) : worldBaseY;
                C2D_DrawParams params;
                bool drawn = false;
                if (batched) {
                    /* The eye offset comes from the shader (tierOffset). */
                    if (!replaying) params = BuildDrawParams(item, baseX, baseY, 0.0f, scaleX, scaleY, false);
                    drawn = BatchQuad(item->img.tex, item->img.subtex, replaying ? NULL : &params, tier);
                    if (!drawn) batchOverflowed = true;
                    else if (!replaying) eyePixels += (uint32_t)(params.pos.w * params.pos.h);
                }
                if (!drawn) {
                    /* Batch full (or unavailable): citro2d for this one. */
                    params = BuildDrawParams(item, baseX, baseY, tierOffset[tier], scaleX, scaleY, false);
                    if (batched) { BatchFlush(); C2D_Prepare(); C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL); }
                    Tex3DS_SubTexture subC3D;
                    C2D_DrawImage(GpuImageC2D(item->img, &subC3D), &params, NULL);
                    C2D_Flush();
                    APPLY_ITEM_ENV(envActive);
                    if (batched) BatchBegin();
                    eyePixels += (uint32_t)(params.pos.w * params.pos.h);
                }
                ++drawCount;
#ifdef PORT_DEBUG_TOOLS_ACTIVE
                if (item->affine)      ++sDiagAffineDrawn[eye & 1];
                if (item->blendAlpha)  ++sDiagBlendDrawn[eye & 1];
#endif
                if (!reassertedTexEnv) {
                    APPLY_ITEM_ENV(envActive);
                    reassertedTexEnv = true;
                }
            }
        }
        if (batched) BatchEnd();
        if (sForceWinScissor) {
            C2D_Flush();
            C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
        }
        /* Device pixels the quads covered, summed over every eye: separates
         * "cost is per quad" from "cost is per pixel", which the quad count
         * alone cannot. A replayed eye covers what the first one did. */
        if (replaying) {
            sBatchReplay = false;
            eyePixels = replayPixels;
        } else {
            replayEnd = sBatchUsed;
            /* A replay would skip the scissor changes between the window's passes. */
            replayOk = batched && !batchOverflowed && !sForceWinScissor;
            replayPixels = eyePixels;
        }
        if (sBatchUsed < replayEnd) sBatchUsed = replayEnd;
        sLastDrawnPixels += eyePixels;
        PlatformGpu3DS_PerfPhaseAdd(PERF_PHASE_DRAW_ITEMS, svcGetSystemTick() - tItems);
#undef FLUSH_ITEMS
#undef APPLY_ITEM_ENV
#undef ITEM_ENV_KEY
        if (envActive) {
            C2D_Flush();
            ConfigureAtlasTextureEnv();
            envActive = 0;
        }

        /* Depth-tint debug view: re-draw every item's silhouette in its stereo
         * tier's flat colour, over the normal render. A separate pass -- not
         * interleaved with the loop above -- so the normal path's texenv state
         * machine is untouched. Mirrors HazeRippleIntoTarget's proven "set
         * env, loop, reassert-after-first-draw, flush" shape. Ignores window
         * clipping (a debug view doesn't need it).
         *
         * Blended ~78% over the scene rather than opaque: a layer that fills
         * the screen (a cutscene backdrop) would otherwise hide everything, so
         * you keep enough of the real image to tell what you are looking at
         * while the plane colour still dominates. */
        if (sDepthTint) {
            C2D_Flush();
            C3D_BlendingColor(C2D_Color32(0, 0, 0, 200)); /* Ac = 200/255 tint */
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                           GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                           GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA);
            blendModeActive = true; /* force the restore below */
            bool tPlain = false, tReasserted = false;
            int tTier = -1;
            ConfigureDepthTintAtlasTexEnv();
            for (int oi = 0; oi < sDrawOrderCount; ++oi) {
                const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
                if (hudOutside && item->isHud) continue;
                if (item->plainEnv != tPlain) {
                    C2D_Flush();
                    if (item->plainEnv) ConfigureDepthTintPlainTexEnv();
                    else                ConfigureDepthTintAtlasTexEnv();
                    tPlain = item->plainEnv; tTier = -1; tReasserted = true;
                }
                if (item->depthTier != tTier) {
                    C2D_Flush();
                    int t = item->depthTier;
                    if (t < 0 || t >= PORT_TIER_COUNT) t = PORT_TIER_OBJ_P1;
                    C3D_TexEnvColor(C3D_GetTexEnv(0), kDepthTintColor[t]);
                    tTier = item->depthTier;
                }
                float eo = floorf(eyeSign * slider3d *
                                  PortStereoDepth_TierPx(item->depthTier) + 0.5f);
                C2D_DrawParams p = BuildDrawParams(item,
                    item->screenFixed ? screenBaseX : worldBaseX,
                    item->screenFixed ? (item->isHud ? hudBaseY : screenBaseY) : worldBaseY,
                    eo, scaleX, scaleY, false);
                Tex3DS_SubTexture subC3D;
                C2D_DrawImage(GpuImageC2D(item->img, &subC3D), &p, NULL);
                if (!tReasserted) {
                    if (item->plainEnv) ConfigureDepthTintPlainTexEnv();
                    else                ConfigureDepthTintAtlasTexEnv();
                    tTier = -1;
                    tReasserted = true;
                }
            }
            C2D_Flush();
            ConfigureAtlasTextureEnv();
        }
        if (blendModeActive) {
            C2D_Flush();
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        }

        /* Power-bomb explosion circular flash (issue #28, see sPbFlashActive):
         * the scene above was drawn at full brightness; now lay translucent
         * black over everything OUTSIDE the bright ellipse to recreate the
         * BLDY darken + expanding hole, as a triangle annulus between the
         * ellipse edge and a box well outside the 400x240 screen (so all
         * four corners are covered). GPU_CONSTANT_ALPHA blend with Ac =
         * evy/16 matches GBA's brightness-decrease-toward-black fraction. */
        if (sPbFlashActive && sPbFlashEvy > 0) {
            C2D_Flush();
            u32 darkA = (u32)((sPbFlashEvy * 255) / 16);
            C3D_BlendingColor(C2D_Color32(0, 0, 0, darkA));
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                           GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA);

            const u32 c = C2D_Color32(0, 0, 0, 255); /* vertex colour unused: blend is CONSTANT_ALPHA */
            float cx = worldBaseX + sPbFlashCxGba * scaleX;
            float cy = worldBaseY + sPbFlashCyGba * scaleY;
            float rx = sPbFlashRxGba * scaleX;
            float ry = sPbFlashRyGba * scaleY;
            if (rx < 1.0f) rx = 1.0f;
            if (ry < 1.0f) ry = 1.0f;

            const int kSeg = 64;
            float pix = 0.0f, piy = 0.0f, pox = 0.0f, poy = 0.0f;
            for (int i = 0; i <= kSeg; ++i) {
                float a = (float)i * (2.0f * (float)M_PI / (float)kSeg);
                float ca = cosf(a), sa = sinf(a);
                float ix = cx + rx * ca;
                float iy = cy + ry * sa;
                float m = fabsf(ca) > fabsf(sa) ? fabsf(ca) : fabsf(sa);
                if (m < 1e-4f) m = 1e-4f;
                float ox = cx + 600.0f * ca / m; /* on a half-600 box around the centre */
                float oy = cy + 600.0f * sa / m;
                if (i > 0) {
                    C2D_DrawTriangle(pix, piy, c, pox, poy, c, ix, iy, c, 0.0f);
                    C2D_DrawTriangle(pox, poy, c, ox, oy, c, ix, iy, c, 0.0f);
                }
                pix = ix; piy = iy; pox = ox; poy = oy;
            }

            C2D_Flush();
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        }

        /* WIDE view: the border is world, so the only black is what lies
         * outside the room itself. */
        if (sWideOn) {
            DrawWideRoomMasks(screenBaseX, screenBaseY, scaleX, scaleY);
        }

        /* Draw solid black border masks over letterbox/pillarbox areas (covers any
         * tiles or 3D stereo parallax layers that extend beyond the GBA frame). */
        if (!sWideOn && (screenBaseX > 0.0f || screenBaseY > 0.0f)) {
            /* Queued atlas quads first, then a plain-colour texenv, or the
             * rectangles sample the atlas (see DrawWideRoomMasks). */
            C2D_Flush();
            PlatformGpu3DS_ResetSolidTexEnv();
            float gameW = 240.0f * scaleX;
            float gameH = 160.0f * scaleY;
            float topY = screenBaseY;
            float bottomY = screenBaseY + gameH;
            float leftX = screenBaseX;
            float rightX = screenBaseX + gameW;

            if (leftX > 0.0f) {
                C2D_DrawRectSolid(0.0f, 0.0f, 0.6f, leftX, 240.0f, C2D_Color32(0, 0, 0, 255));
            }
            if (rightX < 400.0f) {
                C2D_DrawRectSolid(rightX, 0.0f, 0.6f, 400.0f - rightX, 240.0f, C2D_Color32(0, 0, 0, 255));
            }
            if (topY > 0.0f) {
                C2D_DrawRectSolid(0.0f, 0.0f, 0.6f, 400.0f, topY, C2D_Color32(0, 0, 0, 255));
            }
            if (bottomY < 240.0f) {
                C2D_DrawRectSolid(0.0f, bottomY, 0.6f, 400.0f, 240.0f - bottomY, C2D_Color32(0, 0, 0, 255));
            }
        }

        if (hudOverMasks) {
            /* The HUD sits in the extra rows above the frame, which in a small
             * room are exactly what the masks blacken -- so it goes on top. */
            C2D_Flush();
            ConfigureAtlasTextureEnv();
            C3D_AlphaTest(true, GPU_GREATER, 0);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            bool hudEnvAsserted = false;
            for (int oi = 0; oi < sDrawOrderCount; ++oi) {
                const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
                if (!item->isHud) continue;
                float eyeOffset = floorf(eyeSign * slider3d * PortStereoDepth_TierPx(item->depthTier) + 0.5f);
                C2D_DrawParams params = BuildDrawParams(item, screenBaseX, hudBaseY, eyeOffset, scaleX, scaleY, false);
                Tex3DS_SubTexture clippedSub;
                C2D_Image img = GpuImageC2D(item->img, &clippedSub);
                if (item->x + item->w > 240.0f) {
                    /* The minimap sprite overhangs the GBA frame by a few
                     * pixels, which the GBA cuts off; drawn whole it shows a
                     * stray white line down the map's right edge. Same clip
                     * as the HUD-outside pass. */
                    if (item->x >= 240.0f) continue;
                    const float visibleW = 240.0f - item->x;
                    params.pos.w = visibleW * scaleX;
                    clippedSub.right = clippedSub.left + (clippedSub.right - clippedSub.left) * (visibleW / item->w);
                    img.subtex = &clippedSub;
                }
                C2D_DrawImage(img, &params, NULL);
                ++drawCount;
                if (!hudEnvAsserted) {
                    ConfigureAtlasTextureEnv(); /* citro2d re-inits the TEV on a scene's first draw */
                    hudEnvAsserted = true;
                }
            }
            C2D_Flush();
            PlatformGpu3DS_ResetSolidTexEnv();
        }

        /* GBA Bezel overlay */
        if (PortGbaBezel_Active()) {
            PortGbaBezel_Draw(target);
        }

        /* If HUD is placed outside in the top border, draw HUD sprites now so they appear
         * cleanly on top of the black top bar (or top bezel). */
        if (hudOutside) {
            C2D_SceneBegin(target);
            ConfigureAtlasTextureEnv();
            C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALL);
            C3D_AlphaTest(true, GPU_GREATER, 0);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
            bool hudReassertedTexEnv = false;
            for (int oi = 0; oi < sDrawOrderCount; ++oi) {
                const DrawItem* item = &sDrawItems[sDrawOrder[oi]];
                if (!item->isHud) continue;
                if (item->x >= 240.0f || item->x + item->w <= 0.0f) continue;
                float eyeOffset = floorf(eyeSign * slider3d * PortStereoDepth_TierPx(item->depthTier) + 0.5f);
                C2D_DrawParams params = BuildDrawParams(item, screenBaseX, screenBaseY, eyeOffset, scaleX, scaleY, true);
                Tex3DS_SubTexture clippedSub;
                C2D_Image img = GpuImageC2D(item->img, &clippedSub);
                if (item->x + item->w > 240.0f) {
                    /* Clip subtile that spills beyond the 240px GBA screen width (e.g. minimap right edge) */
                    float visibleW = 240.0f - item->x;
                    params.pos.w = visibleW;
                    clippedSub.right = clippedSub.left + (clippedSub.right - clippedSub.left) * (visibleW / item->w);
                    img.subtex = &clippedSub;
                }
                C2D_DrawImage(img, &params, NULL);
                ++drawCount;
                if (!hudReassertedTexEnv) {
                    ConfigureAtlasTextureEnv();
                    hudReassertedTexEnv = true;
                }
            }
            C2D_Flush();
            C3D_AlphaTest(false, GPU_ALWAYS, 0);
            PlatformGpu3DS_ResetSolidTexEnv();
        }

        /* RetroAchievements unlock toast, when the player put it on the top
         * screen. Same frontmost parallax as the FPS box so it floats in
         * front of the whole scene; no-ops when the toast is on the bottom
         * screen or none is active. */
        extern void Port_RA_RenderToastOverlayTop(float eyeXOffset);
        Port_RA_RenderToastOverlayTop(floorf(eyeSign * slider3d * (+2.5f) + 0.5f));

        sLastDrawCalls += (uint32_t)drawCount;
        ++sLastEyesRendered;
#ifdef PORT_DEBUG_TOOLS_ACTIVE
        {
            /* One counter per eye -- a single shared counter with an even
             * modulo (30) always lands on the same eye's turn every time
             * (eye0 calls fall on even indices, eye1 on odd, so
             * counter%30==0 only ever coincides with eye0), silently never
             * logging EYE1 at all despite it running every frame. Cost a
             * whole round of "why is eye1 never reaching this line"
             * confusion before the parity was noticed. */
            static unsigned sEyeDrawLogCounter[2];
            if ((sEyeDrawLogCounter[eye]++ % 30u) == 0u) {
                char msg[96];
                snprintf(msg, sizeof(msg), "EYE%d drawCount=%d reasserted=%d affine=%d blend=%d slider=%.2f",
                         eye, drawCount, (int)reassertedTexEnv,
                         sDiagAffineDrawn[eye & 1], sDiagBlendDrawn[eye & 1], (double)slider3d);
                Port_DebugLog(msg);
            }
        }
#endif
    }

    /* Issue #29: flip the haze buffers -- the back buffer we just rendered
     * becomes next frame's read buffer, by which point C3D_FrameEnd has
     * flushed it. */
    if (sHazeActive && !sHazeFromMap) sHazeCur = sHazeBack;

    BatchFrameDone();
    u64 tEnd = svcGetSystemTick();
    sLastDrawMs = (float)((double)(tEnd - tAfterCollect) / PortGpu_TicksPerMs());

#ifdef PORT_DEBUG_TOOLS_ACTIVE
    /* The only place in this codebase that actually measures this
     * renderer's own CPU-side cost -- see the comment on
     * PortGpu_TicksPerMs() above for why neither the
     * PORT_PPU_PERF_LOG numbers in port_ppu_mzm.c nor citro3d's own
     * gpuDraw/gpuProc counters cover it. collectMs = tileMs (VRAM reads +
     * tile cache hashing/memcmp/decoding + bucket sort) + uploadMs (the
     * atlas GPU transfer, C3D_SyncDisplayTransfer -- blocks the CPU, split
     * out separately since real DMA/bus latency on hardware isn't
     * something Azahar models accurately); drawMs = both eyes' C2D_DrawImage
     * submission. Compare each against the 16.67ms/frame budget for 60 FPS. */
    {
        static unsigned sTimingLogCounter;
        if ((sTimingLogCounter++ % 30u) == 0u) {
            char msg[112];
            snprintf(msg, sizeof(msg), "GPUTIME collectMs=%.2f(tile=%.2f upload=%.2f) drawMs=%.2f",
                     (double)sLastCollectMs, (double)sLastTileCollectMs, (double)sLastAtlasUploadMs,
                     (double)sLastDrawMs);
            Port_DebugLog(msg);
        }
    }
#endif
}

/* Issue #17 diagnosis: dumps the atlas texture verbatim (PPM, RGB8, no
 * alpha) plus a CSV of every populated slot's cache key, so a session can
 * SEE whether the corruption already exists inside the atlas (a decode/
 * swizzle bug -- DecodeTileIntoSlot wrote the wrong pixels) or only shows up
 * at draw time (atlas is clean, but UV/slot addressing or draw-call state
 * picks the wrong region of it). Reads sAtlasTexture.data directly (already
 * CPU-visible, same memory DecodeTileIntoSlot writes into -- see
 * Port_GpuRenderer_Init's comment) rather than reading back through the GPU,
 * so this reflects exactly what's resident right now, independent of
 * whether a draw call has run yet. */
void Port_GpuRenderer_DumpAtlas(const char* ppmPath, const char* csvPath) {
    FILE* f = fopen(ppmPath, "wb");
    if (f) {
        /* Whole atlas, both regions: the 8x8 tile slots on top and the
         * 16x16 block slots below them (see the ATLAS_* enum). */
        fprintf(f, "P6\n%d %d\n255\n", ATLAS_W, ATLAS_H);
        const AtlasTexel* px = (const AtlasTexel*)sAtlasTexture.data;
        for (int y = 0; y < ATLAS_H; ++y) {
            for (int x = 0; x < ATLAS_W; ++x) {
                int tileCol = x / 8, tileRow = y / 8;
                int slot = tileRow * ATLAS_TILES_PER_ROW + tileCol;
                int localX = x % 8, localY = y % 8;
                const AtlasTexel texel = px[(size_t)slot * 64 + kSwizzleLUT[localY * 8 + localX]];
                const unsigned r5 = (texel >> 11) & 0x1Fu, g5 = (texel >> 6) & 0x1Fu, b5 = (texel >> 1) & 0x1Fu;
                uint8_t r = (uint8_t)((r5 << 3) | (r5 >> 2));
                uint8_t g = (uint8_t)((g5 << 3) | (g5 >> 2));
                uint8_t b = (uint8_t)((b5 << 3) | (b5 >> 2));
                uint8_t rgb[3] = { r, g, b };
                fwrite(rgb, 1, 3, f);
            }
        }
        fclose(f);
    }

    FILE* c = fopen(csvPath, "w");
    if (c) {
        fprintf(c, "slot,byteOffset,bpp8,palBank,hflip,vflip,isObj,brightAdjust,palHash,evy\n");
        for (int slot = 0; slot < sCacheCount; ++slot) {
            const TileCacheKey* k = &sCacheKeys[slot];
            fprintf(c, "%d,0x%05lX,%u,%u,%u,%u,%u,%u,0x%08lX,%u\n", slot, (unsigned long)k->byteOffset,
                    k->bpp8, k->palBank, k->hflip, k->vflip, k->isObj, k->brightAdjust,
                    (unsigned long)sCachePalHash[slot], sCacheEvy[slot]);
        }
        fclose(c);
    }
}

/* ---- port_gpu_platform.h, for the common half ---------------------------- */
uint64_t PortGpu_Ticks(void) { return svcGetSystemTick(); }
uint32_t PortGpu_TicksToUs(uint64_t ticks) { return (uint32_t)(ticks * 1000u / (u64)(SYSCLOCK_ARM11 / 1000u)); }
/* ARM11 tick rate, the same constant port_ppu_mzm.c's PORT_PPU_PERF_LOG uses. */
double PortGpu_TicksPerMs(void) { return 268111856.0 / 1000.0; }
void PortGpu_PerfPhaseAdd(PerfPhase phase, uint64_t ticks) { PlatformGpu3DS_PerfPhaseAdd(phase, ticks); }
void PortGpu_PerfCountAdd(PerfCounter counter, unsigned count) { PlatformGpu3DS_PerfCountAdd(counter, count); }

/* Paint textures (port_gpu_platform.h): a C3D_Tex in linear memory, whose
 * data already is PICA order, so the CPU paints it directly. */
const PortGpuTex* PortGpu_PaintTexCreate(int width, int height, uint16_t** outTexels) {
    C3D_Tex* tex = (C3D_Tex*)malloc(sizeof(C3D_Tex));
    if (!tex) return NULL;
    if (!C3D_TexInit(tex, (u16)width, (u16)height, GPU_RGBA5551)) {
        free(tex);
        return NULL;
    }
    memset(tex->data, 0, (size_t)width * (size_t)height * sizeof(uint16_t));
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    *outTexels = (uint16_t*)tex->data;
    return GPU_TEX(tex);
}

void PortGpu_PaintTexUpdate(const PortGpuTex* tex, uint32_t firstTexel, uint32_t lastTexel) {
    uint16_t* texels = (uint16_t*)GpuTexC3D(tex)->data;
    GSPGPU_FlushDataCache(texels + firstTexel, (size_t)(lastTexel - firstTexel + 1u) * sizeof(uint16_t));
}

void PortGpu_PaintTexDelete(const PortGpuTex* tex) {
    if (!tex) return;
    C3D_TexDelete(GpuTexC3D(tex));
    free(GpuTexC3D(tex));
}
