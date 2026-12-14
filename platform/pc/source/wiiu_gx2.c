/* See wiiu_gx2.h. */
#ifdef __WIIU__

#include "wiiu_gx2.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/cache.h>
#include <gfd.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/utils.h>

#include "wiiu_quad_shader.inc"

typedef struct Vertex {
    float x, y;
    float u, v;
    float r, g, b, a;
} Vertex;

/* Vertex memory: one arena per frame in flight. A frame that outgrows its arena waits for the
 * GPU and starts it again. */
enum { ARENAS = 3, ARENA_VERTICES = (16u << 20) / sizeof(Vertex) };

static bool sReady;
static GX2ContextState* sCtx;
static GX2VertexShader* sVertexShader;
static GX2PixelShader* sPixelShader;
static GX2FetchShader sFetchShader;
static void* sFetchProgram;
static uint32_t sUniformProjection, sSamplerLocation;
static Vertex* sArena[ARENAS];
static OSTime sArenaStamp[ARENAS];
static OSTime sLastStamp;
static int sArenaIndex;
static uint32_t sCursor, sBatchStart; /* in vertices, in the current arena */
static bool sInFrame;
static WiiuGx2Tex sWhite;
static WiiuGx2Tex* sTarget;
static WiiuGx2State sState;
static bool sStateValid;

/* ---- Shaders ---- */

static void* AllocShaderProgram(uint32_t size) {
    void* p = memalign(GX2_SHADER_PROGRAM_ALIGNMENT, size);
    return p;
}

static bool LoadShaders(void) {
    const void* file = kWiiuQuadShaderGsh;
    uint32_t headerSize = GFDGetVertexShaderHeaderSize(0, file);
    uint32_t programSize = GFDGetVertexShaderProgramSize(0, file);
    if (!headerSize || !programSize) return false;
    sVertexShader = (GX2VertexShader*)memalign(0x40, headerSize);
    void* program = AllocShaderProgram(programSize);
    if (!sVertexShader || !program || !GFDGetVertexShader(sVertexShader, program, 0, file)) return false;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, sVertexShader->program, sVertexShader->size);

    headerSize = GFDGetPixelShaderHeaderSize(0, file);
    programSize = GFDGetPixelShaderProgramSize(0, file);
    if (!headerSize || !programSize) return false;
    sPixelShader = (GX2PixelShader*)memalign(0x40, headerSize);
    program = AllocShaderProgram(programSize);
    if (!sPixelShader || !program || !GFDGetPixelShader(sPixelShader, program, 0, file)) return false;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, sPixelShader->program, sPixelShader->size);

    GX2AttribStream attribs[3] = {
        { 0, 0, offsetof(Vertex, x), GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_ATTRIB_INDEX_PER_VERTEX, 0,
          GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1), GX2_ENDIAN_SWAP_DEFAULT },
        { 1, 0, offsetof(Vertex, r), GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32, GX2_ATTRIB_INDEX_PER_VERTEX, 0,
          GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W), GX2_ENDIAN_SWAP_DEFAULT },
        { 2, 0, offsetof(Vertex, u), GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_ATTRIB_INDEX_PER_VERTEX, 0,
          GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1), GX2_ENDIAN_SWAP_DEFAULT },
    };
    const uint32_t fetchSize =
        GX2CalcFetchShaderSizeEx(3, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    sFetchProgram = AllocShaderProgram(fetchSize);
    if (!sFetchProgram) return false;
    GX2InitFetchShaderEx(&sFetchShader, (uint8_t*)sFetchProgram, 3, attribs, GX2_FETCH_SHADER_TESSELLATION_NONE,
                         GX2_TESSELLATION_MODE_DISCRETE);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, sFetchProgram, fetchSize);

    sUniformProjection = sVertexShader->uniformVars[0].offset;
    sSamplerLocation = sPixelShader->samplerVars[0].location;
    return true;
}

/* ---- Textures ---- */

