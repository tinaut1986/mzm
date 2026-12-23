/* The PS Vita's GPU: see vita_gxm.h. */
#ifdef __vita__

#include "vita_gxm.h"
#include "vita_support.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/display.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/shacccg.h>
#include <psp2/common_dialog.h>

#define LOG(...) do { fprintf(stderr, "[GXM] " __VA_ARGS__); fprintf(stderr, "\n"); } while (0)

enum { DISPLAY_BUFFERS = 3, ARENA_SLOTS = 3, MAX_TARGETS = 8 };
enum { MAX_QUADS = 16384 };
static const uint32_t kStride = VITA_GXM_DISPLAY_W;
static const size_t kPatcherSize = 256 * 1024;
static const size_t kPatcherUsse = 256 * 1024;
static const size_t kArenaSlotBytes = 4 * 1024 * 1024;

typedef struct { void* address; } DisplayData;

static bool sReady;
static SceGxmContext* sContext;
static SceGxmShaderPatcher* sPatcher;
static void* sContextHost;
static VitaGxmBlock sVdmRing, sVertexRing, sFragmentRing, sFragmentUsseRing;
static VitaGxmBlock sDisplay[DISPLAY_BUFFERS];
static SceGxmColorSurface sSurface[DISPLAY_BUFFERS];
static SceGxmSyncObject* sSync[DISPLAY_BUFFERS];
static VitaGxmBlock sDepth;
static SceGxmDepthStencilSurface sDepthSurface;
static VitaGxmBlock sPatcherBuffer, sPatcherVertexUsse, sPatcherFragmentUsse;
static int sBack = 0, sFront = DISPLAY_BUFFERS - 1;
static struct { uint32_t w, h; SceGxmRenderTarget* target; } sTargets[MAX_TARGETS];
static int sTargetCount;
static volatile unsigned int* sNotification;
static uint32_t sSubmitted;
static VitaGxmBlock sArena[ARENA_SLOTS];
static size_t sArenaUsed;
static int sArenaSlot;
static bool sInScene, sInDisplayScene;
static int sRunQuads, sRunCapacity; /* see the drawing section */
static int sSceneW, sSceneH;
static bool sCommonDialog; /* a system dialog (the IME's) draws over each frame */

/* ---- memory ---- */

VitaGxmBlock VitaGxm_Alloc(size_t size, bool cdram, bool gpuWrite, const char* name) {
    VitaGxmBlock block = { NULL, 0, -1 };
    for (int pass = 0; pass < 2; ++pass) {
        const bool video = (pass == 0) ? cdram : !cdram;
        const size_t align = video ? 256 * 1024 : 4 * 1024;
        const size_t rounded = (size + align - 1) & ~(align - 1);
        const int uid = sceKernelAllocMemBlock(name, video ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW
                                                           : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                               rounded, NULL);
        if (uid < 0) continue;
        void* cpu = NULL;
        sceKernelGetMemBlockBase(uid, &cpu);
        const unsigned attribs = SCE_GXM_MEMORY_ATTRIB_READ | (gpuWrite ? SCE_GXM_MEMORY_ATTRIB_WRITE : 0);
        if (sceGxmMapMemory(cpu, rounded, (SceGxmMemoryAttribFlags)attribs) < 0) {
            sceKernelFreeMemBlock(uid);
            continue;
        }
        block.cpu = cpu;
        block.size = rounded;
        block.uid = uid;
        return block;
    }
    LOG("%s: no memory for %u bytes", name, (unsigned)size);
    return block;
}

void VitaGxm_Free(VitaGxmBlock* block) {
    if (block->uid >= 0) {
        sceGxmUnmapMemory(block->cpu);
        sceKernelFreeMemBlock(block->uid);
    }
    block->cpu = NULL;
    block->size = 0;
    block->uid = -1;
}

static VitaGxmBlock AllocUsse(size_t size, bool fragment, unsigned* offset, const char* name) {
    VitaGxmBlock block = { NULL, 0, -1 };
    const size_t rounded = (size + 4095) & ~(size_t)4095;
    const int uid = sceKernelAllocMemBlock(name, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, rounded, NULL);
    if (uid < 0) return block;
    void* cpu = NULL;
    sceKernelGetMemBlockBase(uid, &cpu);
    const int rc = fragment ? sceGxmMapFragmentUsseMemory(cpu, rounded, offset)
                            : sceGxmMapVertexUsseMemory(cpu, rounded, offset);
    if (rc < 0) {
        sceKernelFreeMemBlock(uid);
        return block;
    }
    block.cpu = cpu;
    block.size = rounded;
    block.uid = uid;
    return block;
}

static void DisplayCallback(const void* callbackData) {
    const DisplayData* data = (const DisplayData*)callbackData;
    SceDisplayFrameBuf frame;
    memset(&frame, 0, sizeof(frame));
    frame.size = sizeof(frame);
    frame.base = data->address;
    frame.pitch = kStride;
    frame.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    frame.width = VITA_GXM_DISPLAY_W;
    frame.height = VITA_GXM_DISPLAY_H;
    sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
}

static void* PatcherAlloc(void* user, SceSize size) { (void)user; return malloc(size); }
static void PatcherFree(void* user, void* mem) { (void)user; free(mem); }

