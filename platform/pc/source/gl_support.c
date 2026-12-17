/* See gl_support.h. */
#include "gl_support.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- The GL entry points, loaded through SDL (no GL headers or libraries needed) ---- */

#if defined(_WIN32)
#define PCGL_APIENTRY __stdcall
#else
#define PCGL_APIENTRY
#endif

typedef unsigned int GLenum_;
typedef unsigned int GLuint_;
typedef int GLint_;
typedef int GLsizei_;
typedef unsigned char GLboolean_;
typedef float GLfloat_;
typedef char GLchar_;
typedef ptrdiff_t GLsizeiptr_;
typedef ptrdiff_t GLintptr_;
typedef unsigned int GLbitfield_;

enum {
    GL_ZERO_ = 0, GL_ONE_ = 1, GL_TRIANGLES_ = 0x0004,
    GL_SRC_ALPHA_ = 0x0302, GL_ONE_MINUS_SRC_ALPHA_ = 0x0303,
    GL_CULL_FACE_ = 0x0B44, GL_DEPTH_TEST_ = 0x0B71, GL_DITHER_ = 0x0BD0, GL_BLEND_ = 0x0BE2,
    GL_SCISSOR_TEST_ = 0x0C11, GL_UNPACK_ROW_LENGTH_ = 0x0CF2, GL_UNPACK_ALIGNMENT_ = 0x0CF5,
    GL_PACK_ALIGNMENT_ = 0x0D05, GL_TEXTURE_2D_ = 0x0DE1,
    GL_UNSIGNED_BYTE_ = 0x1401, GL_UNSIGNED_INT_ = 0x1405, GL_FLOAT_ = 0x1406,
    GL_RGBA_ = 0x1908, GL_VENDOR_ = 0x1F00, GL_RENDERER_ = 0x1F01, GL_VERSION_ = 0x1F02,
    GL_NEAREST_ = 0x2600, GL_TEXTURE_MAG_FILTER_ = 0x2800, GL_TEXTURE_MIN_FILTER_ = 0x2801,
    GL_TEXTURE_WRAP_S_ = 0x2802, GL_TEXTURE_WRAP_T_ = 0x2803, GL_REPEAT_ = 0x2901,
    GL_COLOR_BUFFER_BIT_ = 0x4000, GL_UNSIGNED_SHORT_5_5_5_1_ = 0x8034, GL_RGB5_A1_ = 0x8057,
    GL_RGBA8_ = 0x8058, GL_CLAMP_TO_EDGE_ = 0x812F, GL_TEXTURE0_ = 0x84C0,
    GL_ARRAY_BUFFER_ = 0x8892, GL_ELEMENT_ARRAY_BUFFER_ = 0x8893, GL_STREAM_DRAW_ = 0x88E0,
    GL_STATIC_DRAW_ = 0x88E4, GL_FRAGMENT_SHADER_ = 0x8B30, GL_VERTEX_SHADER_ = 0x8B31,
    GL_COMPILE_STATUS_ = 0x8B81, GL_LINK_STATUS_ = 0x8B82, GL_FRAMEBUFFER_COMPLETE_ = 0x8CD5,
    GL_COLOR_ATTACHMENT0_ = 0x8CE0, GL_FRAMEBUFFER_ = 0x8D40,
};