static bool InitTexture(WiiuGx2Tex* t, void* image, int width, int height, bool target, bool wrap, bool linear) {
    GX2Surface* s = &t->tex.surface;
    s->dim = GX2_SURFACE_DIM_TEXTURE_2D;
    s->width = (uint32_t)width;
    s->height = (uint32_t)height;
    s->depth = 1;
    s->mipLevels = 1;
    s->format = target ? GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 : GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1;
    s->aa = GX2_AA_MODE1X;
    s->use = target ? (GX2SurfaceUse)(GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER) : GX2_SURFACE_USE_TEXTURE;
    s->tileMode = linear ? GX2_TILE_MODE_LINEAR_ALIGNED : GX2_TILE_MODE_DEFAULT;
    GX2CalcSurfaceSizeAndAlignment(s);
    if (image) {
        s->image = image;
    } else {
        s->image = memalign(s->alignment, s->imageSize);
        if (!s->image) return false;
        memset(s->image, 0, s->imageSize);
        DCFlushRange(s->image, s->imageSize);
        t->ownsMem = true;
    }
    t->tex.viewNumMips = 1;
    t->tex.viewNumSlices = 1;
    t->tex.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
    GX2InitTextureRegs(&t->tex);
    t->maskTex = t->tex;
    t->maskTex.compMap = GX2_COMP_MAP(GX2_SQ_SEL_A, GX2_SQ_SEL_A, GX2_SQ_SEL_A, GX2_SQ_SEL_A);
    GX2InitTextureRegs(&t->maskTex);
    GX2InitSampler(&t->sampler, wrap ? GX2_TEX_CLAMP_MODE_WRAP : GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_POINT);
    if (target) {
        t->cbuf.surface = *s;
        t->cbuf.viewMip = 0;
        t->cbuf.viewFirstSlice = 0;
        t->cbuf.viewNumSlices = 1;
        GX2InitColorBufferRegs(&t->cbuf);
    }
    t->target = target;
    t->width = width;
    t->height = height;
    t->pitch = (int)s->pitch;
    return true;
}

bool WiiuGx2_TexCreate(WiiuGx2Tex* t, int width, int height, bool target, bool wrap) {
    memset(t, 0, sizeof(*t));
    /* CPU textures are linear rows the CPU writes; render targets use the GPU's own tiling. */
    return InitTexture(t, NULL, width, height, target, wrap, !target);
}

bool WiiuGx2_TexWrapTarget(WiiuGx2Tex* t, void* image, int width, int height, int pitchBytes) {
    memset(t, 0, sizeof(*t));
    if (!InitTexture(t, image, width, height, true, false, true)) return false;
    if (t->pitch * 4 != pitchBytes) {
        fprintf(stderr, "[GX2] canvas pitch %d bytes, expected %d\n", pitchBytes, t->pitch * 4);
        return false;
    }
    return true;
}

void WiiuGx2_TexDestroy(WiiuGx2Tex* t) {
    if (t->ownsMem) free(t->tex.surface.image);
    memset(t, 0, sizeof(*t));
}

void WiiuGx2_TexCpuWritten(const WiiuGx2Tex* t, size_t offset, size_t bytes) {
    uint8_t* p = (uint8_t*)t->tex.surface.image + offset;
    DCFlushRange(p, bytes);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, p, bytes);
}

const WiiuGx2Tex* WiiuGx2_WhiteTexture(void) { return &sWhite; }

/* ---- Device ---- */

