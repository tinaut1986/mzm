#ifndef GL_SUPPORT_H
#define GL_SUPPORT_H

/* OpenGL for the GPU renderer's backend on the PC (port_gpu_gl.c, docs/gpu-renderer-common.md,
 * step 8), beside SDL2, which keeps the windows: SDL's renderer (Direct3D on Windows, OpenGL on
 * Linux) owns the windows and presents them; this draws the game with a GL 3.3 core context of
 * its own, on a hidden window, into textures and framebuffers of its own. The finished frame is
 * read back (PcGl_ReadPixels: the GBA frame and its WIDE margins, a few hundred KB) and handed
 * to the screens as the software frame is, so every layout, the bottom-screen UI and the shots
 * work as before, whatever renderer SDL picked.
 *
 * Every texture is in plain row order with row 0 at the top: the projection maps target pixel
 * (x, y) to GL's window coordinates (x, y) unflipped, so a target's row y is its texture's row y
 * and glReadPixels hands rows back top first. The same wiiu_gx2.h's contract otherwise:
 *   OPAQUE   src * mul + add                (blending off)
 *   GBA      (src * mul + add) + dst * alpha (EVA folded into mul and add, EVB the alpha)
 *   ALPHA    (src * mul + add) * alpha + dst * (1 - alpha)
 *   REPLACE  the texel as it is, transparent ones included (the layer maps' cells)
 *   FILL     a flat colour, blended by its alpha
 * mul and add travel with each vertex, so a fade or a blend factor does not break a batch. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct PcGlTex {
    unsigned tex;  /* GL texture name */
    unsigned fbo;  /* render targets only */
    bool target;   /* RGBA8 render target; otherwise RGBA5551 written by the CPU */
    int width, height;
    uint16_t* cpu; /* CPU textures: the texels, rows of `width` (PcGl_TexUpload sends them) */
} PcGlTex;

/* After SDL_Init(VIDEO); false (logged) when no GL 3.3 core context can be made. */
bool PcGl_Init(void);
bool PcGl_Ready(void);
void PcGl_Shutdown(void);
/* "vendor / renderer / version", for the log. */
const char* PcGl_Description(void);

bool PcGl_TexCreate(PcGlTex* t, int width, int height, bool target, bool wrap);
void PcGl_TexDestroy(PcGlTex* t);
/* Sends rows [y0, y0 + rows) of a CPU texture's texels to the GPU. */
void PcGl_TexUpload(const PcGlTex* t, int y0, int rows);
/* An 8x8 opaque white texture, for flat rectangles. */
const PcGlTex* PcGl_WhiteTexture(void);

void PcGl_BeginFrame(void);
void PcGl_EndFrame(void);

/* Draws go into `t` until EndTarget. Its pixels keep what was there; nothing is cleared. */
void PcGl_BeginTarget(PcGlTex* t);
void PcGl_EndTarget(void);

typedef enum {
    PC_GL_BLEND_OPAQUE,
    PC_GL_BLEND_GBA,
    PC_GL_BLEND_ALPHA,
    PC_GL_BLEND_REPLACE,
    PC_GL_BLEND_FILL,
} PcGlBlend;

typedef struct PcGlState {
    const PcGlTex* tex;
    PcGlBlend blend;
    float mul[3], add[3];
    float alpha;    /* GBA: the destination's factor (EVB); ALPHA: the source's alpha */
    bool alphaTest; /* drop transparent texels (all but REPLACE) */
} PcGlState;

PcGlState PcGl_PlainState(const PcGlTex* tex);
void PcGl_SetState(const PcGlState* state);
/* One quad: corners in target pixels (top-left, bottom-left, bottom-right, top-right) and their
 * texture coordinates, v = 0 the top row. */
void PcGl_Quad(const float x[4], const float y[4], const float u[4], const float v[4]);
void PcGl_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1);
void PcGl_FillRect(float x, float y, float w, float h, const float rgba[4]);
void PcGl_Flush(void);
/* Only pixels inside the rectangle (target pixels, right/bottom exclusive), or all of them. */
void PcGl_Clip(int x0, int y0, int x1, int y1);
void PcGl_ClipNone(void);

/* Reads a rectangle of the render target `t` into `out` (0xAABBGGRR words, rows top first,
 * `w` words apart), waiting for the GPU. */
bool PcGl_ReadPixels(const PcGlTex* t, int x, int y, int w, int h, uint32_t* out);

#endif /* GL_SUPPORT_H */