#define PCGL_FUNCS(X)                                                                                        \
    X(void, glEnable, (GLenum_ cap))                                                                         \
    X(void, glDisable, (GLenum_ cap))                                                                        \
    X(const unsigned char*, glGetString, (GLenum_ name))                                                     \
    X(GLenum_, glGetError, (void))                                                                           \
    X(void, glViewport, (GLint_ x, GLint_ y, GLsizei_ w, GLsizei_ h))                                        \
    X(void, glScissor, (GLint_ x, GLint_ y, GLsizei_ w, GLsizei_ h))                                         \
    X(void, glClearColor, (GLfloat_ r, GLfloat_ g, GLfloat_ b, GLfloat_ a))                                  \
    X(void, glClear, (GLbitfield_ mask))                                                                     \
    X(void, glBlendFuncSeparate, (GLenum_ sc, GLenum_ dc, GLenum_ sa, GLenum_ da))                          \
    X(void, glPixelStorei, (GLenum_ p, GLint_ v))                                                            \
    X(void, glReadPixels, (GLint_ x, GLint_ y, GLsizei_ w, GLsizei_ h, GLenum_ f, GLenum_ t, void* d))       \
    X(void, glGenTextures, (GLsizei_ n, GLuint_* t))                                                         \
    X(void, glDeleteTextures, (GLsizei_ n, const GLuint_* t))                                                \
    X(void, glBindTexture, (GLenum_ target, GLuint_ t))                                                      \
    X(void, glActiveTexture, (GLenum_ unit))                                                                 \
    X(void, glTexParameteri, (GLenum_ target, GLenum_ p, GLint_ v))                                          \
    X(void, glTexImage2D, (GLenum_ target, GLint_ level, GLint_ ifmt, GLsizei_ w, GLsizei_ h, GLint_ border, \
                           GLenum_ fmt, GLenum_ type, const void* data))                                     \
    X(void, glTexSubImage2D, (GLenum_ target, GLint_ level, GLint_ x, GLint_ y, GLsizei_ w, GLsizei_ h,     \
                              GLenum_ fmt, GLenum_ type, const void* data))                                  \
    X(void, glGenFramebuffers, (GLsizei_ n, GLuint_* f))                                                     \
    X(void, glDeleteFramebuffers, (GLsizei_ n, const GLuint_* f))                                            \
    X(void, glBindFramebuffer, (GLenum_ target, GLuint_ f))                                                  \
    X(void, glFramebufferTexture2D, (GLenum_ target, GLenum_ att, GLenum_ tt, GLuint_ t, GLint_ level))     \
    X(GLenum_, glCheckFramebufferStatus, (GLenum_ target))                                                   \
    X(GLuint_, glCreateShader, (GLenum_ type))                                                               \
    X(void, glShaderSource, (GLuint_ s, GLsizei_ n, const GLchar_* const* src, const GLint_* len))           \
    X(void, glCompileShader, (GLuint_ s))                                                                    \
    X(void, glGetShaderiv, (GLuint_ s, GLenum_ p, GLint_* v))                                                \
    X(void, glGetShaderInfoLog, (GLuint_ s, GLsizei_ n, GLsizei_* len, GLchar_* log))                        \
    X(GLuint_, glCreateProgram, (void))                                                                      \
    X(void, glAttachShader, (GLuint_ p, GLuint_ s))                                                          \
    X(void, glBindAttribLocation, (GLuint_ p, GLuint_ i, const GLchar_* name))                               \
    X(void, glLinkProgram, (GLuint_ p))                                                                      \
    X(void, glGetProgramiv, (GLuint_ p, GLenum_ e, GLint_* v))                                               \
    X(void, glGetProgramInfoLog, (GLuint_ p, GLsizei_ n, GLsizei_* len, GLchar_* log))                       \
    X(void, glUseProgram, (GLuint_ p))                                                                       \
    X(GLint_, glGetUniformLocation, (GLuint_ p, const GLchar_* name))                                        \
    X(void, glUniform1i, (GLint_ loc, GLint_ v))                                                             \
    X(void, glUniform2f, (GLint_ loc, GLfloat_ a, GLfloat_ b))                                               \
    X(void, glGenVertexArrays, (GLsizei_ n, GLuint_* a))                                                     \
    X(void, glBindVertexArray, (GLuint_ a))                                                                  \
    X(void, glGenBuffers, (GLsizei_ n, GLuint_* b))                                                          \
    X(void, glBindBuffer, (GLenum_ target, GLuint_ b))                                                       \
    X(void, glBufferData, (GLenum_ target, GLsizeiptr_ size, const void* data, GLenum_ usage))               \
    X(void, glBufferSubData, (GLenum_ target, GLintptr_ off, GLsizeiptr_ size, const void* data))            \
    X(void, glVertexAttribPointer, (GLuint_ i, GLint_ n, GLenum_ t, GLboolean_ norm, GLsizei_ stride,        \
                                    const void* off))                                                        \
    X(void, glEnableVertexAttribArray, (GLuint_ i))                                                          \
    X(void, glDrawElements, (GLenum_ mode, GLsizei_ count, GLenum_ type, const void* indices))