/* ---- the shader compiler (the console's own, loaded on demand) ---- */

static bool sCompilerTried, sCompilerLoaded;
static const char* sCompileSource;
static SceShaccCgSourceFile sCompileFile;

static SceShaccCgSourceFile* CompilerOpenFile(const char* fileName, const SceShaccCgSourceLocation* includedFrom,
                                              const SceShaccCgCompileOptions* options, const char** errorString) {
    (void)includedFrom; (void)options;
    if (!sCompileSource) {
        *errorString = "no source";
        return NULL;
    }
    sCompileFile.fileName = fileName;
    sCompileFile.text = sCompileSource;
    sCompileFile.size = (SceUInt32)strlen(sCompileSource);
    return &sCompileFile;
}
static void CompilerReleaseFile(const SceShaccCgSourceFile* file, const SceShaccCgCompileOptions* options) {
    (void)file; (void)options;
}
static void* CompilerMalloc(unsigned int size) { return malloc(size); }

static bool LoadCompiler(void) {
    if (sCompilerTried) return sCompilerLoaded;
    sCompilerTried = true;
    const SceUID module = sceKernelLoadStartModule("ur0:data/libshacccg.suprx", 0, NULL, 0, NULL, NULL);
    if (module < 0) {
        LOG("the shader compiler ur0:data/libshacccg.suprx did not load (0x%08x)", (unsigned)module);
        return false;
    }
    sceShaccCgSetDefaultAllocator(CompilerMalloc, free);
    sCompilerLoaded = true;
    return true;
}

static SceGxmProgram* CompileHere(const char* name, const char* source, bool fragment) {
    if (!LoadCompiler()) return NULL;
    SceShaccCgCallbackList callbacks;
    sceShaccCgInitializeCallbackList(&callbacks, SCE_SHACCCG_TRIVIAL);
    callbacks.openFile = CompilerOpenFile;
    callbacks.releaseFile = CompilerReleaseFile;
    SceShaccCgCompileOptions options;
    sceShaccCgInitializeCompileOptions(&options);
    options.mainSourceFile = name;
    options.targetProfile = fragment ? SCE_SHACCCG_PROFILE_FP : SCE_SHACCCG_PROFILE_VP;
    options.entryFunctionName = "main";
    options.locale = SCE_SHACCCG_ENGLISH;
    options.useFx = 1;
    options.optimizationLevel = 3;
    options.useFastmath = 1;
    options.useFastint = 1;
    sCompileSource = source;
    const SceShaccCgCompileOutput* output = sceShaccCgCompileProgram(&options, &callbacks, 0);
    sCompileSource = NULL;
    if (!output) {
        LOG("%s: the compiler gave no output", name);
        return NULL;
    }
    for (int i = 0; i < output->diagnosticCount; ++i) {
        const SceShaccCgDiagnosticMessage* m = &output->diagnostics[i];
        LOG("%s:%u: %s", name, m->location ? (unsigned)m->location->lineNumber : 0u, m->message);
    }
    SceGxmProgram* program = NULL;
    if (output->programData && output->programSize) {
        program = (SceGxmProgram*)malloc(output->programSize);
        if (program) {
            memcpy(program, output->programData, output->programSize);
            if (sceGxmProgramCheck(program) < 0) {
                free(program);
                program = NULL;
            }
        }
    }
    sceShaccCgDestroyCompileOutput(output);
    return program;
}

/* SceShaccCg needs far more stack than the main thread has to spare. */
typedef struct { const char* name; const char* source; bool fragment; SceGxmProgram* result; } CompileJob;

static int CompileThread(SceSize args, void* argp) {
    (void)args;
    CompileJob* job = *(CompileJob**)argp;
    job->result = CompileHere(job->name, job->source, job->fragment);
    return 0;
}

static SceGxmProgram* Compile(const char* name, const char* source, bool fragment) {
    CompileJob job = { name, source, fragment, NULL };
    CompileJob* jobPtr = &job;
    const SceUID thread = sceKernelCreateThread("mzm_shacccg", CompileThread, 0x10000100, 1024 * 1024, 0, 0, NULL);
    if (thread < 0) return NULL;
    sceKernelStartThread(thread, sizeof(jobPtr), &jobPtr);
    sceKernelWaitThreadEnd(thread, NULL, NULL);
    sceKernelDeleteThread(thread);
    return job.result;
}

static uint64_t SourceHash(const char* source, bool fragment) {
    uint64_t h = 0xcbf29ce484222325ull;
    h = (h ^ (uint64_t)(fragment ? 'F' : 'V')) * 0x100000001b3ull;
    for (const unsigned char* p = (const unsigned char*)source; *p; ++p) h = (h ^ *p) * 0x100000001b3ull;
    return h;
}

static SceGxmProgram* ReadProgram(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    SceGxmProgram* program = size > 0 ? (SceGxmProgram*)malloc((size_t)size) : NULL;
    if (program && fread(program, 1, (size_t)size, f) != (size_t)size) {
        free(program);
        program = NULL;
    }
    fclose(f);
    if (program && sceGxmProgramCheck(program) < 0) {
        free(program);
        program = NULL;
    }
    return program;
}