bool WiiuGx2_Init(void) {
    if (sReady) return true;
    sCtx = (GX2ContextState*)memalign(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
    if (!sCtx) return false;
    memset(sCtx, 0, sizeof(*sCtx));
    GX2SetupContextStateEx(sCtx, TRUE);
    if (!LoadShaders()) {
        fprintf(stderr, "[GX2] cannot load the quad program\n");
        return false;
    }
    for (int i = 0; i < ARENAS; ++i) {
        sArena[i] = (Vertex*)memalign(GX2_VERTEX_BUFFER_ALIGNMENT, ARENA_VERTICES * sizeof(Vertex));
        if (!sArena[i]) {
            fprintf(stderr, "[GX2] out of memory for vertices\n");
            return false;
        }
    }
    if (!WiiuGx2_TexCreate(&sWhite, 8, 8, false, false)) return false;
    uint16_t* white = (uint16_t*)WiiuGx2_TexPixels(&sWhite);
    for (int i = 0; i < sWhite.pitch * 8; ++i) white[i] = 0xFFFFu;
    WiiuGx2_TexCpuWritten(&sWhite, 0, (size_t)sWhite.pitch * 8 * 2);
    sReady = true;
    return true;
}

bool WiiuGx2_Ready(void) { return sReady; }

void WiiuGx2_Shutdown(void) {
    if (!sReady) return;
    WiiuGx2_WaitIdle();
    sReady = false;
}

static void SetProjection(int width, int height) {
    /* Columns C0..C3: clip = C0 * x + C1 * y + C3, target pixels with (0, 0) the top-left. */
    const float m[16] = {
        2.0f / (float)width, 0.0f, 0.0f, 0.0f, 0.0f, -2.0f / (float)height, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, 1.0f,
    };
    GX2SetVertexUniformReg(sUniformProjection, 16, m);
}

void WiiuGx2_BeginFrame(void) {
    if (!sReady || sInFrame) return;
    sArenaIndex = (sArenaIndex + 1) % ARENAS;
    if (sArenaStamp[sArenaIndex]) GX2WaitTimeStamp(sArenaStamp[sArenaIndex]);
    sCursor = sBatchStart = 0;
    GX2SetContextState(sCtx);
    GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_REGISTER);
    GX2SetFetchShader(&sFetchShader);
    GX2SetVertexShader(sVertexShader);
    GX2SetPixelShader(sPixelShader);
    GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_NEVER);
    GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
    sStateValid = false;
    sTarget = NULL;
    sInFrame = true;
}

void WiiuGx2_EndFrame(void) {
    if (!sInFrame) return;
    if (sTarget) WiiuGx2_EndTarget();
    GX2Flush();
    sLastStamp = GX2GetLastSubmittedTimeStamp();
    sArenaStamp[sArenaIndex] = sLastStamp;
    sInFrame = false;
}

void WiiuGx2_WaitIdle(void) {
    if (sLastStamp) GX2WaitTimeStamp(sLastStamp);
}

void WiiuGx2_BeginTarget(WiiuGx2Tex* t) {
    if (!sInFrame) return;
    if (sTarget) WiiuGx2_EndTarget();
    sTarget = t;
    GX2SetColorBuffer(&t->cbuf, GX2_RENDER_TARGET_0);
    GX2SetViewport(0.0f, 0.0f, (float)t->width, (float)t->height, 0.0f, 1.0f);
    GX2SetScissor(0, 0, (uint32_t)t->width, (uint32_t)t->height);
    SetProjection(t->width, t->height);
    sStateValid = false;
}

void WiiuGx2_EndTarget(void) {
    if (!sTarget) return;
    WiiuGx2_Flush();
    /* What was drawn leaves the colour buffer's cache, and no texture cache holds the old
     * pixels, before anything samples it. */
    GX2Invalidate((GX2InvalidateMode)(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE),
                  sTarget->tex.surface.image, sTarget->tex.surface.imageSize);
    sTarget = NULL;
}

/* ---- Drawing ---- */

WiiuGx2State WiiuGx2_PlainState(const WiiuGx2Tex* tex) {
    WiiuGx2State s;
    memset(&s, 0, sizeof(s));
    s.tex = tex;
    s.blend = WIIU_GX2_BLEND_OPAQUE;
    s.mul[0] = s.mul[1] = s.mul[2] = 1.0f;
    s.alpha = 1.0f;
    s.alphaTest = true;
    return s;
}