#define PCGL_DECLARE(ret, name, args) typedef ret(PCGL_APIENTRY* name##_fn) args; static name##_fn p_##name;
PCGL_FUNCS(PCGL_DECLARE)
#undef PCGL_DECLARE

static bool LoadFunctions(void) {
    bool ok = true;
#define PCGL_LOAD(ret, name, args)                                              \
    p_##name = (name##_fn)SDL_GL_GetProcAddress(#name);                        \
    if (!p_##name) {                                                           \
        fprintf(stderr, "[GL] missing %s\n", #name);                            \
        ok = false;                                                            \
    }
    PCGL_FUNCS(PCGL_LOAD)
#undef PCGL_LOAD
    return ok;
}

/* ---- State ---- */

typedef struct Vertex {
    float x, y, u, v;
    float mul[4], add[4];
} Vertex;

enum { MAX_QUADS = 16384 };

static bool sReady;
static SDL_Window* sWindow; /* hidden: only for the context */
static SDL_GLContext sCtx;
static GLuint_ sProgram, sVao, sVbo, sIbo;
static GLint_ sUniScale, sUniTex, sUniAlphaTest;
static Vertex* sVerts;
static int sQuadCount;
static bool sInFrame;
static PcGlTex sWhite;
static PcGlTex* sTarget;
static PcGlState sState;
static bool sStateValid;
static float sVertMul[4], sVertAdd[4]; /* the current state's per-vertex colours */
static char sDescription[256];

static void MakeCurrent(void) {
    if (sCtx && SDL_GL_GetCurrentContext() != sCtx) SDL_GL_MakeCurrent(sWindow, sCtx);
}

/* ---- Shaders ---- */

static const char* kVertexSource =
    "#version 330 core\n"
    "in vec2 aPos;\n"
    "in vec2 aUv;\n"
    "in vec4 aMul;\n"
    "in vec4 aAdd;\n"
    "uniform vec2 uScale;\n"
    "out vec2 vUv;\n"
    "out vec4 vMul;\n"
    "out vec4 vAdd;\n"
    "void main() {\n"
    "    vUv = aUv;\n"
    "    vMul = aMul;\n"
    "    vAdd = aAdd;\n"
    "    gl_Position = vec4(aPos * uScale - 1.0, 0.0, 1.0);\n"
    "}\n";

/* rgb = texel * mul + add; alpha = texel alpha * mul.a + add.a (wiiu_gx2.h's modes in one). */
static const char* kFragmentSource =
    "#version 330 core\n"
    "in vec2 vUv;\n"
    "in vec4 vMul;\n"
    "in vec4 vAdd;\n"
    "uniform sampler2D uTex;\n"
    "uniform int uAlphaTest;\n"
    "out vec4 oColor;\n"
    "void main() {\n"
    "    vec4 t = texture(uTex, vUv);\n"
    "    if (uAlphaTest != 0 && t.a < 0.5) discard;\n"
    "    oColor = vec4(t.rgb * vMul.rgb + vAdd.rgb, t.a * vMul.a + vAdd.a);\n"
    "}\n";

static GLuint_ CompileShader(GLenum_ type, const char* src) {
    GLuint_ s = p_glCreateShader(type);
    GLint_ ok = 0;
    p_glShaderSource(s, 1, &src, NULL);
    p_glCompileShader(s);
    p_glGetShaderiv(s, GL_COMPILE_STATUS_, &ok);
    if (!ok) {
        char log[1024];
        p_glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "[GL] shader: %s\n", log);
        return 0;
    }
    return s;
}

static bool CreateProgram(void) {
    GLuint_ vs = CompileShader(GL_VERTEX_SHADER_, kVertexSource);
    GLuint_ fs = CompileShader(GL_FRAGMENT_SHADER_, kFragmentSource);
    GLint_ ok = 0;
    if (!vs || !fs) return false;
    sProgram = p_glCreateProgram();
    p_glAttachShader(sProgram, vs);
    p_glAttachShader(sProgram, fs);
    p_glBindAttribLocation(sProgram, 0, "aPos");
    p_glBindAttribLocation(sProgram, 1, "aUv");
    p_glBindAttribLocation(sProgram, 2, "aMul");
    p_glBindAttribLocation(sProgram, 3, "aAdd");
    p_glLinkProgram(sProgram);
    p_glGetProgramiv(sProgram, GL_LINK_STATUS_, &ok);
    if (!ok) {
        char log[1024];
        p_glGetProgramInfoLog(sProgram, sizeof(log), NULL, log);
        fprintf(stderr, "[GL] program: %s\n", log);
        return false;
    }
    sUniScale = p_glGetUniformLocation(sProgram, "uScale");
    sUniTex = p_glGetUniformLocation(sProgram, "uTex");
    sUniAlphaTest = p_glGetUniformLocation(sProgram, "uAlphaTest");
    return true;
}

