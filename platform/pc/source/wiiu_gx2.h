#ifndef WIIU_GX2_H
#define WIIU_GX2_H

/* The Wii U's GPU (GX2) for the GPU renderer's backend (port_gpu_wiiu.c,
 * docs/gpu-renderer-common.md step 7), beside SDL2, which keeps the screens: SDL's renderer
 * owns the TV and GamePad windows and presents them; this draws the game into textures of
 * its own and into an SDL texture (the canvas, screens_pc.c) that SDL then puts on the TV.
 *
 * It works in a GX2 context state of its own, so SDL's state is untouched: SDL selects its own
 * context again whenever it runs its command queue. Everything here is issued before SDL's
 * present of the same frame, so the GPU draws it first.
 *
 * One program draws everything (SDL's own texture shader, wiiu_quad_shader.inc): texel times
 * the vertex colour. The vertex colour is white except in flat rectangles; the fades and the
 * GBA's blend go through the blend unit's constant colour instead:
 *   OPAQUE   src * mul                      (blending off when mul is 1)
 *   GBA      src * mul + dst * alpha        (EVA folded into mul, EVB the constant alpha)
 *   ALPHA    src * mul * alpha + dst * (1 - alpha)
 *   REPLACE  the texel as it is, transparent ones included (the layer maps' cells)
 * and an addition (`add`, the 3DS texenv's "+ B" of a fade) as a second pass of the same quads
 * on the texture's mask view (rgb = the texel's alpha), added with the constant colour. */

#ifdef __WIIU__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <gx2/sampler.h>
#include <gx2/surface.h>
#include <gx2/texture.h>

typedef struct WiiuGx2Tex {
    GX2Texture tex;     /* the texels */
    GX2Texture maskTex; /* the same memory, every channel the texel's alpha */
    GX2Sampler sampler;
    GX2ColorBuffer cbuf; /* render targets only */
    bool target;
    bool ownsMem;
    int width, height;
    int pitch; /* in texels */
} WiiuGx2Tex;

bool WiiuGx2_Init(void); /* after SDL's renderer is up (GX2 started); false (logged) on failure */
bool WiiuGx2_Ready(void);
void WiiuGx2_Shutdown(void);

/* A texture: RGBA5551 written by the CPU (linear rows, `pitch` texels apart), or an RGBA8
 * render target. Nearest sampling, clamped or wrapping. */
bool WiiuGx2_TexCreate(WiiuGx2Tex* t, int width, int height, bool target, bool wrap);
/* A render target over memory someone else owns (the SDL canvas texture: RGBA8888, linear). */
bool WiiuGx2_TexWrapTarget(WiiuGx2Tex* t, void* image, int width, int height, int pitchBytes);
void WiiuGx2_TexDestroy(WiiuGx2Tex* t);
static inline void* WiiuGx2_TexPixels(const WiiuGx2Tex* t) { return t->tex.surface.image; }
/* The CPU wrote `bytes` bytes of texels from `offset`: out of the CPU's cache, and the GPU's
 * texture cache told. */
void WiiuGx2_TexCpuWritten(const WiiuGx2Tex* t, size_t offset, size_t bytes);
/* An 8x8 opaque white texture, for flat rectangles. */
const WiiuGx2Tex* WiiuGx2_WhiteTexture(void);

/* A frame's GX2 work, between BeginFrame and EndFrame (which submits it). Waits, if it must,
 * for the GPU to finish the frame that last used this frame's vertex memory. */
void WiiuGx2_BeginFrame(void);
void WiiuGx2_EndFrame(void);
/* Until the GPU has finished every frame submitted here (before the CPU rewrites a texture
 * those frames sample). */
void WiiuGx2_WaitIdle(void);

/* Draws go into `t` until EndTarget, which makes what was drawn readable as a texture. Its
 * pixels keep what was there; nothing is cleared. */
void WiiuGx2_BeginTarget(WiiuGx2Tex* t);
void WiiuGx2_EndTarget(void);

typedef enum {
    WIIU_GX2_BLEND_OPAQUE,
    WIIU_GX2_BLEND_GBA,
    WIIU_GX2_BLEND_ALPHA,
    WIIU_GX2_BLEND_REPLACE,
    WIIU_GX2_BLEND_FILL, /* flat rectangles: the vertex colour, blended by its alpha */
} WiiuGx2Blend;

typedef struct WiiuGx2State {
    const WiiuGx2Tex* tex;
    WiiuGx2Blend blend;
    float mul[3], add[3];
    float alpha;    /* GBA: the destination's factor (EVB); ALPHA: the source's alpha */
    bool alphaTest; /* drop transparent texels (all but REPLACE) */
} WiiuGx2State;

/* The texture as it is, opaque, transparent texels dropped. */
WiiuGx2State WiiuGx2_PlainState(const WiiuGx2Tex* tex);

/* Queues quads with `state`; a different state first draws what was queued. */
void WiiuGx2_SetState(const WiiuGx2State* state);
/* One quad: corners in target pixels (top-left, bottom-left, bottom-right, top-right) and
 * their texture coordinates, v = 0 the top row. */
void WiiuGx2_Quad(const float x[4], const float y[4], const float u[4], const float v[4]);
void WiiuGx2_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1);
/* A flat rectangle in `rgba` (0..1), opaque or blended by its alpha. */
void WiiuGx2_FillRect(float x, float y, float w, float h, const float rgba[4]);
void WiiuGx2_Flush(void);
/* Only pixels inside the rectangle (target pixels, right/bottom exclusive) are drawn, or every
 * pixel of the target (ClipNone). */
void WiiuGx2_Clip(int x0, int y0, int x1, int y1);
void WiiuGx2_ClipNone(void);

#endif /* __WIIU__ */

#endif /* WIIU_GX2_H */