static void ApplyPass(const WiiuGx2State* s, bool addPass) {
    const GX2Texture* tex = addPass ? &s->tex->maskTex : &s->tex->tex;
    GX2SetPixelTexture(tex, sSamplerLocation);
    GX2SetPixelSampler(&s->tex->sampler, sSamplerLocation);
    GX2SetAlphaTest(s->alphaTest ? TRUE : FALSE, GX2_COMPARE_FUNC_GREATER, 0.0f);
    if (addPass) {
        /* dst + add, where the texel is opaque (the mask view's rgb is its alpha). */
        GX2SetColorControl(GX2_LOGIC_OP_COPY, 0xFF, FALSE, TRUE);
        GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_BLEND_FACTOR, GX2_BLEND_MODE_ONE,
                           GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_ZERO, GX2_BLEND_MODE_ONE,
                           GX2_BLEND_COMBINE_MODE_ADD);
        const float k = s->blend == WIIU_GX2_BLEND_ALPHA ? s->alpha : 1.0f;
        GX2SetBlendConstantColor(s->add[0] * k, s->add[1] * k, s->add[2] * k, 1.0f);
        return;
    }
    const bool plainMul = s->mul[0] == 1.0f && s->mul[1] == 1.0f && s->mul[2] == 1.0f;
    switch (s->blend) {
        case WIIU_GX2_BLEND_REPLACE:
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
            return;
        case WIIU_GX2_BLEND_FILL:
            if (s->alpha >= 1.0f) {
                GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
                return;
            }
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0xFF, FALSE, TRUE);
            GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_SRC_ALPHA, GX2_BLEND_MODE_INV_SRC_ALPHA,
                               GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_ZERO, GX2_BLEND_MODE_ONE,
                               GX2_BLEND_COMBINE_MODE_ADD);
            return;
        case WIIU_GX2_BLEND_OPAQUE:
            if (plainMul) {
                GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
                return;
            }
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0xFF, FALSE, TRUE);
            GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_BLEND_FACTOR, GX2_BLEND_MODE_ZERO,
                               GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ZERO,
                               GX2_BLEND_COMBINE_MODE_ADD);
            GX2SetBlendConstantColor(s->mul[0], s->mul[1], s->mul[2], 1.0f);
            return;
        case WIIU_GX2_BLEND_GBA:
            /* GBATEK: out = min(31, src * EVA/16 + dst * EVB/16); EVA is in mul. */
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0xFF, FALSE, TRUE);
            GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_BLEND_FACTOR, GX2_BLEND_MODE_CONSTANT_ALPHA,
                               GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_ZERO, GX2_BLEND_MODE_ONE,
                               GX2_BLEND_COMBINE_MODE_ADD);
            GX2SetBlendConstantColor(s->mul[0], s->mul[1], s->mul[2], s->alpha);
            return;
        case WIIU_GX2_BLEND_ALPHA:
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0xFF, FALSE, TRUE);
            GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_BLEND_FACTOR, GX2_BLEND_MODE_INV_CONSTANT_ALPHA,
                               GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_ZERO, GX2_BLEND_MODE_ONE,
                               GX2_BLEND_COMBINE_MODE_ADD);
            GX2SetBlendConstantColor(s->mul[0] * s->alpha, s->mul[1] * s->alpha, s->mul[2] * s->alpha, s->alpha);
            return;
    }
}