/* ---- Device ---- */

bool PcGl_Init(void) {
    if (sReady) return true;
    SDL_Window* prevWindow = SDL_GL_GetCurrentWindow();
    SDL_GLContext prevCtx = SDL_GL_GetCurrentContext();
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    sWindow = SDL_CreateWindow("mzm-gl", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 16, 16,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (sWindow) sCtx = SDL_GL_CreateContext(sWindow);
    SDL_GL_ResetAttributes(); /* SDL's own renderer makes its contexts with its defaults */
    if (!sWindow || !sCtx) {
        fprintf(stderr, "[GL] no OpenGL 3.3 core context: %s\n", SDL_GetError());
        if (sWindow) SDL_DestroyWindow(sWindow);
        sWindow = NULL;
        sCtx = NULL;
        if (prevCtx) SDL_GL_MakeCurrent(prevWindow, prevCtx);
        return false;
    }
    SDL_GL_MakeCurrent(sWindow, sCtx);
    if (!LoadFunctions() || !CreateProgram()) {
        SDL_GL_DeleteContext(sCtx);
        SDL_DestroyWindow(sWindow);
        sCtx = NULL;
        sWindow = NULL;
        if (prevCtx) SDL_GL_MakeCurrent(prevWindow, prevCtx);
        return false;
    }
    snprintf(sDescription, sizeof(sDescription), "%s / %s / %s", (const char*)p_glGetString(GL_VENDOR_),
             (const char*)p_glGetString(GL_RENDERER_), (const char*)p_glGetString(GL_VERSION_));

    sVerts = (Vertex*)malloc(sizeof(Vertex) * 4u * MAX_QUADS);
    uint32_t* indices = (uint32_t*)malloc(sizeof(uint32_t) * 6u * MAX_QUADS);
    if (!sVerts || !indices) {
        free(indices);
        fprintf(stderr, "[GL] out of memory\n");
        return false;
    }
    for (uint32_t q = 0; q < MAX_QUADS; ++q) {
        /* Corners 0 top-left, 1 bottom-left, 2 bottom-right, 3 top-right. */
        const uint32_t b = q * 4u;
        uint32_t* i = indices + q * 6u;
        i[0] = b; i[1] = b + 1; i[2] = b + 2;
        i[3] = b; i[4] = b + 2; i[5] = b + 3;
    }
    p_glGenVertexArrays(1, &sVao);
    p_glBindVertexArray(sVao);
    p_glGenBuffers(1, &sVbo);
    p_glGenBuffers(1, &sIbo);
    p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER_, sIbo);
    p_glBufferData(GL_ELEMENT_ARRAY_BUFFER_, (GLsizeiptr_)(sizeof(uint32_t) * 6u * MAX_QUADS), indices, GL_STATIC_DRAW_);
    free(indices);
    p_glBindBuffer(GL_ARRAY_BUFFER_, sVbo);
    p_glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(sizeof(Vertex) * 4u * MAX_QUADS), NULL, GL_STREAM_DRAW_);
    p_glVertexAttribPointer(0, 2, GL_FLOAT_, 0, sizeof(Vertex), (const void*)offsetof(Vertex, x));
    p_glVertexAttribPointer(1, 2, GL_FLOAT_, 0, sizeof(Vertex), (const void*)offsetof(Vertex, u));
    p_glVertexAttribPointer(2, 4, GL_FLOAT_, 0, sizeof(Vertex), (const void*)offsetof(Vertex, mul));
    p_glVertexAttribPointer(3, 4, GL_FLOAT_, 0, sizeof(Vertex), (const void*)offsetof(Vertex, add));
    for (GLuint_ a = 0; a < 4; ++a) p_glEnableVertexAttribArray(a);

    p_glDisable(GL_DEPTH_TEST_);
    p_glDisable(GL_CULL_FACE_);
    p_glDisable(GL_DITHER_);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT_, 2);
    p_glPixelStorei(GL_PACK_ALIGNMENT_, 4);
    p_glUseProgram(sProgram);
    p_glUniform1i(sUniTex, 0);
    p_glActiveTexture(GL_TEXTURE0_);

    sReady = true;
    if (!PcGl_TexCreate(&sWhite, 8, 8, false, false)) {
        sReady = false;
        return false;
    }
    for (int i = 0; i < 64; ++i) sWhite.cpu[i] = 0xFFFFu;
    PcGl_TexUpload(&sWhite, 0, 8);
    fprintf(stderr, "[GL] %s\n", sDescription);
    return true;
}

