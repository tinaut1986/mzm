#ifndef VITA_GXM_H
#define VITA_GXM_H

/* The PS Vita's GPU (SceGxm) for the frontend and the GPU renderer's backend
 * (docs/gpu-renderer-common.md, step 6). A C port of the device layer of
 * Repos/RSDKv5-vita (RSDKv5/RSDK/Graphics/Vita/VitaGxm.cpp): GPU memory, the
 * context, three display buffers and their queue, render targets, the shader
 * patcher and a per-frame scratch arena.
 *
 * Everything is drawn with ONE program: textured quads, the texel times uMul
 * plus uAdd, alpha uMul.a + texel alpha * uAdd.a, texels whose alpha is below
 * uRef dropped (the 3DS's alpha test). Three blend variants:
 *   OPAQUE  the colour replaces what is there;
 *   GBA     src + dst * src alpha: the GBA's alpha blend, src*EVA + dst*EVB,
 *           with EVA folded into uMul/uAdd and EVB the alpha;
 *   ALPHA   the usual src * a + dst * (1 - a).
 * A flat rectangle is a quad on the white texture with uMul = 0.
 *
 * The program is Cg, compiled on the console by ur0:data/libshacccg.suprx the
 * first time and kept by its source's hash in ux0:data/mzm/shaders/ (or found
 * in app0:shaders/ when shipped in the VPK). */

#ifdef __vita__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <psp2/gxm.h>

enum { VITA_GXM_DISPLAY_W = 960, VITA_GXM_DISPLAY_H = 544 };

typedef struct VitaGxmBlock {
    void* cpu;
    size_t size;
    int uid;
} VitaGxmBlock;

/* GPU-mapped memory, readable by the GPU and, with `gpuWrite`, writable (a
 * render target). `cdram` asks for the video memory (256 KB granules: big
 * textures only); else main memory, uncached. NULL cpu when out of memory. */
VitaGxmBlock VitaGxm_Alloc(size_t size, bool cdram, bool gpuWrite, const char* name);
void VitaGxm_Free(VitaGxmBlock* block);

bool VitaGxm_Init(void); /* false (logged) when the GPU or the program could not start */
bool VitaGxm_Ready(void);
void VitaGxm_Shutdown(void);
SceGxmContext* VitaGxm_Context(void);

/* Frames handed to the display, and of those the GPU has finished. */
uint32_t VitaGxm_Submitted(void);
void VitaGxm_WaitIdle(void); /* until the GPU has finished every frame submitted */

/* Scratch memory for this frame, GPU-readable; reused three frames later. */
void* VitaGxm_FrameAlloc(size_t bytes, size_t align);

/* A texture the GPU can also draw into. */
typedef struct VitaGxmTarget {
    VitaGxmBlock mem;
    SceGxmTexture tex;
    SceGxmColorSurface surface;
    SceGxmRenderTarget* target;
    int width, height;
} VitaGxmTarget;
/* RGBA8, `width` a multiple of 8; nearest sampling, clamped or wrapping. */
bool VitaGxm_TargetCreate(VitaGxmTarget* t, int width, int height, bool wrap, const char* name);

/* Scenes: an offscreen one into `t`, or the display's back buffer. Close each
 * with VitaGxm_EndScene; the display's ends the frame (EndDisplay). A scene's
 * pixels keep what was there; nothing is cleared. */
void VitaGxm_BeginTargetScene(VitaGxmTarget* t);
void VitaGxm_BeginDisplayScene(void);
void VitaGxm_EndScene(void);
void VitaGxm_EndDisplay(void); /* closes the display scene and queues the buffer */
bool VitaGxm_InDisplayScene(void);
/* While on, every displayed frame gets sceCommonDialogUpdate (a system dialog: the IME's). */
void VitaGxm_SetCommonDialog(bool on);

/* ---- Drawing (inside a scene) ---- */
typedef enum { VITA_GXM_BLEND_OPAQUE, VITA_GXM_BLEND_GBA, VITA_GXM_BLEND_ALPHA, VITA_GXM_BLEND_COUNT } VitaGxmBlend;

typedef struct VitaGxmState {
    const SceGxmTexture* tex;
    VitaGxmBlend blend;
    float mul[4], add[4];
    float alphaRef; /* texels with alpha below it are dropped; <= 0 keeps all */
} VitaGxmState;

/* The plain state: the texture as it is, opaque, transparent texels dropped. */
VitaGxmState VitaGxm_PlainState(const SceGxmTexture* tex);
/* A 8x8 opaque white texture, for flat rectangles. */
const SceGxmTexture* VitaGxm_WhiteTexture(void);

/* Queues quads with `state`; a different state first draws what was queued. */
void VitaGxm_SetState(const VitaGxmState* state);
/* One quad: corners in target pixels (top-left, bottom-left, bottom-right,
 * top-right) and their texture coordinates, v = 0 the top row. */
void VitaGxm_Quad(const float x[4], const float y[4], const float u[4], const float v[4]);
void VitaGxm_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1);
/* A flat rectangle in `rgba` (0..1), drawn opaque or with ALPHA by its alpha. */
void VitaGxm_FillRect(float x, float y, float w, float h, const float rgba[4]);
/* Draws what is queued. */
void VitaGxm_Flush(void);
/* Only pixels inside (insideOnly) or outside the rectangle are drawn, or every
 * pixel (VitaGxm_ClipNone). Target pixels, right/bottom exclusive. */
void VitaGxm_Clip(int x0, int y0, int x1, int y1, bool insideOnly);
void VitaGxm_ClipNone(void);

/* The 240x160 software frame (the PPU's ABGR8888) onto the display, at
 * (x, y) scaled to w x h. Inside the display scene. */
void VitaGxm_DrawSoftFrame(const uint32_t* pixels, int width, int height, float x, float y, float w, float h);
/* A software picture as a texture of this frame (nearest, clamped); NULL when the arena is full. */
const SceGxmTexture* VitaGxm_SoftTexture(const uint32_t* pixels, int width, int height);

/* How a picture is enlarged onto the display: nearest, sharp (nearest to the next whole
 * multiple, then bilinear down to the size asked: even pixels, soft only at their edges) or
 * bilinear (smooth). */
typedef enum { VITA_GXM_SCALE_NEAREST, VITA_GXM_SCALE_SHARP, VITA_GXM_SCALE_SMOOTH } VitaGxmScaleFilter;
typedef struct VitaGxmScaled {
    const SceGxmTexture* tex;
    float u0, v0, u1, v1;
} VitaGxmScaled;
/* Readies the rectangle (sx, sy, sw, sh) of `src` (texW x texH texels) to be drawn `scale` times
 * its size with `filter`. Outside any scene: SHARP draws a scene of its own. Draw the result
 * with VitaGxm_PlainState(result.tex) and VitaGxm_Rect(..., u0, v0, u1, v1) in the display scene. */
VitaGxmScaled VitaGxm_PrepareScaled(const SceGxmTexture* src, int texW, int texH, float sx, float sy, float sw,
                                    float sh, float scale, VitaGxmScaleFilter filter);

#endif /* __vita__ */

#endif /* VITA_GXM_H */