static SceGxmProgram* LoadProgram(const char* name, const char* source, bool fragment) {
    const unsigned long long hash = (unsigned long long)SourceHash(source, fragment);
    char shipped[96], cached[128];
    snprintf(shipped, sizeof(shipped), "app0:shaders/%016llx.gxp", hash);
    snprintf(cached, sizeof(cached), VITA_DATA_DIR "/shaders/%016llx.gxp", hash);
    SceGxmProgram* program = ReadProgram(shipped);
    if (program) return program;
    program = ReadProgram(cached);
    if (program) return program;
    program = Compile(name, source, fragment);
    if (!program) {
        LOG("%s: no program (not shipped, not cached, not compiled)", name);
        return NULL;
    }
    sceIoMkdir(VITA_DATA_DIR "/shaders", 0777);
    FILE* f = fopen(cached, "wb");
    if (f) {
        fwrite(program, 1, sceGxmProgramGetSize(program), f);
        fclose(f);
    }
    LOG("%s compiled -> %016llx.gxp", name, hash);
    return program;
}

/* ---- the quad program ----
 * A release ships these compiled (platform/pc/vita/shaders, named by the hash of the source):
 * changing a source here means compiling it again on a Vita and replacing its .gxp there, or
 * players without the compiler get no picture. See platform/pc/vita/shaders/README.md. */

static const char kVertexSource[] =
    "void main(float2 aPos, float2 aUv, uniform float4 uScreen,\n"
    "          out float4 oPos : POSITION, out float2 oUv : TEXCOORD0)\n"
    "{\n"
    "    oPos = float4(aPos.x * uScreen.x + uScreen.z, aPos.y * uScreen.y + uScreen.w, 0.5f, 1.0f);\n"
    "    oUv = aUv;\n"
    "}\n";

static const char kFragmentSource[] =
    "float4 main(float2 vUv : TEXCOORD0, uniform sampler2D tex : TEXUNIT0,\n"
    "            uniform float4 uMul, uniform float4 uAdd, uniform float4 uRef) : COLOR\n"
    "{\n"
    "    float4 c = tex2D(tex, vUv);\n"
    "    if (c.a < uRef.x) discard;\n"
    "    return float4(c.rgb * uMul.rgb + uAdd.rgb, uMul.a + c.a * uAdd.a);\n"
    "}\n";

typedef struct { float x, y, u, v; } QuadVertex;

static SceGxmProgram* sVertexGxp;
static SceGxmProgram* sFragmentGxp;
static SceGxmShaderPatcherId sVertexId, sFragmentId;
static SceGxmVertexProgram* sVertexProgram;
static SceGxmFragmentProgram* sFragmentProgram[VITA_GXM_BLEND_COUNT];
static const SceGxmProgramParameter *sParamScreen, *sParamMul, *sParamAdd, *sParamRef;
static VitaGxmBlock sIndexMem;
static uint16_t* sIndices;
static VitaGxmBlock sWhiteMem;
static SceGxmTexture sWhiteTex;