bool PcGl_Ready(void) { return sReady; }
const char* PcGl_Description(void) { return sDescription; }

void PcGl_Shutdown(void) {
    if (!sReady) return;
    sReady = false;
    SDL_GL_DeleteContext(sCtx);
    SDL_DestroyWindow(sWindow);
    sCtx = NULL;
    sWindow = NULL;
    free(sVerts);
    sVerts = NULL;
}

/* ---- Textures ---- */

bool PcGl_TexCreate(PcGlTex* t, int width, int height, bool target, bool wrap) {
    memset(t, 0, sizeof(*t));
    if (!sReady) return false;
    MakeCurrent();
    t->width = width;
    t->height = height;
    t->target = target;
    if (!target) {
        t->cpu = (uint16_t*)calloc((size_t)width * (size_t)height, sizeof(uint16_t));
        if (!t->cpu) return false;
    }
    p_glGenTextures(1, &t->tex);
    p_glBindTexture(GL_TEXTURE_2D_, t->tex);
    p_glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MIN_FILTER_, GL_NEAREST_);
    p_glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MAG_FILTER_, GL_NEAREST_);
    p_glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_S_, wrap ? GL_REPEAT_ : GL_CLAMP_TO_EDGE_);
    p_glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_T_, wrap ? GL_REPEAT_ : GL_CLAMP_TO_EDGE_);
    if (target) {
        void* zero = calloc((size_t)width * (size_t)height, 4);
        p_glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGBA8_, width, height, 0, GL_RGBA_, GL_UNSIGNED_BYTE_, zero);
        free(zero);
        p_glGenFramebuffers(1, &t->fbo);
        p_glBindFramebuffer(GL_FRAMEBUFFER_, t->fbo);
        p_glFramebufferTexture2D(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_TEXTURE_2D_, t->tex, 0);
        const GLenum_ status = p_glCheckFramebufferStatus(GL_FRAMEBUFFER_);
        p_glBindFramebuffer(GL_FRAMEBUFFER_, 0);
        if (status != GL_FRAMEBUFFER_COMPLETE_) {
            fprintf(stderr, "[GL] framebuffer %dx%d incomplete (0x%X)\n", width, height, status);
            PcGl_TexDestroy(t);
            return false;
        }
    } else {
        p_glTexImage2D(GL_TEXTURE_2D_, 0, GL_RGB5_A1_, width, height, 0, GL_RGBA_, GL_UNSIGNED_SHORT_5_5_5_1_, t->cpu);
    }
    sStateValid = false;
    return p_glGetError() == 0;
}

void PcGl_TexDestroy(PcGlTex* t) {
    if (sReady) {
        MakeCurrent();
        if (t->fbo) p_glDeleteFramebuffers(1, &t->fbo);
        if (t->tex) p_glDeleteTextures(1, &t->tex);
    }
    free(t->cpu);
    memset(t, 0, sizeof(*t));
    sStateValid = false;
}

void PcGl_TexUpload(const PcGlTex* t, int y0, int rows) {
    if (!sReady || !t->cpu || rows <= 0) return;
    MakeCurrent();
    if (sInFrame) PcGl_Flush(); /* draws queued before the change see the old texels */
    p_glBindTexture(GL_TEXTURE_2D_, t->tex);
    p_glTexSubImage2D(GL_TEXTURE_2D_, 0, 0, y0, t->width, rows, GL_RGBA_, GL_UNSIGNED_SHORT_5_5_5_1_,
                      t->cpu + (size_t)y0 * (size_t)t->width);
    sStateValid = false;
}