void WiiuGx2_Flush(void) {
    if (!sInFrame || sCursor == sBatchStart || !sStateValid || !sTarget) {
        sBatchStart = sCursor;
        return;
    }
    Vertex* first = sArena[sArenaIndex] + sBatchStart;
    const uint32_t count = sCursor - sBatchStart;
    const uint32_t bytes = count * (uint32_t)sizeof(Vertex);
    DCFlushRange(first, bytes);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, first, bytes);
    GX2SetAttribBuffer(0, bytes, sizeof(Vertex), first);
    ApplyPass(&sState, false);
    GX2DrawEx(GX2_PRIMITIVE_MODE_QUADS, count, 0, 1);
    if (sState.blend != WIIU_GX2_BLEND_REPLACE && sState.blend != WIIU_GX2_BLEND_FILL &&
        (sState.add[0] != 0.0f || sState.add[1] != 0.0f || sState.add[2] != 0.0f)) {
        ApplyPass(&sState, true);
        GX2DrawEx(GX2_PRIMITIVE_MODE_QUADS, count, 0, 1);
    }
    sBatchStart = sCursor;
}

void WiiuGx2_SetState(const WiiuGx2State* state) {
    if (sStateValid && memcmp(state, &sState, sizeof(sState)) == 0) return;
    WiiuGx2_Flush();
    sState = *state;
    sStateValid = true;
}

/* Room for `n` vertices in this frame's arena. */
static Vertex* Reserve(uint32_t n) {
    if (sCursor + n > ARENA_VERTICES) {
        /* Out of room: draw what is queued, wait for the GPU, start the arena again. */
        WiiuGx2_Flush();
        GX2DrawDone();
        sCursor = sBatchStart = 0;
    }
    Vertex* v = sArena[sArenaIndex] + sCursor;
    sCursor += n;
    return v;
}

static inline void PutVertex(Vertex* v, float x, float y, float u, float vv, const float rgba[4]) {
    v->x = x;
    v->y = y;
    v->u = u;
    v->v = vv;
    v->r = rgba[0];
    v->g = rgba[1];
    v->b = rgba[2];
    v->a = rgba[3];
}

static const float kWhite[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

void WiiuGx2_Quad(const float x[4], const float y[4], const float u[4], const float v[4]) {
    if (!sInFrame || !sTarget) return;
    Vertex* q = Reserve(4);
    for (int i = 0; i < 4; ++i) PutVertex(&q[i], x[i], y[i], u[i], v[i], kWhite);
}

void WiiuGx2_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
    if (!sInFrame || !sTarget) return;
    Vertex* q = Reserve(4);
    PutVertex(&q[0], x, y, u0, v0, kWhite);
    PutVertex(&q[1], x, y + h, u0, v1, kWhite);
    PutVertex(&q[2], x + w, y + h, u1, v1, kWhite);
    PutVertex(&q[3], x + w, y, u1, v0, kWhite);
}

void WiiuGx2_FillRect(float x, float y, float w, float h, const float rgba[4]) {
    if (!sInFrame || !sTarget || w <= 0.0f || h <= 0.0f) return;
    WiiuGx2State s = WiiuGx2_PlainState(&sWhite);
    s.blend = WIIU_GX2_BLEND_FILL;
    s.alpha = rgba[3] >= 1.0f ? 1.0f : 0.5f; /* only whether it blends: the alpha is per vertex */
    s.alphaTest = false;
    WiiuGx2_SetState(&s);
    Vertex* q = Reserve(4);
    PutVertex(&q[0], x, y, 0.5f, 0.5f, rgba);
    PutVertex(&q[1], x, y + h, 0.5f, 0.5f, rgba);
    PutVertex(&q[2], x + w, y + h, 0.5f, 0.5f, rgba);
    PutVertex(&q[3], x + w, y, 0.5f, 0.5f, rgba);
}

void WiiuGx2_Clip(int x0, int y0, int x1, int y1) {
    if (!sTarget) return;
    WiiuGx2_Flush();
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sTarget->width) x1 = sTarget->width;
    if (y1 > sTarget->height) y1 = sTarget->height;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    GX2SetScissor((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0));
}

void WiiuGx2_ClipNone(void) {
    if (!sTarget) return;
    WiiuGx2_Flush();
    GX2SetScissor(0, 0, (uint32_t)sTarget->width, (uint32_t)sTarget->height);
}

#endif /* __WIIU__ */