static bool MakeFragment(VitaGxmBlend blend) {
    SceGxmBlendInfo info;
    memset(&info, 0, sizeof(info));
    info.colorMask = SCE_GXM_COLOR_MASK_ALL;
    info.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    info.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    info.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO; /* the target keeps its alpha */
    info.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    if (blend == VITA_GXM_BLEND_GBA) {
        info.colorSrc = SCE_GXM_BLEND_FACTOR_ONE;
        info.colorDst = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    } else {
        info.colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
        info.colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(sPatcher, sFragmentId, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                            SCE_GXM_MULTISAMPLE_NONE,
                                                            blend == VITA_GXM_BLEND_OPAQUE ? NULL : &info, sVertexGxp,
                                                            &sFragmentProgram[blend]);
    if (rc < 0) LOG("fragment program for blend %d (0x%08x)", (int)blend, (unsigned)rc);
    return rc >= 0;
}

static bool MakeProgram(void) {
    sVertexGxp = LoadProgram("quad_v.cg", kVertexSource, false);
    sFragmentGxp = LoadProgram("quad_f.cg", kFragmentSource, true);
    if (!sVertexGxp || !sFragmentGxp) return false;
    if (sceGxmShaderPatcherRegisterProgram(sPatcher, sVertexGxp, &sVertexId) < 0 ||
        sceGxmShaderPatcherRegisterProgram(sPatcher, sFragmentGxp, &sFragmentId) < 0)
        return false;
    const SceGxmProgramParameter* aPos = sceGxmProgramFindParameterByName(sVertexGxp, "aPos");
    const SceGxmProgramParameter* aUv = sceGxmProgramFindParameterByName(sVertexGxp, "aUv");
    sParamScreen = sceGxmProgramFindParameterByName(sVertexGxp, "uScreen");
    sParamMul = sceGxmProgramFindParameterByName(sFragmentGxp, "uMul");
    sParamAdd = sceGxmProgramFindParameterByName(sFragmentGxp, "uAdd");
    sParamRef = sceGxmProgramFindParameterByName(sFragmentGxp, "uRef");
    if (!aPos || !aUv || !sParamScreen || !sParamMul || !sParamAdd || !sParamRef) {
        LOG("the quad program lacks a parameter");
        return false;
    }
    SceGxmVertexAttribute attrs[2];
    attrs[0].streamIndex = 0;
    attrs[0].offset = 0;
    attrs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[0].componentCount = 2;
    attrs[0].regIndex = (unsigned short)sceGxmProgramParameterGetResourceIndex(aPos);
    attrs[1].streamIndex = 0;
    attrs[1].offset = 8;
    attrs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[1].componentCount = 2;
    attrs[1].regIndex = (unsigned short)sceGxmProgramParameterGetResourceIndex(aUv);
    SceGxmVertexStream stream;
    stream.stride = sizeof(QuadVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(sPatcher, sVertexId, attrs, 2, &stream, 1, &sVertexProgram) < 0)
        return false;
    for (int b = 0; b < VITA_GXM_BLEND_COUNT; ++b)
        if (!MakeFragment((VitaGxmBlend)b)) return false;

    /* 6 indices a quad, 4 vertices a quad: one buffer for any run of quads
     * that starts at a multiple of 4 vertices. */
    sIndexMem = VitaGxm_Alloc(MAX_QUADS * 6 * sizeof(uint16_t), false, false, "mzm_indices");
    if (!sIndexMem.cpu) return false;
    sIndices = (uint16_t*)sIndexMem.cpu;
    for (int q = 0; q < MAX_QUADS; ++q) {
        uint16_t* i = sIndices + q * 6;
        const uint16_t v = (uint16_t)(q * 4);
        i[0] = v; i[1] = (uint16_t)(v + 1); i[2] = (uint16_t)(v + 2);
        i[3] = v; i[4] = (uint16_t)(v + 2); i[5] = (uint16_t)(v + 3);
    }

    sWhiteMem = VitaGxm_Alloc(8 * 8 * 4, false, false, "mzm_white");
    if (!sWhiteMem.cpu) return false;
    memset(sWhiteMem.cpu, 0xFF, 8 * 8 * 4);
    sceGxmTextureInitLinear(&sWhiteTex, sWhiteMem.cpu, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, 8, 8, 0);
    sceGxmTextureSetMinFilter(&sWhiteTex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&sWhiteTex, SCE_GXM_TEXTURE_FILTER_POINT);
    return true;
}

/* ---- device ---- */

bool VitaGxm_Init(void) {
    if (sReady) return true;
    SceGxmInitializeParams params;
    memset(&params, 0, sizeof(params));
    params.displayQueueMaxPendingCount = DISPLAY_BUFFERS - 1;
    params.displayQueueCallback = DisplayCallback;
    params.displayQueueCallbackDataSize = sizeof(DisplayData);
    params.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
    int rc = sceGxmInitialize(&params);
    if (rc < 0) {
        LOG("sceGxmInitialize failed (0x%08x)", (unsigned)rc);
        return false;
    }
    sNotification = sceGxmGetNotificationRegion();
    *sNotification = 0;

    sVdmRing = VitaGxm_Alloc(SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE, false, false, "mzm_vdm");
    sVertexRing = VitaGxm_Alloc(SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE, false, false, "mzm_vertex");
    sFragmentRing = VitaGxm_Alloc(SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE, false, false, "mzm_fragment");
    unsigned fragmentUsseOffset = 0;
    sFragmentUsseRing = AllocUsse(SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE, true, &fragmentUsseOffset, "mzm_fusse");
    sContextHost = malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    if (!sVdmRing.cpu || !sVertexRing.cpu || !sFragmentRing.cpu || !sFragmentUsseRing.cpu || !sContextHost) return false;
    SceGxmContextParams cp;
    memset(&cp, 0, sizeof(cp));
    cp.hostMem = sContextHost;
    cp.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    cp.vdmRingBufferMem = sVdmRing.cpu;
    cp.vdmRingBufferMemSize = SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE;
    cp.vertexRingBufferMem = sVertexRing.cpu;
    cp.vertexRingBufferMemSize = SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE;
    cp.fragmentRingBufferMem = sFragmentRing.cpu;
    cp.fragmentRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE;
    cp.fragmentUsseRingBufferMem = sFragmentUsseRing.cpu;
    cp.fragmentUsseRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE;
    cp.fragmentUsseRingBufferOffset = fragmentUsseOffset;
    rc = sceGxmCreateContext(&cp, &sContext);
    if (rc < 0) {
        LOG("sceGxmCreateContext failed (0x%08x)", (unsigned)rc);
        return false;
    }

    for (int i = 0; i < DISPLAY_BUFFERS; ++i) {
        sDisplay[i] = VitaGxm_Alloc(4 * kStride * VITA_GXM_DISPLAY_H, true, true, "mzm_display");
        if (!sDisplay[i].cpu) return false;
        memset(sDisplay[i].cpu, 0, 4 * kStride * VITA_GXM_DISPLAY_H);
        sceGxmColorSurfaceInit(&sSurface[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                               SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                               VITA_GXM_DISPLAY_W, VITA_GXM_DISPLAY_H, kStride, sDisplay[i].cpu);
        sceGxmSyncObjectCreate(&sSync[i]);
    }
    const uint32_t depthW = (VITA_GXM_DISPLAY_W + SCE_GXM_TILE_SIZEX - 1) & ~(SCE_GXM_TILE_SIZEX - 1);
    const uint32_t depthH = (VITA_GXM_DISPLAY_H + SCE_GXM_TILE_SIZEY - 1) & ~(SCE_GXM_TILE_SIZEY - 1);
    sDepth = VitaGxm_Alloc(4 * depthW * depthH, false, true, "mzm_depth");
    if (!sDepth.cpu) return false;
    sceGxmDepthStencilSurfaceInit(&sDepthSurface, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
                                  SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, depthW, sDepth.cpu, NULL);

    sPatcherBuffer = VitaGxm_Alloc(kPatcherSize, false, true, "mzm_patcher");
    unsigned vertexUsseOffset = 0, patcherFragmentUsseOffset = 0;
    sPatcherVertexUsse = AllocUsse(kPatcherUsse, false, &vertexUsseOffset, "mzm_patcher_vusse");
    sPatcherFragmentUsse = AllocUsse(kPatcherUsse, true, &patcherFragmentUsseOffset, "mzm_patcher_fusse");
    if (!sPatcherBuffer.cpu || !sPatcherVertexUsse.cpu || !sPatcherFragmentUsse.cpu) return false;
    SceGxmShaderPatcherParams pp;
    memset(&pp, 0, sizeof(pp));
    pp.hostAllocCallback = PatcherAlloc;
    pp.hostFreeCallback = PatcherFree;
    pp.bufferMem = sPatcherBuffer.cpu;
    pp.bufferMemSize = sPatcherBuffer.size;
    pp.vertexUsseMem = sPatcherVertexUsse.cpu;
    pp.vertexUsseMemSize = sPatcherVertexUsse.size;
    pp.vertexUsseOffset = vertexUsseOffset;
    pp.fragmentUsseMem = sPatcherFragmentUsse.cpu;
    pp.fragmentUsseMemSize = sPatcherFragmentUsse.size;
    pp.fragmentUsseOffset = patcherFragmentUsseOffset;
    rc = sceGxmShaderPatcherCreate(&pp, &sPatcher);
    if (rc < 0) {
        LOG("sceGxmShaderPatcherCreate failed (0x%08x)", (unsigned)rc);
        return false;
    }

    for (int i = 0; i < ARENA_SLOTS; ++i) {
        sArena[i] = VitaGxm_Alloc(kArenaSlotBytes, false, false, "mzm_arena");
        if (!sArena[i].cpu) return false;
    }
    if (!MakeProgram()) {
        LOG("the quad program could not be made");
        return false;
    }
    sReady = true;
    LOG("up, %dx%d, %d display buffers", VITA_GXM_DISPLAY_W, VITA_GXM_DISPLAY_H, DISPLAY_BUFFERS);
    return true;
}

bool VitaGxm_Ready(void) { return sReady; }
SceGxmContext* VitaGxm_Context(void) { return sContext; }

void VitaGxm_Shutdown(void) {
    if (!sReady) return;
    sceGxmFinish(sContext);
    sceGxmDisplayQueueFinish();
    sReady = false;
}

uint32_t VitaGxm_Submitted(void) { return sSubmitted; }

static uint32_t Completed(void) { return sNotification ? *sNotification : sSubmitted; }

static uint64_t sPerfWaitUs[3]; /* for PortGpuVita_PerfReport: arena, display queue, begin scene */
uint64_t VitaGxm_PerfWaitUs(int which) { const uint64_t v = sPerfWaitUs[which]; sPerfWaitUs[which] = 0; return v; }

static void WaitCompleted(uint32_t frame) {
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    while ((int32_t)(Completed() - frame) < 0) sceKernelDelayThread(100);
    sPerfWaitUs[0] += sceKernelGetProcessTimeWide() - t0;
}

void VitaGxm_WaitIdle(void) { WaitCompleted(sSubmitted); }

void* VitaGxm_FrameAlloc(size_t bytes, size_t align) {
    const size_t at = (sArenaUsed + align - 1) & ~(align - 1);
    if (at + bytes > sArena[sArenaSlot].size) return NULL;
    sArenaUsed = at + bytes;
    return (uint8_t*)sArena[sArenaSlot].cpu + at;
}

static SceGxmRenderTarget* RenderTarget(uint32_t width, uint32_t height) {
    for (int i = 0; i < sTargetCount; ++i)
        if (sTargets[i].w == width && sTargets[i].h == height) return sTargets[i].target;
    if (sTargetCount == MAX_TARGETS) return NULL;
    SceGxmRenderTargetParams params;
    memset(&params, 0, sizeof(params));
    params.width = (uint16_t)width;
    params.height = (uint16_t)height;
    params.scenesPerFrame = 8;
    params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    params.driverMemBlock = -1;
    SceGxmRenderTarget* target = NULL;
    const int rc = sceGxmCreateRenderTarget(&params, &target);
    if (rc < 0) {
        LOG("render target %ux%u failed (0x%08x)", (unsigned)width, (unsigned)height, (unsigned)rc);
        return NULL;
    }
    sTargets[sTargetCount].w = width;
    sTargets[sTargetCount].h = height;
    sTargets[sTargetCount].target = target;
    ++sTargetCount;
    return target;
}

bool VitaGxm_TargetCreate(VitaGxmTarget* t, int width, int height, bool wrap, const char* name) {
    memset(t, 0, sizeof(*t));
    t->mem = VitaGxm_Alloc((size_t)width * height * 4, true, true, name);
    if (!t->mem.cpu) return false;
    memset(t->mem.cpu, 0, (size_t)width * height * 4);
    t->width = width;
    t->height = height;
    sceGxmColorSurfaceInit(&t->surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                           SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, (uint32_t)width,
                           (uint32_t)height, (uint32_t)width, t->mem.cpu);
    sceGxmTextureInitLinear(&t->tex, t->mem.cpu, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, (uint32_t)width, (uint32_t)height, 0);
    sceGxmTextureSetMinFilter(&t->tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&t->tex, SCE_GXM_TEXTURE_FILTER_POINT);
    const SceGxmTextureAddrMode mode = wrap ? SCE_GXM_TEXTURE_ADDR_REPEAT : SCE_GXM_TEXTURE_ADDR_CLAMP;
    sceGxmTextureSetUAddrMode(&t->tex, mode);
    sceGxmTextureSetVAddrMode(&t->tex, mode);
    t->target = RenderTarget((uint32_t)width, (uint32_t)height);
    return t->target != NULL;
}

/* ---- scenes ---- */

static void SceneState(int width, int height) {
    const float halfW = (float)width * 0.5f, halfH = (float)height * 0.5f;
    sceGxmSetViewportEnable(sContext, SCE_GXM_VIEWPORT_ENABLED);
    sceGxmSetViewport(sContext, halfW, halfW, halfH, -halfH, 0.5f, 0.5f);
    sceGxmSetRegionClip(sContext, SCE_GXM_REGION_CLIP_OUTSIDE, 0, 0, (unsigned)(width - 1), (unsigned)(height - 1));
    sceGxmSetCullMode(sContext, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(sContext, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(sContext, SCE_GXM_DEPTH_WRITE_DISABLED);
    sSceneW = width;
    sSceneH = height;
    sInScene = true;
}

void VitaGxm_BeginTargetScene(VitaGxmTarget* t) {
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    sceGxmBeginScene(sContext, 0, t->target, NULL, NULL, NULL, &t->surface, NULL);
    sPerfWaitUs[2] += sceKernelGetProcessTimeWide() - t0;
    SceneState(t->width, t->height);
}

void VitaGxm_BeginDisplayScene(void) {
    sceGxmBeginScene(sContext, 0, RenderTarget(VITA_GXM_DISPLAY_W, VITA_GXM_DISPLAY_H), NULL, NULL, sSync[sBack],
                     &sSurface[sBack], &sDepthSurface);
    SceneState(VITA_GXM_DISPLAY_W, VITA_GXM_DISPLAY_H);
    sInDisplayScene = true;
}

bool VitaGxm_InDisplayScene(void) { return sInDisplayScene; }

void VitaGxm_SetCommonDialog(bool on) { sCommonDialog = on; }

void VitaGxm_EndScene(void) {
    VitaGxm_Flush();
    sceGxmEndScene(sContext, NULL, NULL);
    sInScene = false;
}

void VitaGxm_EndDisplay(void) {
    VitaGxm_Flush();
    const SceGxmNotification done = { sNotification, sSubmitted + 1 };
    sceGxmEndScene(sContext, NULL, &done);
    sInScene = false;
    sInDisplayScene = false;
    if (sCommonDialog) {
        /* The system draws its dialog into the frame just finished, before it is queued. */
        SceCommonDialogUpdateParam up;
        memset(&up, 0, sizeof(up));
        up.renderTarget.colorFormat = SCE_GXM_COLOR_FORMAT_A8B8G8R8;
        up.renderTarget.surfaceType = SCE_GXM_COLOR_SURFACE_LINEAR;
        up.renderTarget.width = VITA_GXM_DISPLAY_W;
        up.renderTarget.height = VITA_GXM_DISPLAY_H;
        up.renderTarget.strideInPixels = kStride;
        up.renderTarget.colorSurfaceData = sDisplay[sBack].cpu;
        up.renderTarget.depthSurfaceData = sDepth.cpu;
        up.displaySyncObject = sSync[sBack];
        sceCommonDialogUpdate(&up);
    }
    sceGxmPadHeartbeat(&sSurface[sBack], sSync[sBack]);
    const DisplayData data = { sDisplay[sBack].cpu };
    const SceUInt64 tq = sceKernelGetProcessTimeWide();
    sceGxmDisplayQueueAddEntry(sSync[sFront], sSync[sBack], &data);
    sPerfWaitUs[1] += sceKernelGetProcessTimeWide() - tq;
    sFront = sBack;
    sBack = (sBack + 1) % DISPLAY_BUFFERS;
    ++sSubmitted;
    /* The next arena slot was last written for frame sSubmitted - ARENA_SLOTS + 1. */
    sArenaSlot = (int)(sSubmitted % ARENA_SLOTS);
    sArenaUsed = 0;
    sRunCapacity = 0;
    sRunQuads = 0;
    if (sSubmitted >= ARENA_SLOTS) WaitCompleted(sSubmitted - ARENA_SLOTS + 1);
}

/* ---- drawing ---- */

static VitaGxmState sState;
static bool sStateSet;
static QuadVertex* sRunVerts; /* this run's vertices, in the arena */

VitaGxmState VitaGxm_PlainState(const SceGxmTexture* tex) {
    VitaGxmState s;
    s.tex = tex;
    s.blend = VITA_GXM_BLEND_OPAQUE;
    s.mul[0] = s.mul[1] = s.mul[2] = 1.0f;
    s.mul[3] = 0.0f;
    s.add[0] = s.add[1] = s.add[2] = 0.0f;
    s.add[3] = 1.0f;
    s.alphaRef = 0.5f;
    return s;
}

const SceGxmTexture* VitaGxm_WhiteTexture(void) { return &sWhiteTex; }

void VitaGxm_Flush(void) {
    if (sRunQuads == 0 || !sStateSet) {
        sRunQuads = 0;
        return;
    }
    sceGxmSetVertexProgram(sContext, sVertexProgram);
    sceGxmSetFragmentProgram(sContext, sFragmentProgram[sState.blend]);
    void* buffer = NULL;
    sceGxmReserveVertexDefaultUniformBuffer(sContext, &buffer);
    const float screen[4] = { 2.0f / (float)sSceneW, -2.0f / (float)sSceneH, -1.0f, 1.0f };
    sceGxmSetUniformDataF(buffer, sParamScreen, 0, 4, screen);
    sceGxmReserveFragmentDefaultUniformBuffer(sContext, &buffer);
    const float ref[4] = { sState.alphaRef, 0.0f, 0.0f, 0.0f };
    sceGxmSetUniformDataF(buffer, sParamMul, 0, 4, sState.mul);
    sceGxmSetUniformDataF(buffer, sParamAdd, 0, 4, sState.add);
    sceGxmSetUniformDataF(buffer, sParamRef, 0, 4, ref);
    sceGxmSetFragmentTexture(sContext, 0, sState.tex);
    sceGxmSetVertexStream(sContext, 0, sRunVerts);
    sceGxmDraw(sContext, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, sIndices, (unsigned)sRunQuads * 6u);
    sRunVerts += sRunQuads * 4;
    sRunCapacity -= sRunQuads;
    sRunQuads = 0;
}

void VitaGxm_SetState(const VitaGxmState* state) {
    if (sStateSet && memcmp(state, &sState, sizeof(sState)) == 0) return;
    VitaGxm_Flush();
    sState = *state;
    sStateSet = true;
}

static QuadVertex* NextQuad(void) {
    if (sRunQuads > 0 && sRunQuads >= sRunCapacity) VitaGxm_Flush();
    if (sRunCapacity <= 0 || sRunQuads >= sRunCapacity) {
        enum { CHUNK = 1024 };
        sRunVerts = (QuadVertex*)VitaGxm_FrameAlloc(CHUNK * 4 * sizeof(QuadVertex), 16);
        sRunCapacity = sRunVerts ? CHUNK : 0;
        sRunQuads = 0;
        if (!sRunVerts) return NULL;
    }
    return sRunVerts + sRunQuads++ * 4;
}

void VitaGxm_Quad(const float x[4], const float y[4], const float u[4], const float v[4]) {
    QuadVertex* q = NextQuad();
    if (!q) return;
    for (int k = 0; k < 4; ++k) {
        q[k].x = x[k];
        q[k].y = y[k];
        q[k].u = u[k];
        q[k].v = v[k];
    }
}

void VitaGxm_Rect(float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
    const float xs[4] = { x, x, x + w, x + w };
    const float ys[4] = { y, y + h, y + h, y };
    const float us[4] = { u0, u0, u1, u1 };
    const float vs[4] = { v0, v1, v1, v0 };
    VitaGxm_Quad(xs, ys, us, vs);
}

void VitaGxm_FillRect(float x, float y, float w, float h, const float rgba[4]) {
    VitaGxmState s = VitaGxm_PlainState(&sWhiteTex);
    s.blend = rgba[3] >= 1.0f ? VITA_GXM_BLEND_OPAQUE : VITA_GXM_BLEND_ALPHA;
    s.mul[0] = s.mul[1] = s.mul[2] = 0.0f;
    s.mul[3] = rgba[3];
    s.add[0] = rgba[0];
    s.add[1] = rgba[1];
    s.add[2] = rgba[2];
    s.add[3] = 0.0f;
    VitaGxm_SetState(&s);
    VitaGxm_Rect(x, y, w, h, 0.25f, 0.25f, 0.75f, 0.75f);
}

void VitaGxm_Clip(int x0, int y0, int x1, int y1, bool insideOnly) {
    VitaGxm_Flush();
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sSceneW) x1 = sSceneW;
    if (y1 > sSceneH) y1 = sSceneH;
    if (x1 <= x0 || y1 <= y0) {
        if (insideOnly) /* nothing inside: clip everything away */
            sceGxmSetRegionClip(sContext, SCE_GXM_REGION_CLIP_ALL, 0, 0, 0, 0);
        else
            VitaGxm_ClipNone();
        return;
    }
    sceGxmSetRegionClip(sContext, insideOnly ? SCE_GXM_REGION_CLIP_OUTSIDE : SCE_GXM_REGION_CLIP_INSIDE,
                        (unsigned)x0, (unsigned)y0, (unsigned)(x1 - 1), (unsigned)(y1 - 1));
}

void VitaGxm_ClipNone(void) {
    VitaGxm_Flush();
    sceGxmSetRegionClip(sContext, SCE_GXM_REGION_CLIP_OUTSIDE, 0, 0, (unsigned)(sSceneW - 1), (unsigned)(sSceneH - 1));
}

void VitaGxm_DrawSoftFrame(const uint32_t* pixels, int width, int height, float x, float y, float w, float h) {
    const int stride = (width + 7) & ~7;
    uint32_t* copy = (uint32_t*)VitaGxm_FrameAlloc((size_t)stride * height * 4, 16);
    if (!copy) return;
    for (int row = 0; row < height; ++row) memcpy(copy + (size_t)row * stride, pixels + (size_t)row * width, (size_t)width * 4);
    /* A texture header lives as long as the draw that reads it: in the arena too. */
    SceGxmTexture* tex = (SceGxmTexture*)VitaGxm_FrameAlloc(sizeof(SceGxmTexture), 16);
    if (!tex) return;
    sceGxmTextureInitLinearStrided(tex, copy, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, (uint32_t)width, (uint32_t)height,
                                   (uint32_t)stride * 4);
    sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
    VitaGxmState s = VitaGxm_PlainState(tex);
    s.alphaRef = 0.0f;
    VitaGxm_SetState(&s);
    VitaGxm_Rect(x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f);
    VitaGxm_Flush();
}

const SceGxmTexture* VitaGxm_SoftTexture(const uint32_t* pixels, int width, int height) {
    const int stride = (width + 7) & ~7;
    uint32_t* copy = (uint32_t*)VitaGxm_FrameAlloc((size_t)stride * height * 4, 16);
    SceGxmTexture* tex = (SceGxmTexture*)VitaGxm_FrameAlloc(sizeof(SceGxmTexture), 16);
    if (!copy || !tex) return NULL;
    for (int row = 0; row < height; ++row) memcpy(copy + (size_t)row * stride, pixels + (size_t)row * width, (size_t)width * 4);
    sceGxmTextureInitLinearStrided(tex, copy, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, (uint32_t)width, (uint32_t)height,
                                   (uint32_t)stride * 4);
    sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetUAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return tex;
}

/* A copy of a texture header with bilinear filtering, living as long as this frame's draws. */
static const SceGxmTexture* LinearCopy(const SceGxmTexture* src) {
    SceGxmTexture* tex = (SceGxmTexture*)VitaGxm_FrameAlloc(sizeof(SceGxmTexture), 16);
    if (!tex) return src;
    *tex = *src;
    sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    return tex;
}

/* SHARP's whole-multiple picture: the widest view (WIDE SCALED, about 283x160 GBA pixels) x4. */
enum { PRESCALE_W = 1152, PRESCALE_H = 648 };
static VitaGxmTarget sPrescale;
static bool sPrescaleTried, sPrescaleReady;

VitaGxmScaled VitaGxm_PrepareScaled(const SceGxmTexture* src, int texW, int texH, float sx, float sy, float sw,
                                    float sh, float scale, VitaGxmScaleFilter filter) {
    VitaGxmScaled r = { src, sx / (float)texW, sy / (float)texH, (sx + sw) / (float)texW, (sy + sh) / (float)texH };
    if (!src || filter == VITA_GXM_SCALE_NEAREST) return r;
    const bool whole = fabsf(scale - roundf(scale)) < 0.001f;
    if (filter == VITA_GXM_SCALE_SHARP && whole) return r; /* nearest is already sharp and even */
    if (filter == VITA_GXM_SCALE_SHARP) {
        int k = (int)ceilf(scale);
        while (k > 1 && ((float)k * sw > (float)PRESCALE_W || (float)k * sh > (float)PRESCALE_H)) --k;
        if (!sPrescaleTried) {
            sPrescaleTried = true;
            sPrescaleReady = VitaGxm_TargetCreate(&sPrescale, PRESCALE_W, PRESCALE_H, false, "mzm_prescale");
        }
        if (k > 1 && sPrescaleReady) {
            const float pw = (float)k * sw, ph = (float)k * sh;
            VitaGxm_BeginTargetScene(&sPrescale);
            VitaGxmState s = VitaGxm_PlainState(src);
            s.alphaRef = 0.0f;
            VitaGxm_SetState(&s);
            VitaGxm_Rect(0.0f, 0.0f, pw, ph, r.u0, r.v0, r.u1, r.v1);
            VitaGxm_EndScene();
            r.tex = LinearCopy(&sPrescale.tex);
            r.u0 = 0.0f;
            r.v0 = 0.0f;
            r.u1 = pw / (float)PRESCALE_W;
            r.v1 = ph / (float)PRESCALE_H;
            return r;
        }
    }
    r.tex = LinearCopy(src);
    return r;
}

#endif /* __vita__ */