const PcGlTex* PcGl_WhiteTexture(void) { return &sWhite; }

/* ---- Frames and targets ---- */

void PcGl_BeginFrame(void) {
    if (!sReady || sInFrame) return;
    MakeCurrent();
    p_glUseProgram(sProgram);
    p_glBindVertexArray(sVao);
    p_glBindBuffer(GL_ARRAY_BUFFER_, sVbo);
    sQuadCount = 0;
    sStateValid = false;
    sTarget = NULL;
    sInFrame = true;
}

void PcGl_EndFrame(void) {
    if (!sInFrame) return;
    if (sTarget) PcGl_EndTarget();
    sInFrame = false;
}

void PcGl_BeginTarget(PcGlTex* t) {
    if (!sInFrame || !t->fbo) return;
    if (sTarget) PcGl_EndTarget();
    sTarget = t;
    p_glBindFramebuffer(GL_FRAMEBUFFER_, t->fbo);
    p_glViewport(0, 0, t->width, t->height);
    p_glDisable(GL_SCISSOR_TEST_);
    p_glUniform2f(sUniScale, 2.0f / (float)t->width, 2.0f / (float)t->height);
    sStateValid = false;
}

void PcGl_EndTarget(void) {
    if (!sTarget) return;
    PcGl_Flush();
    p_glDisable(GL_SCISSOR_TEST_);
    p_glBindFramebuffer(GL_FRAMEBUFFER_, 0);
    sTarget = NULL;
}

/* ---- Drawing ---- */

PcGlState PcGl_PlainState(const PcGlTex* tex) {
    PcGlState s;
    memset(&s, 0, sizeof(s));
    s.tex = tex;
    s.blend = PC_GL_BLEND_OPAQUE;
    s.mul[0] = s.mul[1] = s.mul[2] = 1.0f;
    s.alpha = 1.0f;
    s.alphaTest = true;
    return s;
}

/* What only the GL state holds (texture, blend, alpha test); mul and add go with the vertices. */
static bool SameGlState(const PcGlState* a, const PcGlState* b) {
    if (a->tex != b->tex || a->blend != b->blend || a->alphaTest != b->alphaTest) return false;
    /* FILL and ALPHA blend or not by their alpha. */
    if ((a->blend == PC_GL_BLEND_FILL) && ((a->alpha >= 1.0f) != (b->alpha >= 1.0f))) return false;
    return true;
}

static void ApplyGlState(const PcGlState* s) {
    p_glBindTexture(GL_TEXTURE_2D_, s->tex->tex);
    p_glUniform1i(sUniAlphaTest, s->alphaTest ? 1 : 0);
    switch (s->blend) {
        case PC_GL_BLEND_OPAQUE:
        case PC_GL_BLEND_REPLACE:
            p_glDisable(GL_BLEND_);
            break;
        case PC_GL_BLEND_GBA:
            /* GBATEK: out = min(31, src * EVA/16 + dst * EVB/16); EVA is in mul and add. */
            p_glEnable(GL_BLEND_);
            p_glBlendFuncSeparate(GL_ONE_, GL_SRC_ALPHA_, GL_ZERO_, GL_ONE_);
            break;
        case PC_GL_BLEND_FILL:
            if (s->alpha >= 1.0f) {
                p_glDisable(GL_BLEND_);
                break;
            }
            /* fall through */
        case PC_GL_BLEND_ALPHA:
            p_glEnable(GL_BLEND_);
            p_glBlendFuncSeparate(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_, GL_ZERO_, GL_ONE_);
            break;
    }
}

void PcGl_Flush(void) {
    if (!sInFrame || sQuadCount == 0) return;
    if (!sTarget || !sStateValid) {
        sQuadCount = 0;
        return;
    }
    ApplyGlState(&sState);
    const GLsizeiptr_ bytes = (GLsizeiptr_)(sizeof(Vertex) * 4u * (unsigned)sQuadCount);
    /* Orphan the buffer: the driver hands a fresh one while the GPU still reads the old. */
    p_glBufferData(GL_ARRAY_BUFFER_, (GLsizeiptr_)(sizeof(Vertex) * 4u * MAX_QUADS), NULL, GL_STREAM_DRAW_);
    p_glBufferSubData(GL_ARRAY_BUFFER_, 0, bytes, sVerts);
    p_glDrawElements(GL_TRIANGLES_, sQuadCount * 6, GL_UNSIGNED_INT_, (const void*)0);
    sQuadCount = 0;
}

void PcGl_SetState(const PcGlState* s) {
    if (!sStateValid || !SameGlState(s, &sState)) {
        PcGl_Flush();
        sStateValid = true;
    }
    sState = *s;
    /* The per-vertex colours (gl_support.h's modes). */
    for (int i = 0; i < 3; ++i) {
        sVertMul[i] = s->mul[i];
        sVertAdd[i] = s->add[i];
    }
    switch (s->blend) {
        case PC_GL_BLEND_OPAQUE:
        case PC_GL_BLEND_REPLACE:
            sVertMul[3] = 1.0f;
            sVertAdd[3] = 0.0f;
            break;
        case PC_GL_BLEND_GBA:
        case PC_GL_BLEND_ALPHA:
        case PC_GL_BLEND_FILL:
            sVertMul[3] = 0.0f;
            sVertAdd[3] = s->alpha;
            break;
    }
}

static Vertex* Reserve(void) {
    if (sQuadCount >= MAX_QUADS) PcGl_Flush();
    return sVerts + (size_t)sQuadCount++ * 4u;
}

static inline void PutVertex(Vertex* v, float x, float y, float u, float vv) {
    v->x = x;
    v->y = y;
    v->u = u;
    v->v = vv;
    memcpy(v->mul, sVertMul, sizeof(sVertMul));
    memcpy(v->add, sVertAdd, sizeof(sVertAdd));
}

void PcGl_Quad(const float x[4], const float y[4], const float u[4], const float v[4]) {
    if (!sInFrame || !sTarget) return;
    Vertex* q = Reserve();
    for (int i = 0; i < 4; ++i) PutVertex(&q[i], x[i], y[i], u[i], v[i]);
}

void PcGl_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
    if (!sInFrame || !sTarget) return;
    Vertex* q = Reserve();
    PutVertex(&q[0], x, y, u0, v0);
    PutVertex(&q[1], x, y + h, u0, v1);
    PutVertex(&q[2], x + w, y + h, u1, v1);
    PutVertex(&q[3], x + w, y, u1, v0);
}

void PcGl_FillRect(float x, float y, float w, float h, const float rgba[4]) {
    if (!sInFrame || !sTarget || w <= 0.0f || h <= 0.0f) return;
    PcGlState s = PcGl_PlainState(&sWhite);
    s.blend = PC_GL_BLEND_FILL;
    s.mul[0] = rgba[0];
    s.mul[1] = rgba[1];
    s.mul[2] = rgba[2];
    s.alpha = rgba[3];
    s.alphaTest = false;
    PcGl_SetState(&s);
    PcGl_Rect(x, y, w, h, 0.5f, 0.5f, 0.5f, 0.5f);
}

void PcGl_Clip(int x0, int y0, int x1, int y1) {
    if (!sTarget) return;
    PcGl_Flush();
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sTarget->width) x1 = sTarget->width;
    if (y1 > sTarget->height) y1 = sTarget->height;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    p_glEnable(GL_SCISSOR_TEST_);
    /* Rows are not flipped (gl_support.h): target row y is GL's window row y. */
    p_glScissor(x0, y0, x1 - x0, y1 - y0);
}

void PcGl_ClipNone(void) {
    if (!sTarget) return;
    PcGl_Flush();
    p_glDisable(GL_SCISSOR_TEST_);
}

bool PcGl_ReadPixels(const PcGlTex* t, int x, int y, int w, int h, uint32_t* out) {
    if (!sReady || !t->fbo) return false;
    MakeCurrent();
    if (sInFrame) PcGl_Flush();
    p_glBindFramebuffer(GL_FRAMEBUFFER_, t->fbo);
    p_glReadPixels(x, y, w, h, GL_RGBA_, GL_UNSIGNED_BYTE_, out);
    p_glBindFramebuffer(GL_FRAMEBUFFER_, sTarget ? sTarget->fbo : 0);
    return p_glGetError() == 0;
}
