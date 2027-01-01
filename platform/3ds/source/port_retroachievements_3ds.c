/* RetroAchievements for the 3DS port, on top of rcheevos.
 *
 * rcheevos owns everything that used to be hand-written here: the trigger
 * language, the login and session handling, the unlock queue and the
 * hardcore rules.  What is left in this file is the three things only the
 * port can supply -- how to reach the network, where GBA memory really is,
 * and what an unlock should look like on screen -- plus the accessors the
 * bottom-screen UI reads.
 *
 * Threading: every rc_client call is made from the main thread.  HTTP runs
 * on a worker thread, but its responses are queued and handed back to
 * rcheevos from Port_RA_Update, so rc_client callbacks -- including the ones
 * that fire toasts and rebuild the achievement list -- never run off-thread.
 */

#include "port_retroachievements_3ds.h"
#include "port_ra_memory.h"
#include "port_bottom_ui.h"    /* Port_BottomUI_Language */
#include "port_updater_3ds.h" /* MZM_PORT_VERSION_LABEL */
#include "port_debug_tools.h" /* PORT_DEBUG_TOOLS_ACTIVE */

#include "rc_client.h"

/* RA_CURL_PORT: the PS Vita, the Wii U and the PC with a network (platform/pc, PORT_PC_NET) run the same
 * libcurl and pthreads code; the 3DS has its own (httpc, libctru threads). */
#if defined(__vita__) || defined(__WIIU__) || defined(PORT_PC_NET)
#define RA_CURL_PORT 1
#endif
#ifdef __vita__
#include <curl/curl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#elif defined(__WIIU__)
#include <curl/curl.h>
#include <SDL.h>
#include <pthread.h>
#elif defined(PORT_PC_NET)
#include "pc_net.h" /* libcurl, opened at run time */
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#else
#include <3ds.h>
#include <citro2d.h>
#include <zlib.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h> /* strcasecmp, for the title sort */

#include "md5.h"
#include <sys/stat.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#ifdef __WIIU__
#define STBI_NO_THREAD_LOCALS /* an RPX has no TLS relocations; only the worker decodes */
#endif
#include "stb_image.h"
#include "port_paths.h"

/* ========================================================================= */
/* Platform layer: the 3DS (libctru, citro2d) or the PS Vita                  */
/* ========================================================================= */

/* The PS Vita build (platform/pc, OS_TARGET=vita) runs this same file: libcurl
 * for the network, pthreads for the worker, the system's IME dialog for the
 * login (frontend_vita.c), and the toast drawn over the game by the frontend
 * (Port_RA_RenderToastOverlayVita). Colours keep citro2d's layout (R in the low
 * byte), which the bundled badges are stored in. */
#ifdef __vita__
#define RA_COLOR(r, g, b, a) \
    ((uint32_t)(uint8_t)(r) | ((uint32_t)(uint8_t)(g) << 8) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(a) << 24))
#define RA_PLATFORM_NAME "PS Vita"
#define RA_USER_AGENT_FMT "MZMVita/%s (PS Vita)"
typedef pthread_mutex_t RaLock;
static void RaLock_Init(RaLock* lock) { pthread_mutex_init(lock, NULL); }
static void RaLock_Lock(RaLock* lock) { pthread_mutex_lock(lock); }
static void RaLock_Unlock(RaLock* lock) { pthread_mutex_unlock(lock); }
static void RaSleepMs(unsigned ms) { sceKernelDelayThread(ms * 1000u); }
static uint64_t RaNowMs(void) { return (uint64_t)(sceKernelGetProcessTimeWide() / 1000u); }
/* frontend_vita.c */
extern void PortRaVita_FillRect(float x, float y, float w, float h, uint32_t color);
extern bool Frontend_Vita_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap);
/* port_updater_console.c: the network, shared with the updater. */
extern bool PortVitaNet_Acquire(void);
extern void PortVitaNet_Release(void);
#define RaNet_Acquire PortVitaNet_Acquire
#define RaNet_Release PortVitaNet_Release
#define RaTextInput Frontend_Vita_TextInput
static void RaRect(float x, float y, float depth, float w, float h, uint32_t color) {
    (void)depth;
    PortRaVita_FillRect(x, y, w, h, color);
}
#elif defined(__WIIU__)
/* The Wii U: the toast over the game on the TV (screens_pc.c), the login with the console's keyboard
 * (frontend_sdl.c), the network shared with the updater and the web guide (port_updater_console.c). */
#define RA_COLOR(r, g, b, a) \
    ((uint32_t)(uint8_t)(r) | ((uint32_t)(uint8_t)(g) << 8) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(a) << 24))
#define RA_PLATFORM_NAME "Wii U"
#define RA_USER_AGENT_FMT "MZMWiiU/%s (Wii U)"
typedef pthread_mutex_t RaLock;
static void RaLock_Init(RaLock* lock) { pthread_mutex_init(lock, NULL); }
static void RaLock_Lock(RaLock* lock) { pthread_mutex_lock(lock); }
static void RaLock_Unlock(RaLock* lock) { pthread_mutex_unlock(lock); }
static void RaSleepMs(unsigned ms) { SDL_Delay(ms); }
static uint64_t RaNowMs(void) { return SDL_GetTicks64(); }
extern void Screens_FillOverlayRect(float x, float y, float w, float h, uint32_t color); /* screens_pc.c */
extern bool Frontend_WiiU_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap);
extern void PortWiiuNet_Acquire(void);
extern void PortWiiuNet_Release(void);
static bool RaNet_Acquire(void) {
    PortWiiuNet_Acquire();
    return true;
}
#define RaNet_Release PortWiiuNet_Release
#define RaTextInput Frontend_WiiU_TextInput
static void RaRect(float x, float y, float depth, float w, float h, uint32_t color) {
    (void)depth;
    Screens_FillOverlayRect(x, y, w, h, color);
}
#elif defined(PORT_PC_NET)
/* The PC (Linux): the system's clock, the toast over the game drawn by screens_pc.c, the login typed in
 * the frontend's text box (frontend_sdl.c), the network from pc_net.c. */
#define RA_COLOR(r, g, b, a) \
    ((uint32_t)(uint8_t)(r) | ((uint32_t)(uint8_t)(g) << 8) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(a) << 24))
#define RA_PLATFORM_NAME "PC"
#define RA_USER_AGENT_FMT "MZMPC/%s (Linux)"
typedef pthread_mutex_t RaLock;
static void RaLock_Init(RaLock* lock) { pthread_mutex_init(lock, NULL); }
static void RaLock_Lock(RaLock* lock) { pthread_mutex_lock(lock); }
static void RaLock_Unlock(RaLock* lock) { pthread_mutex_unlock(lock); }
static void RaSleepMs(unsigned ms) { usleep(ms * 1000u); }
static uint64_t RaNowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
extern void Screens_FillOverlayRect(float x, float y, float w, float h, uint32_t color); /* screens_pc.c */
extern bool Frontend_Pc_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap);
#define RaNet_Acquire PortPcNet_Acquire
#define RaNet_Release PortPcNet_Release
#define RaTextInput Frontend_Pc_TextInput
static void RaRect(float x, float y, float depth, float w, float h, uint32_t color) {
    (void)depth;
    Screens_FillOverlayRect(x, y, w, h, color);
}
#else
#define RA_COLOR(r, g, b, a) C2D_Color32((r), (g), (b), (a))
#define RA_PLATFORM_NAME "3DS"
#define RA_USER_AGENT_FMT "MZM3DS/%s (Nintendo 3DS)"
typedef LightLock RaLock;
static void RaLock_Init(RaLock* lock) { LightLock_Init(lock); }
static void RaLock_Lock(RaLock* lock) { LightLock_Lock(lock); }
static void RaLock_Unlock(RaLock* lock) { LightLock_Unlock(lock); }
static void RaSleepMs(unsigned ms) { svcSleepThread((s64)ms * 1000000LL); }
static uint64_t RaNowMs(void) { return osGetTime(); }
static void RaRect(float x, float y, float depth, float w, float h, uint32_t color) {
    C2D_DrawRectSolid(x, y, depth, w, h, color);
}
#endif

/* The whole ROM is already in memory; the RA hash for a GBA game is just its
 * MD5, so the game is identified from that rather than from a hardcoded ID
 * and the server decides which set applies. RetroAchievements currently maps
 * four ROM hashes onto one game for this title, so the regional dumps share a
 * set, but nothing here depends on that staying true. See port/port_rom.h. */
extern unsigned char* gRomData;
extern unsigned int gRomSize;
extern unsigned char* gRomDataRaw; /* the file's own bytes: gRomData is in host order on a big-endian host */


#define RA_LOG_PATH   PORT_DEBUG_DIR "/retroachievements.log"

/* Server-call queue sizes; see the async section below. */
#define RA_MAX_PENDING   8
#define RA_REQUEST_MAX   1024
/* A response buffer starts at RA_RESPONSE_MIN and grows as needed: an
 * achievement set can be over 64 KB. */
#define RA_RESPONSE_MIN  (64u << 10)
#define RA_RESPONSE_MAX  (4u << 20)

static rc_client_t* sClient = NULL;

static bool sRAEnabled = false;
/* Off unless the player turned it on last session (restored from config) and
 * the build allows it. Never defaults on: a fresh install is softcore. */
static bool sRAHardcore = false;
static bool sRANotifSound = true;
/* false = unlock toast on the bottom screen (default), true = top screen. */
static bool sRANotifyTop = false;
static char sRAUsername[64] = "";
static char sRAToken[64] = "";
static RetroAchievementsStatus sRAStatus = RA_STATUS_DISABLED;
static char sLastStatusMsg[64] = "";

typedef struct {
    bool active;
    uint32_t timer;
    char title[64];
    char badge[16];
    uint32_t points;
    bool hardcore;
} RaToast;

/* Active toast notification */
static RaToast sToast = { false, 0, "", "", 0, false };

/* Unlocks that arrive while a toast is on screen wait here and are shown one
 * after another. Several achievements can trigger on the same frame (an item
 * pickup that also completes a set of items, say); before the queue each new
 * toast replaced the one on screen, so only the last of them was ever seen.
 * The game thread adds to it (EventHandler) and Port_RA_Update takes from
 * it, so both go through sToastLock. A full queue drops the newest toast,
 * never the unlock itself. */
#define RA_TOAST_QUEUE_MAX 8
static RaToast sToastQueue[RA_TOAST_QUEUE_MAX];
static int sToastQueueHead = 0;
static int sToastQueueCount = 0;
static RaLock sToastLock;
static bool sToastLockReady = false;

/* Port_RA_Update runs every frame from the bottom screen, before
 * Port_RA_Init may have run, so the lock is set up on first use. The UI
 * thread gets there first; unlocks only arrive after Port_RA_Init. */
static void ToastLock(void) {
    if (!sToastLockReady) {
        RaLock_Init(&sToastLock);
        sToastLockReady = true;
    }
    RaLock_Lock(&sToastLock);
}

/* The unlock sting. It used to be MUSIC_GETTING_TANK_JINGLE (0x3A) played
 * through the decomp sound engine, but that engine mixes everything into one
 * stream and its jingles duck the music, so an achievement that fired on an
 * item pickup collided with the pickup's own jingle and went unheard. It now
 * plays on a private NDSP channel (port_mzm_audio_3ds.c) that layers on top
 * and is never ducked. Runs on the game-logic thread, where this event
 * handler already executes (rc_client_do_frame inside
 * Port_RA_EvaluateTriggers, once per frame from agbmain). The old id is kept
 * for reference / a quick fallback. */
#define RA_UNLOCK_JINGLE 0x3Au
extern void SoundPlay(uint16_t sound);
extern void Port_MzmAudio_PlayRaUnlockSound(void);

static void LogLine(const char* fmt, ...) {
    va_list args;
    FILE* file = fopen(RA_LOG_PATH, "a");
    if (!file) {
        return;
    }
    va_start(args, fmt);
    vfprintf(file, fmt, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

/* ========================================================================= */
/* GBA memory                                                                */
/* ========================================================================= */

/* port_ra_memory.c */
static uint32_t ReadMemory(uint32_t address, uint8_t* buffer, uint32_t num_bytes, rc_client_t* client) {
    (void)client;
    return PortRa_ReadMemory(address, buffer, num_bytes);
}

/* ========================================================================= */
/* HTTP                                                                      */
/* ========================================================================= */

static bool sHttpInitialized = false;

#ifdef RA_CURL_PORT
/* The network (the Vita's SceNet + libcurl, the PC's libcurl), taken from the updater's shared
 * count and kept until Port_RA_Shutdown. */
static void EnsureHttpInit(void) {
    if (sHttpInitialized) {
        return;
    }
    sHttpInitialized = RaNet_Acquire();
    if (!sHttpInitialized) {
        LogLine("network init FAILED");
    }
}
#else
static void EnsureHttpInit(void) {
    Result res;

    if (sHttpInitialized) {
        return;
    }

    res = httpcInit(0x20000); /* 128KB shared memory */
    if (R_SUCCEEDED(res)) {
        sHttpInitialized = true;
        return;
    }

    /* Worth spelling out, because the usual cause is not the network: an
     * installed title only gets http:C if cia/mzm3ds.rsf grants it, and
     * without it this fails on the first request and everything downstream
     * just looks "offline". Under the Homebrew Launcher the .3dsx inherits
     * broader permissions and the same code works, which makes it easy to
     * misread as a CIA-only network fault. */
    LogLine("httpcInit FAILED: 0x%08lX (is http:C granted in cia/mzm3ds.rsf?)",
            (unsigned long)res);
}
#endif

/* Extracts just the numeric X.X.X portion from MZM_PORT_VERSION (e.g.
 * "v0.2.2-dev.5+abc123" -> "0.2.2"): RA's hardcore validation requires the
 * User-Agent version to be purely numeric. */
static void GetNumericVersion(char* out, size_t outSize) {
    const char* src = MZM_PORT_VERSION;
    size_t d = 0;

    while (*src && !(*src >= '0' && *src <= '9')) src++;
    while (*src && d + 1 < outSize && ((*src >= '0' && *src <= '9') || *src == '.')) {
        out[d++] = *src++;
    }
    while (d > 0 && out[d - 1] == '.') d--; /* trim trailing dot */
    out[d] = '\0';

    if (out[0] == '\0') {
        strncpy(out, "0.0", outSize - 1);
        out[outSize - 1] = '\0';
    }
}

/* A response body, always with room for its terminating zero. */
typedef struct {
    char* data;
    size_t cap; /* allocated bytes */
} RaBuffer;

/* Makes room for `size` bytes (terminating zero included), keeping what is there. */
static bool RaBuffer_Reserve(RaBuffer* b, size_t size) {
    size_t cap = b->cap ? b->cap : RA_RESPONSE_MIN;
    char* data;

    if (size <= b->cap) return true;
    if (size > RA_RESPONSE_MAX) return false;
    while (cap < size) cap *= 2;
    data = (char*)realloc(b->data, cap);
    if (!data) return false;
    b->data = data;
    b->cap = cap;
    return true;
}

/* One HTTP request. Returns the number of body bytes, or a negative value.
 * post_data being NULL means GET. */
#ifdef RA_CURL_PORT
typedef struct {
    RaBuffer* out;
    size_t len;
} RaCurlSink;

static size_t RaCurlWrite(char* data, size_t size, size_t count, void* user) {
    RaCurlSink* sink = (RaCurlSink*)user;
    size_t n = size * count;
    if (!RaBuffer_Reserve(sink->out, sink->len + n + 1)) {
        return 0; /* libcurl fails the transfer: a cut body is not an answer */
    }
    memcpy(sink->out->data + sink->len, data, n);
    sink->len += n;
    return n;
}

static int HttpPerformOnce(const char* url, const char* post_data, const char* content_type,
                           RaBuffer* out, int* outStatusCode) {
    CURL* curl;
    CURLcode cc;
    long status = 0;
    char versionBuf[16];
    char userAgent[64];
    struct curl_slist* headers = NULL;
    RaCurlSink sink = { out, 0 };

    if (!RaBuffer_Reserve(out, RA_RESPONSE_MIN)) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "OUT OF MEMORY");
        return -8;
    }
    EnsureHttpInit();
    if (!sHttpInitialized) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "NETWORK INIT FAILED");
        return -1;
    }
    curl = curl_easy_init();
    if (!curl) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "CURL INIT FAILED");
        return -2;
    }

    GetNumericVersion(versionBuf, sizeof(versionBuf));
    snprintf(userAgent, sizeof(userAgent), RA_USER_AGENT_FMT, versionBuf);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
#ifndef PORT_PC_NET
    /* No CA bundle on the console, as in the updater. The PC checks with the system's. */
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
#endif
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, RaCurlWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    if (post_data) {
        char contentType[96];
        snprintf(contentType, sizeof(contentType), "Content-Type: %s",
                 content_type ? content_type : "application/x-www-form-urlencoded");
        headers = curl_slist_append(headers, contentType);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_data);
    }

    cc = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    out->data[sink.len] = '\0';

    if (cc != CURLE_OK) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "CURL %d", (int)cc);
        return -3;
    }
    if (outStatusCode) {
        *outStatusCode = (int)status;
    }
    if (sink.len == 0) {
        /* RetroAchievements always answers with a body (see the 3DS's note below). */
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "EMPTY (CODE %ld)", status);
        return -5;
    }
    return (int)sink.len;
}
#else
/* httpc hands a compressed body over as it came. Swaps the body for its text;
 * returns its length, or -1 with the reason in sLastStatusMsg (a cut body ends
 * here too). */
static int RaBuffer_Gunzip(RaBuffer* b, size_t len) {
    RaBuffer text = {NULL, 0};
    z_stream z = {0};
    size_t total;
    int r;

    if (!RaBuffer_Reserve(&text, RA_RESPONSE_MIN) ||
        inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) { /* 16: a gzip header, not zlib's */
        free(text.data);
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "GZIP: OUT OF MEMORY");
        return -1;
    }
    z.next_in = (Bytef*)b->data;
    z.avail_in = (uInt)len;
    do {
        z.next_out = (Bytef*)text.data + z.total_out;
        z.avail_out = (uInt)(text.cap - 1 - z.total_out);
        r = inflate(&z, Z_NO_FLUSH);
        /* Goes on only when it ran out of room: not at the end, nor on an
         * error, nor when the input is over before its end. */
    } while (r == Z_OK && z.avail_out == 0 && RaBuffer_Reserve(&text, text.cap + 1));
    total = z.total_out;
    inflateEnd(&z);
    if (r != Z_STREAM_END) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "GZIP %d, %lu OF %lu", r,
                 (unsigned long)total, (unsigned long)len);
        free(text.data);
        return -1;
    }
    text.data[total] = '\0';
    free(b->data);
    *b = text;
    return (int)total;
}

static int HttpPerformOnce(const char* url, const char* post_data, const char* content_type,
                           RaBuffer* out, int* outStatusCode) {
    httpcContext context;
    Result ret;
    u32 statuscode = 0;
    u32 totalDownloaded = 0;
    bool tooBig = false;
    char versionBuf[16];
    char userAgent[64];

    if (!RaBuffer_Reserve(out, RA_RESPONSE_MIN)) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "OUT OF MEMORY");
        return -8;
    }
    EnsureHttpInit();
    if (!sHttpInitialized) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "HTTPC INIT FAILED");
        return -1;
    }

    ret = httpcOpenContext(&context, post_data ? HTTPC_METHOD_POST : HTTPC_METHOD_GET, url, 1);
    if (R_FAILED(ret)) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "OPEN CTX ERR: 0x%08lX", (unsigned long)ret);
        return -2;
    }

    httpcSetSSLOpt(&context, SSLCOPT_DisableVerify);
    httpcSetKeepAlive(&context, HTTPC_KEEPALIVE_DISABLED);

    GetNumericVersion(versionBuf, sizeof(versionBuf));
    snprintf(userAgent, sizeof(userAgent), RA_USER_AGENT_FMT, versionBuf);
    httpcAddRequestHeaderField(&context, "User-Agent", userAgent);
    httpcAddRequestHeaderField(&context, "Accept", "*/*");
    httpcAddRequestHeaderField(&context, "Connection", "close");

    if (post_data) {
        /* The set (42 KB) goes in well under 32 KB: a player's downloads were
         * always cut there. Only for the server's JSON: the badges are PNG. */
        httpcAddRequestHeaderField(&context, "Accept-Encoding", "gzip");
        httpcAddRequestHeaderField(&context, "Content-Type",
                                   content_type ? content_type : "application/x-www-form-urlencoded");
        httpcAddPostDataRaw(&context, (u32*)(void*)post_data, (u32)strlen(post_data));
    }

    ret = httpcBeginRequest(&context);
    if (R_FAILED(ret)) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "REQ ERR: 0x%08lX", (unsigned long)ret);
        httpcCloseContext(&context);
        return -3;
    }

    ret = httpcGetResponseStatusCodeTimeout(&context, &statuscode, 15000000000ULL); /* 15s */
    if (R_FAILED(ret) && statuscode == 0) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "RESP ERR: 0x%08lX", (unsigned long)ret);
        httpcCloseContext(&context);
        return -4;
    }
    if (outStatusCode) {
        *outStatusCode = (int)statuscode;
    }

    /* The download loop from devkitPro's own network/http_post example:
     * httpcDownloadData reports how much it wrote and returns
     * DOWNLOADPENDING while more remains.
     *
     * The previous version drove this from httpcGetDownloadSizeState's
     * "downloaded size" instead, which does not track what has been read out
     * of the context, so every response came back as zero bytes -- the server
     * answered 200 with a perfectly good body and rcheevos was handed
     * nothing, reporting "No response" and, in the end, "offline".
     *
     * The body must also be drained completely: httpcCloseContext hangs on a
     * context with content still pending. */
    do {
        u32 readsize = 0;
        if (tooBig || !RaBuffer_Reserve(out, (size_t)totalDownloaded + 2)) {
            /* Still pending, but no more room: drain it and fail. */
            static u8 sink[4096];
            tooBig = true;
            ret = httpcDownloadData(&context, sink, sizeof(sink), &readsize);
            continue;
        }
        ret = httpcDownloadData(&context, (u8*)out->data + totalDownloaded,
                                (u32)(out->cap - 1) - totalDownloaded, &readsize);
        totalDownloaded += readsize;
    } while (ret == (Result)HTTPC_RESULTCODE_DOWNLOADPENDING);

    out->data[totalDownloaded] = '\0';
    httpcCloseContext(&context);

    if (tooBig) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "RESPONSE TOO BIG");
        return -6;
    }

    /* An empty body is a failed read, not an answer.
     *
     * This console returns a 200 with nothing behind it for every HTTPS
     * request to retroachievements.org -- the download fails with 0xD8A0A016
     * inside the HTTP module -- while the identical request over plain HTTP
     * returns the full body. The hand-written client reported that as an
     * error, which is what let its HTTP fallback take over; reporting it as
     * "success, zero bytes" instead meant the fallback never ran and rcheevos
     * was handed an empty response.
     *
     * RetroAchievements always answers with a body, so treating a missing one
     * as a transport failure costs nothing. */
    if (totalDownloaded == 0) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "EMPTY (CODE %lu, 0x%08lX)",
                 (unsigned long)statuscode, (unsigned long)ret);
        return -5;
    }

    /* The connection dropped half way: a cut body is a failed transfer too
     * (rcheevos would call it "Invalid JSON", with no retry over HTTP). */
    if (R_FAILED(ret)) {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "CUT AT %lu, 0x%08lX",
                 (unsigned long)totalDownloaded, (unsigned long)ret);
        return -7;
    }

    if (totalDownloaded > 2 && !memcmp(out->data, "\x1f\x8b", 2)) {
        int n = RaBuffer_Gunzip(out, totalDownloaded);
        if (n < 0) return -9;
        LogLine("GZIP: %lu BYTES -> %d", (unsigned long)totalDownloaded, n);
        return n;
    }

    return (int)totalDownloaded;
}
#endif

/* Same request, but falling back to plain HTTP when TLS fails.
 *
 * The console's TLS stack is old enough that the handshake with
 * retroachievements.org is regularly rejected outright, so an HTTPS-only
 * client reports "offline" on a network that works fine. The hand-written
 * client this module replaced retried over HTTP for exactly that reason;
 * rcheevos always builds https:// URLs, so the retry has to live here.
 *
 * Only transport failures fall back. An HTTP status code -- including a 4xx
 * -- means the server was reached and answered, and rcheevos is entitled to
 * see that answer as-is.
 *
 * Once the fallback has worked the session sticks to HTTP. A rejected
 * handshake costs a timeout, and paying it again on every request would make
 * loading the game and syncing unlocks crawl. */
static bool sTlsUnusable = false;

static int HttpPerform(const char* url, const char* post_data, const char* content_type,
                       RaBuffer* out, int* outStatusCode) {
    static const char kHttps[] = "https://";
    static const char kHttp[] = "http://";
    char plainUrl[RA_REQUEST_MAX];
    bool isHttps = (strncmp(url, kHttps, sizeof(kHttps) - 1) == 0);
    int result;

    if (isHttps) {
        /* Built by hand rather than with snprintf("%s"): the length is
         * bounded here, where it is obvious, instead of trusting a caller
         * the compiler cannot see through. */
        const char* rest = url + sizeof(kHttps) - 1;
        size_t restLen = strlen(rest);
        if (restLen > sizeof(plainUrl) - sizeof(kHttp)) {
            restLen = sizeof(plainUrl) - sizeof(kHttp);
        }
        memcpy(plainUrl, kHttp, sizeof(kHttp) - 1);
        memcpy(plainUrl + sizeof(kHttp) - 1, rest, restLen);
        plainUrl[sizeof(kHttp) - 1 + restLen] = '\0';
        if (sTlsUnusable) {
            result = HttpPerformOnce(plainUrl, post_data, content_type, out, outStatusCode);
            if (result < 0) LogLine("HTTP FAILED (%d, %s)", result, sLastStatusMsg);
            return result;
        }
    }

    result = HttpPerformOnce(url, post_data, content_type, out, outStatusCode);
    if (result >= 0 || !isHttps) {
        return result;
    }

    LogLine("HTTPS FAILED (%d, %s); retrying over HTTP", result, sLastStatusMsg);
    result = HttpPerformOnce(plainUrl, post_data, content_type, out, outStatusCode);
    if (result >= 0) {
        LogLine("HTTP WORKS; using it for the rest of this session");
        sTlsUnusable = true;
    }
    return result;
}

/* ========================================================================= */
/* Async server calls                                                        */
/* ========================================================================= */

/* rcheevos hands us a request and a callback to invoke with the response.
 * The request is copied onto a queue, a worker thread performs it, and the
 * finished response goes on a second queue that Port_RA_Update drains on the
 * main thread.  Nothing inside rcheevos is ever touched from the worker. */

typedef struct {
    char url[RA_REQUEST_MAX];
    char post_data[RA_REQUEST_MAX];
    char content_type[64];
    bool has_post;

    rc_client_server_callback_t callback;
    void* callback_data;

    /* Filled in by the worker. */
    char* body;
    int body_length;
    int http_status_code;
} RaServerCall;

static RaServerCall sPending[RA_MAX_PENDING];
static int sPendingCount = 0;
static RaServerCall sCompleted[RA_MAX_PENDING];
static int sCompletedCount = 0;

/* One shared response buffer: the worker handles a single request at a time,
 * and a completed call's body is copied out before the next one starts. */
static RaBuffer sResponse;

#ifdef RA_CURL_PORT
/* Port_RA_Update takes it every frame, also in a replay, where Port_RA_Init never runs; on the Vita a
 * mutex of zeros is not one. */
static RaLock sQueueLock = PTHREAD_MUTEX_INITIALIZER;
#else
static RaLock sQueueLock;
#endif
#ifdef RA_CURL_PORT
static pthread_t sWorkerThread;
#else
static Thread sWorkerThread = NULL;
#endif
static bool sWorkerRunning = false;
static volatile bool sWorkerStop = false;

/* ========================================================================= */
/* Achievement badges                                                        */
/* ========================================================================= */

/* The compiled-in badges only cover the base set, so the rest come from RA's
 * media server: a 64x64 PNG per badge, fetched by the worker thread whenever
 * it has no server call to make, kept in PORT_APP_DIR/badges/<name>.png so it
 * downloads once, then reduced to the 20x20 the UI draws. The main thread
 * only adds entries and reads finished ones; the worker publishes a badge by
 * setting `state` after its pixels are written. */
#define BADGE_PX      20
#define BADGE_MAX     320
#define BADGE_DIR     PORT_APP_DIR "/badges"
#define BADGE_PNG_MAX (128 * 1024)
#define BADGE_TRIES   2

enum { BADGE_QUEUED, BADGE_LOADING, BADGE_READY, BADGE_FAILED };

typedef struct {
    char name[16];
    volatile int state;
    volatile uint64_t wanted; /* when the UI last asked for it: the newest goes first */
    int tries;
    uint32_t* pixels;
} RaBadge;

static RaBadge sBadges[BADGE_MAX];
static int sBadgeCount = 0;

/* Badge names are numeric ids. They end up in a file path, so anything else
 * is refused rather than trusted. */
static bool BadgeNameValid(const char* name) {
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= sizeof(sBadges[0].name)) return false;
    for (size_t i = 0; i < n; ++i) {
        if (name[i] < '0' || name[i] > '9') return false;
    }
    return true;
}

/* Main thread. Returns the entry for `name`, adding it to the download queue
 * if it is new. NULL when the table is full or the worker is not running
 * (the lock is only initialised with it). */
static RaBadge* BadgeFindOrQueue(const char* name) {
    RaBadge* found = NULL;

    if (!sWorkerRunning || !BadgeNameValid(name)) return NULL;

    RaLock_Lock(&sQueueLock);
    for (int i = 0; i < sBadgeCount; ++i) {
        if (strcmp(sBadges[i].name, name) == 0) { found = &sBadges[i]; break; }
    }
    if (!found && sBadgeCount < BADGE_MAX) {
        found = &sBadges[sBadgeCount++];
        memset((void*)found, 0, sizeof(*found));
        snprintf(found->name, sizeof(found->name), "%s", name);
        found->state = BADGE_QUEUED;
    }
    RaLock_Unlock(&sQueueLock);
    return found;
}

const uint32_t* Port_RA_GetBadgePixels(const char* badgeName) {
    const uint32_t* bundled = Port_RA_GetBundledBadge(badgeName);
    RaBadge* b;

    if (bundled) return bundled;
    b = BadgeFindOrQueue(badgeName);
    if (!b) return NULL;
    if (b->state == BADGE_READY) return b->pixels;
    if (b->state == BADGE_QUEUED) b->wanted = RaNowMs();
    return NULL;
}

/* src (sw x sh RGBA) -> 20x20, averaging the source pixels each target pixel
 * covers and flattening any transparency onto the UI's dark card colour. */
static uint32_t* BadgeScale(const uint8_t* src, int sw, int sh) {
    uint32_t* out = (uint32_t*)malloc(BADGE_PX * BADGE_PX * sizeof(uint32_t));
    static const uint8_t kBack[3] = { 12, 16, 24 };

    if (!out) return NULL;
    for (int y = 0; y < BADGE_PX; ++y) {
        int y0 = y * sh / BADGE_PX;
        int y1 = (y + 1) * sh / BADGE_PX;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < BADGE_PX; ++x) {
            int x0 = x * sw / BADGE_PX;
            int x1 = (x + 1) * sw / BADGE_PX;
            uint32_t sum[3] = { 0, 0, 0 };
            uint32_t n = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (int yy = y0; yy < y1; ++yy) {
                for (int xx = x0; xx < x1; ++xx, ++n) {
                    const uint8_t* p = src + ((size_t)yy * (size_t)sw + (size_t)xx) * 4u;
                    for (int c = 0; c < 3; ++c) {
                        sum[c] += ((uint32_t)p[c] * p[3] + (uint32_t)kBack[c] * (255u - p[3])) / 255u;
                    }
                }
            }
            out[y * BADGE_PX + x] = RA_COLOR((uint8_t)(sum[0] / n), (uint8_t)(sum[1] / n),
                                                (uint8_t)(sum[2] / n), 255);
        }
    }
    return out;
}

/* The PNG bytes for a badge: from the SD cache when present, otherwise
 * downloaded (and cached). Heap buffer the caller frees, or NULL. */
static uint8_t* BadgePng(const RaBadge* b, int* outLen) {
    char path[160];
    char url[96];
    int status = 0;
    int n;
    uint8_t* buf;
    FILE* f;

    snprintf(path, sizeof(path), BADGE_DIR "/%s.png", b->name);
    f = fopen(path, "rb");
    if (f) {
        long size;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = (size > 8 && size < BADGE_PNG_MAX) ? (uint8_t*)malloc((size_t)size) : NULL;
        if (buf && fread(buf, 1, (size_t)size, f) == (size_t)size) {
            fclose(f);
            *outLen = (int)size;
            return buf;
        }
        fclose(f);
        free(buf);
    }

    snprintf(url, sizeof(url), "https://media.retroachievements.org/Badge/%s.png", b->name);
    n = HttpPerform(url, NULL, NULL, &sResponse, &status);
    if (n < 8 || status != 200 || memcmp(sResponse.data, "\x89PNG", 4) != 0) {
        LogLine("badge %s: http %d, %d bytes", b->name, status, n);
        return NULL;
    }
    buf = (uint8_t*)malloc((size_t)n);
    if (!buf) return NULL;
    memcpy(buf, sResponse.data, (size_t)n);

    mkdir(BADGE_DIR, 0777);
    f = fopen(path, "wb");
    if (f) {
        bool ok = (fwrite(buf, 1, (size_t)n, f) == (size_t)n);
        fclose(f);
        if (!ok) remove(path); /* a cut file would be read back as a broken badge */
    }
    *outLen = n;
    return buf;
}

/* Worker thread, only while no server call is waiting (sResponse is free
 * then). Loads the most recently wanted queued badge; false if none. */
static bool LoadNextBadge(void) {
    RaBadge* b = NULL;
    uint8_t* png;
    uint8_t* rgba = NULL;
    uint32_t* pixels = NULL;
    int len = 0, w = 0, h = 0, comp = 0;

    RaLock_Lock(&sQueueLock);
    for (int i = 0; i < sBadgeCount; ++i) {
        RaBadge* c = &sBadges[i];
        if (c->state == BADGE_QUEUED && (!b || c->wanted > b->wanted)) b = c;
    }
    if (b) b->state = BADGE_LOADING;
    RaLock_Unlock(&sQueueLock);
    if (!b) return false;

    png = BadgePng(b, &len);
    if (png) {
        rgba = stbi_load_from_memory(png, len, &w, &h, &comp, 4);
        free(png);
    }
    if (rgba) {
        pixels = BadgeScale(rgba, w, h);
        stbi_image_free(rgba);
    }

    if (pixels) {
        b->pixels = pixels;
        __sync_synchronize(); /* the pixels before the state that publishes them */
        b->state = BADGE_READY;
    } else if (++b->tries < BADGE_TRIES) {
        b->state = BADGE_QUEUED;
    } else {
        b->state = BADGE_FAILED;
    }
    return true;
}

static void FreeBadges(void) {
    for (int i = 0; i < sBadgeCount; ++i) {
        free(sBadges[i].pixels);
        sBadges[i].pixels = NULL;
    }
    sBadgeCount = 0;
}

static void ServerCallWorker(void* arg) {
    (void)arg;

    while (!sWorkerStop) {
        RaServerCall call;
        bool have = false;

        RaLock_Lock(&sQueueLock);
        if (sPendingCount > 0 && sCompletedCount < RA_MAX_PENDING) {
            call = sPending[0];
            memmove(&sPending[0], &sPending[1], (size_t)(sPendingCount - 1) * sizeof(sPending[0]));
            sPendingCount--;
            have = true;
        }
        RaLock_Unlock(&sQueueLock);

        if (!have) {
            /* Idle: use the time for a badge download, else nap. */
            if (!LoadNextBadge()) {
                RaSleepMs(20);
            }
            continue;
        }

        int status = 0;
        int length = HttpPerform(call.url, call.has_post ? call.post_data : NULL,
                                 call.has_post ? call.content_type : NULL,
                                 &sResponse, &status);

        if (length < 0) {
            /* Let rcheevos decide whether to retry: it treats a client error
             * as "the request never reached the server", which is exactly
             * what a failed handshake or a missing network is. */
            call.body = NULL;
            call.body_length = 0;
            call.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
        } else {
            call.body = sResponse.data;
            call.body_length = length;
            call.http_status_code = status;
        }

        /* Only the part of the URL before '?' is logged: the query string
         * carries the token, and on a login it carries the password. */
        LogLine("REQ %.*s -> http %d, %d bytes",
                (int)strcspn(call.url, "?"), call.url, call.http_status_code, length);

        /* On an error the body says why, and an error body carries no
         * token -- unlike a successful login's, which is never logged. */
        if (length > 0 && (call.http_status_code < 200 || call.http_status_code >= 300)) {
            LogLine("  body: %.200s", sResponse.data);
        }

        RaLock_Lock(&sQueueLock);
        sCompleted[sCompletedCount++] = call;
        RaLock_Unlock(&sQueueLock);

        /* The body lives in the shared buffer until the main thread has
         * copied it out, so wait for the queue to drain before taking the
         * next request. */
        for (;;) {
            bool drained;
            RaLock_Lock(&sQueueLock);
            drained = (sCompletedCount == 0);
            RaLock_Unlock(&sQueueLock);
            if (drained || sWorkerStop) {
                break;
            }
            RaSleepMs(5);
        }
    }
}

#ifdef RA_CURL_PORT
static void* ServerCallWorkerVita(void* arg) {
    ServerCallWorker(arg);
    return NULL;
}
#endif

static void EnsureWorkerThread(void) {
    if (sWorkerRunning) {
        return;
    }
    RaLock_Init(&sQueueLock);
    sWorkerStop = false;
#ifdef RA_CURL_PORT
    {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024); /* libcurl + OpenSSL want more than the 3DS's 64 KB */
        sWorkerRunning = pthread_create(&sWorkerThread, &attr, ServerCallWorkerVita, NULL) == 0;
        pthread_attr_destroy(&attr);
    }
#else
    sWorkerThread = threadCreate(ServerCallWorker, NULL, 64 * 1024, 0x31, -1, false);
    sWorkerRunning = (sWorkerThread != NULL);
#endif
}

static void ServerCall(const rc_api_request_t* request, rc_client_server_callback_t callback,
                       void* callback_data, rc_client_t* client) {
    RaServerCall call;
    bool queued = false;
    (void)client;

    EnsureWorkerThread();

    memset(&call, 0, sizeof(call));
    snprintf(call.url, sizeof(call.url), "%s", request->url ? request->url : "");
    if (request->post_data && request->post_data[0]) {
        call.has_post = true;
        snprintf(call.post_data, sizeof(call.post_data), "%s", request->post_data);
        snprintf(call.content_type, sizeof(call.content_type), "%s",
                 request->content_type ? request->content_type : "application/x-www-form-urlencoded");
    }
    call.callback = callback;
    call.callback_data = callback_data;

    RaLock_Lock(&sQueueLock);
    if (sPendingCount < RA_MAX_PENDING) {
        sPending[sPendingCount++] = call;
        queued = true;
    }
    RaLock_Unlock(&sQueueLock);

    if (!queued) {
        /* The queue only fills if the network has stalled badly. Report it as
         * a retryable failure rather than dropping the request on the floor,
         * which would leave rcheevos waiting for a response forever. */
        rc_api_server_response_t response;
        memset(&response, 0, sizeof(response));
        response.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
        callback(&response, callback_data);
    }
}

/* Hands finished responses back to rcheevos on the main thread. */
static void DrainServerResponses(void) {
    for (;;) {
        RaServerCall call;
        char* body = NULL;
        bool have = false;

        RaLock_Lock(&sQueueLock);
        if (sCompletedCount > 0) {
            call = sCompleted[0];
            if (call.body) {
                /* Copied out: once the queue is empty the worker reuses its buffer. */
                body = (char*)malloc((size_t)call.body_length + 1);
                if (body) {
                    memcpy(body, call.body, (size_t)call.body_length);
                    body[call.body_length] = '\0';
                } else {
                    call.body_length = 0;
                    call.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
                }
                call.body = body;
            }
            memmove(&sCompleted[0], &sCompleted[1],
                    (size_t)(sCompletedCount - 1) * sizeof(sCompleted[0]));
            sCompletedCount--;
            have = true;
        }
        RaLock_Unlock(&sQueueLock);

        if (!have) {
            return;
        }

        rc_api_server_response_t response;
        memset(&response, 0, sizeof(response));
        response.body = call.body;
        response.body_length = (size_t)call.body_length;
        response.http_status_code = call.http_status_code;
        call.callback(&response, call.callback_data);
        free(body);
    }
}

/* ========================================================================= */
/* Achievement list for the bottom-screen UI                                 */
/* ========================================================================= */

/* Sized for the core set plus its subsets: the server returns every set the
 * game has in one response and rcheevos activates all of them, so this is not
 * just the 62 achievements of the base set. */
#define MAX_RA_ACHIEVEMENTS 256
static RetroAchievementItem sAchievements[MAX_RA_ACHIEVEMENTS];
static uint32_t sAchievementCount = 0;

/* Subsets ("packs"). Most games have only their core set; the server can
 * return several in one response and rcheevos activates every one. 8 is far
 * above anything seen in practice -- overflowing it just stops recording new
 * sets, and every achievement still lists and unlocks normally. */
#define MAX_RA_SUBSETS 8
static RetroAchievementSubset sSubsets[MAX_RA_SUBSETS];
static uint32_t sSubsetCount = 0;

/* Filtered + sorted index into sAchievements, walked by the list UI. Kept
 * separate from the raw array so the counters, toasts and unlock bookkeeping
 * keep seeing every achievement whatever the list is filtered to. */
static uint16_t sView[MAX_RA_ACHIEVEMENTS];
static uint32_t sViewCount = 0;
static uint32_t sViewSubset = 0; /* 0 = every set */
static RetroAchievementSort sViewSort = RA_SORT_DEFAULT;
static bool sViewDescending = false;

static RetroAchievementType TranslateType(uint8_t type) {
    switch (type) {
        case RC_CLIENT_ACHIEVEMENT_TYPE_PROGRESSION: return RA_ACH_TYPE_PROGRESSION;
        case RC_CLIENT_ACHIEVEMENT_TYPE_WIN:         return RA_ACH_TYPE_WIN_CONDITION;
        case RC_CLIENT_ACHIEVEMENT_TYPE_MISSABLE:    return RA_ACH_TYPE_MISSABLE;
        default:                                     return RA_ACH_TYPE_STANDARD;
    }
}

/* Per-subset totals, derived from the snapshot above rather than from
 * rc_client_get_user_subset_summary: the two would have to agree anyway, and
 * computing them here keeps the pack list and the achievement list from ever
 * disagreeing about what a set contains. */
static void RefreshSubsetList(void) {
    rc_client_subset_list_t* list;
    uint32_t i;

    sSubsetCount = 0;
    if (!sClient) return;

    list = rc_client_create_subset_list(sClient);
    if (!list) return;

    for (i = 0; i < list->num_subsets && sSubsetCount < MAX_RA_SUBSETS; ++i) {
        const rc_client_subset_t* source = list->subsets[i];
        RetroAchievementSubset* subset = &sSubsets[sSubsetCount++];
        uint32_t a;

        memset(subset, 0, sizeof(*subset));
        subset->id = source->id;
        snprintf(subset->title, sizeof(subset->title), "%s", source->title ? source->title : "");

        for (a = 0; a < sAchievementCount; ++a) {
            const RetroAchievementItem* item = &sAchievements[a];
            if (item->subsetId != subset->id) continue;
            ++subset->total;
            subset->totalPoints += item->points;
            if (item->unlocked) {
                ++subset->unlocked;
                subset->unlockedPoints += item->points;
            }
            if (item->hardcoreUnlocked) ++subset->hardcoreUnlocked;
        }
    }

    rc_client_destroy_subset_list(list);
}

/* qsort comparators over sView. All three are written ASCENDING and consult
 * sViewDescending themselves rather than having RebuildView reverse the
 * finished array: reversing wholesale would also flip the tiebreak (making
 * equal entries shuffle rather than hold still) and, for the recent order,
 * would drag every still-locked achievement to the top.
 *
 * The tiebreak is the entry's position in sAchievements, and it always runs
 * ascending -- qsort is not stable, so without it two equal-points entries
 * could swap places between rebuilds and make the list look like it shuffles
 * itself. */
static int ApplyDir(int cmp) { return sViewDescending ? -cmp : cmp; }

static int CompareByTitle(const void* a, const void* b) {
    uint16_t ia = *(const uint16_t*)a, ib = *(const uint16_t*)b;
    int cmp = strcasecmp(sAchievements[ia].title, sAchievements[ib].title);
    if (cmp != 0) return ApplyDir(cmp);
    return (int)ia - (int)ib;
}

static int CompareByPoints(const void* a, const void* b) {
    uint16_t ia = *(const uint16_t*)a, ib = *(const uint16_t*)b;
    uint32_t pa = sAchievements[ia].points, pb = sAchievements[ib].points;
    if (pa != pb) return ApplyDir((pa < pb) ? -1 : 1);
    return (int)ia - (int)ib;
}

/* By unlock time. The unlocked-before-locked split is NOT reversed by the
 * direction toggle: a still-locked achievement has no unlock time at all, so
 * flipping it would just pile every locked entry on top and bury the thing
 * the order exists to show. Only the time ordering within the unlocked ones
 * flips. */
static int CompareByRecent(const void* a, const void* b) {
    uint16_t ia = *(const uint16_t*)a, ib = *(const uint16_t*)b;
    const RetroAchievementItem* x = &sAchievements[ia];
    const RetroAchievementItem* y = &sAchievements[ib];
    if (x->unlocked != y->unlocked) return x->unlocked ? -1 : 1;
    if (x->unlockTime != y->unlockTime) return ApplyDir((x->unlockTime < y->unlockTime) ? -1 : 1);
    return (int)ia - (int)ib;
}

/* Applies sViewSubset + sViewSort + sViewDescending to sAchievements. A few
 * hundred entries at most, so it just redoes the whole thing whenever any of
 * them changes. */
static void RebuildView(void) {
    uint32_t i;

    sViewCount = 0;
    for (i = 0; i < sAchievementCount; ++i) {
        if (sViewSubset != 0 && sAchievements[i].subsetId != sViewSubset) continue;
        sView[sViewCount++] = (uint16_t)i;
    }

    switch (sViewSort) {
        case RA_SORT_TITLE:  qsort(sView, sViewCount, sizeof(sView[0]), CompareByTitle);  break;
        case RA_SORT_POINTS: qsort(sView, sViewCount, sizeof(sView[0]), CompareByPoints); break;
        case RA_SORT_RECENT: qsort(sView, sViewCount, sizeof(sView[0]), CompareByRecent); break;
        default:
            /* RA_SORT_DEFAULT keeps rcheevos' own grouping, so there is no
             * comparator to flip -- descending is the reversed array. */
            if (sViewDescending) {
                for (i = 0; i < sViewCount / 2u; ++i) {
                    uint16_t tmp = sView[i];
                    sView[i] = sView[sViewCount - 1u - i];
                    sView[sViewCount - 1u - i] = tmp;
                }
            }
            break;
    }
}

/* Snapshots rcheevos' achievement list into the flat array the UI reads.
 * Called whenever something could have changed it -- a game load, an unlock,
 * a hardcore toggle -- rather than every frame, since it allocates. */
static void RefreshAchievementList(void) {
    rc_client_achievement_list_t* list;
    uint32_t bucket;

    if (!sClient) {
        sAchievementCount = 0;
        return;
    }

    list = rc_client_create_achievement_list(sClient, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
                                             RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
    if (!list) {
        sAchievementCount = 0;
        return;
    }

    sAchievementCount = 0;
    for (bucket = 0; bucket < list->num_buckets; ++bucket) {
        const rc_client_achievement_bucket_t* group = &list->buckets[bucket];
        uint32_t index;

        for (index = 0; index < group->num_achievements; ++index) {
            const rc_client_achievement_t* source = group->achievements[index];
            RetroAchievementItem* item;

            /* rcheevos injects a synthetic 0-point "WARNING: UNKNOWN
             * EMULATOR" entry when it can't identify the client. It is just
             * noise for an unofficial port -- keep it out of the list and
             * out of every count / point total. */
            if (source->points == 0 && source->title &&
                strcasecmp(source->title, "WARNING: UNKNOWN EMULATOR") == 0) {
                continue;
            }

            if (sAchievementCount >= MAX_RA_ACHIEVEMENTS) {
                /* Only the list the UI shows is capped -- rcheevos still
                 * evaluates and unlocks every achievement it loaded -- but
                 * say so rather than quietly showing a short list. */
                LogLine("ACHIEVEMENT LIST TRUNCATED AT %d; raise MAX_RA_ACHIEVEMENTS",
                        MAX_RA_ACHIEVEMENTS);
                break;
            }
            item = &sAchievements[sAchievementCount++];

            item->id = source->id;
            item->subsetId = group->subset_id;
            snprintf(item->title, sizeof(item->title), "%s", source->title ? source->title : "");
            snprintf(item->description, sizeof(item->description), "%s",
                     source->description ? source->description : "");
            snprintf(item->badgeName, sizeof(item->badgeName), "%s", source->badge_name);
            /* Queue the download now rather than when its card first scrolls
             * into view, so unlock toasts find the badge already cached. */
            (void)Port_RA_GetBadgePixels(item->badgeName);
            /* The trigger expression is rcheevos' business now; the UI only
             * ever displayed it, and nothing reads it. */
            item->memAddr[0] = '\0';
            item->points = source->points;
            item->type = TranslateType(source->type);
            item->unlocked = (source->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE);
            item->hardcoreUnlocked =
                (source->unlocked & RC_CLIENT_ACHIEVEMENT_UNLOCKED_HARDCORE) != 0;
            item->unlockTime = (uint32_t)source->unlock_time;
        }
    }

    rc_client_destroy_achievement_list(list);

    RefreshSubsetList();
    RebuildView();
}

/* ========================================================================= */
/* Events                                                                    */
/* ========================================================================= */

/* Puts a toast on screen and plays the sting. Called with sToastLock held. */
static void StartToastLocked(const RaToast* toast) {
    sToast = *toast;
    sToast.active = true;
    sToast.timer = 180; /* 3 seconds at 60fps */

    if (sRANotifSound) {
        Port_MzmAudio_PlayRaUnlockSound();
    }
}

static void ShowUnlockToast(const rc_client_achievement_t* achievement) {
    RaToast toast;

    memset(&toast, 0, sizeof(toast));
    snprintf(toast.title, sizeof(toast.title), "%s",
             achievement->title ? achievement->title : "");
    snprintf(toast.badge, sizeof(toast.badge), "%s", achievement->badge_name);
    toast.points = achievement->points;
    /* Snapshot the mode the unlock counted for, so a later hardcore toggle
     * cannot relabel a toast that is still on screen. */
    toast.hardcore = sRAHardcore;

    ToastLock();
    if (!sToast.active) {
        StartToastLocked(&toast);
    } else if (sToastQueueCount < RA_TOAST_QUEUE_MAX) {
        int slot = (sToastQueueHead + sToastQueueCount) % RA_TOAST_QUEUE_MAX;
        sToastQueue[slot] = toast;
        ++sToastQueueCount;
    } else {
        LogLine("TOAST QUEUE FULL: '%s' not shown", toast.title);
    }
    RaLock_Unlock(&sToastLock);
}

static void EventHandler(const rc_client_event_t* event, rc_client_t* client) {
    (void)client;

    switch (event->type) {
        case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
            LogLine("UNLOCKED: %lu '%s' (+%lu)",
                    (unsigned long)event->achievement->id,
                    event->achievement->title ? event->achievement->title : "",
                    (unsigned long)event->achievement->points);
            ShowUnlockToast(event->achievement);
            RefreshAchievementList();
            break;

        case RC_CLIENT_EVENT_GAME_COMPLETED:
        case RC_CLIENT_EVENT_SUBSET_COMPLETED:
            RefreshAchievementList();
            break;

        case RC_CLIENT_EVENT_SERVER_ERROR:
            snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "%s",
                     event->server_error->error_message ? event->server_error->error_message
                                                        : "SERVER ERROR");
            LogLine("SERVER ERROR (%s): %s", event->server_error->api,
                    event->server_error->error_message ? event->server_error->error_message : "");
            break;

        case RC_CLIENT_EVENT_RESET:
            /* Hardcore was turned on mid-session and rcheevos wants the game
             * restarted. The only path that enables it -- OPTIONS -> hardcore
             * -- already restarts the game on confirmation, so there is
             * nothing to do but record it if it ever fires from elsewhere. */
            LogLine("RESET REQUESTED (hardcore enabled)");
            break;

        case RC_CLIENT_EVENT_DISCONNECTED:
            sRAStatus = RA_STATUS_OFFLINE;
            snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "OFFLINE, UNLOCKS PENDING");
            break;

        case RC_CLIENT_EVENT_RECONNECTED:
            sRAStatus = RA_STATUS_CONNECTED;
            snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "RECONNECTED");
            break;

        default:
            break;
    }
}

/* ========================================================================= */
/* Login and game identification                                             */
/* ========================================================================= */

/* The ROM's MD5, computed once.
 *
 * This is the whole 8MB cartridge, which is far too expensive to redo
 * casually -- hashing it per frame is by itself enough to drop the game from
 * 60 FPS to single digits. The ROM does not change while the game runs. */
static char sRomHash[33] = "";

static const char* RomHash(void) {
    md5_state_t state;
    md5_byte_t digest[16];
    static const char hexDigits[] = "0123456789abcdef";
    int i;

    if (sRomHash[0] != '\0') {
        return sRomHash;
    }
    if (!gRomData || !gRomSize) {
        return NULL;
    }

    md5_init(&state);
    md5_append(&state, (const md5_byte_t*)(gRomDataRaw ? gRomDataRaw : gRomData), (int)gRomSize);
    md5_finish(&state, digest);

    for (i = 0; i < 16; ++i) {
        sRomHash[i * 2] = hexDigits[(digest[i] >> 4) & 0xF];
        sRomHash[i * 2 + 1] = hexDigits[digest[i] & 0xF];
    }
    sRomHash[32] = '\0';

    LogLine("ROM IDENTIFIED: md5=%s size=%lu", sRomHash, (unsigned long)gRomSize);
    return sRomHash;
}

/* Guards against starting a second load while one is still in flight, and
 * paces the retries after a failure.
 *
 * Without this the per-frame "is the game loaded yet?" check kept starting
 * fresh loads, each aborting the last with RC_ABORTED ("the requested game is
 * no longer active") and pulling the 40KB achievement set down again. The
 * load could never finish, and the console spent every frame on it. */
static bool sLoadInFlight = false;
static int sLoadRetryDelay = 0;
static int sLoadAttempts = 0;

#define RA_LOAD_RETRY_FRAMES 600 /* 10s at 60fps */
#define RA_LOAD_MAX_ATTEMPTS 5

static void LoadGameCallback(int result, const char* error_message, rc_client_t* client, void* userdata) {
    (void)client;
    (void)userdata;

    sLoadInFlight = false;
    sLoadRetryDelay = RA_LOAD_RETRY_FRAMES;

    if (result == RC_OK) {
        const rc_client_game_t* game = rc_client_get_game_info(sClient);
        RefreshAchievementList();
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "GAME %lu, %lu ACHIEVEMENTS",
                 (unsigned long)(game ? game->id : 0), (unsigned long)sAchievementCount);
        LogLine("GAME LOADED: id=%lu title='%s' hash=%s achievements=%lu",
                (unsigned long)(game ? game->id : 0),
                (game && game->title) ? game->title : "",
                (game && game->hash) ? game->hash : "",
                (unsigned long)sAchievementCount);
    } else if (result == RC_NO_GAME_LOADED) {
        /* The hash resolved to no game: an unrecognised ROM, not an error,
         * and retrying will not change the answer. */
        sLoadAttempts = RA_LOAD_MAX_ATTEMPTS;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "ROM NOT RECOGNISED BY RA");
        LogLine("GAME LOAD: hash not recognised");
    } else {
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "%s", error_message ? error_message : "LOAD FAILED");
        LogLine("GAME LOAD FAILED (%d): %s", result, error_message ? error_message : "");
    }
}

static void BeginLoadGame(void) {
    const char* hash;

    if (!sClient || sLoadInFlight || rc_client_is_game_loaded(sClient)) {
        return;
    }
    if (sLoadRetryDelay > 0 || sLoadAttempts >= RA_LOAD_MAX_ATTEMPTS) {
        return;
    }

    hash = RomHash();
    if (!hash) {
        return; /* the ROM is not mapped yet */
    }

    sLoadInFlight = true;
    sLoadAttempts++;
    rc_client_begin_load_game(sClient, hash, LoadGameCallback, NULL);
}

static void LoginCallback(int result, const char* error_message, rc_client_t* client, void* userdata) {
    (void)client;
    (void)userdata;

    if (result != RC_OK) {
        sRAStatus = (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN)
                        ? RA_STATUS_ERROR : RA_STATUS_OFFLINE;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "%s", error_message ? error_message : "LOGIN FAILED");
        LogLine("LOGIN FAILED (%d): %s", result, error_message ? error_message : "");
        return;
    }

    const rc_client_user_t* user = rc_client_get_user_info(sClient);
    if (user) {
        snprintf(sRAUsername, sizeof(sRAUsername), "%s", user->username ? user->username : "");
        snprintf(sRAToken, sizeof(sRAToken), "%s", user->token ? user->token : "");
        /* Persist the token so the next launch logs in without a password. */
        extern void Port_Config_Save(void);
        Port_Config_Save();
    }

    sRAStatus = RA_STATUS_CONNECTED;
    snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "CONNECTED");
    LogLine("LOGIN OK: %s", sRAUsername);

    /* A fresh session deserves a fresh set of load attempts. */
    sLoadAttempts = 0;
    sLoadRetryDelay = 0;

    BeginLoadGame();
}

static void BeginLogin(const char* password) {
    if (!sClient) {
        sRAStatus = RA_STATUS_ERROR;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "RA CLIENT NOT READY");
        return;
    }
    if (sRAUsername[0] == '\0') {
        sRAStatus = RA_STATUS_NO_ACCOUNT;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "NO USERNAME SET");
        return;
    }

    sRAStatus = RA_STATUS_CONNECTING;
    snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "CONNECTING TO RA...");

    if (password && password[0]) {
        rc_client_begin_login_with_password(sClient, sRAUsername, password, LoginCallback, NULL);
    } else if (sRAToken[0]) {
        rc_client_begin_login_with_token(sClient, sRAUsername, sRAToken, LoginCallback, NULL);
    } else {
        sRAStatus = RA_STATUS_NO_ACCOUNT;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "NO PASSWORD OR TOKEN; USE LOGIN");
    }
}

/* ========================================================================= */
/* Lifecycle                                                                 */
/* ========================================================================= */

static void ClientLog(const char* message, const rc_client_t* client) {
    (void)client;
    LogLine("rcheevos: %s", message);
}

void Port_RA_Init(void) {
    if (sClient) {
        return;
    }

    /* Stamped so the log identifies the build that wrote it: diagnosing this
     * module from the log is otherwise guesswork about whether the console is
     * even running the version being discussed. */
    LogLine("--- Port_RA_Init, mzm " RA_PLATFORM_NAME " %s ---", MZM_PORT_VERSION_LABEL);

    EnsureWorkerThread();

    sClient = rc_client_create(ReadMemory, ServerCall);
    if (!sClient) {
        sRAStatus = RA_STATUS_ERROR;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "RCHEEVOS INIT FAILED");
        return;
    }

#ifdef PORT_WIIU_DEBUG
    {
        /* The Wii U's debug build against a test server (tools/ra-mock-server.py): its address, such as
         * http://192.168.1.2:8534, in debug/ra-host.txt. */
        char host[128];
        FILE* f = fopen(PORT_DEBUG_DIR "/ra-host.txt", "r");
        if (f) {
            if (fgets(host, sizeof(host), f)) {
                host[strcspn(host, "\r\n")] = '\0';
                rc_client_set_host(sClient, host);
                LogLine("TEST SERVER: %s", host);
            }
            fclose(f);
        }
    }
#endif
    rc_client_set_event_handler(sClient, EventHandler);
    rc_client_set_hardcore_enabled(sClient, sRAHardcore ? 1 : 0);
    rc_client_enable_logging(sClient, RC_CLIENT_LOG_LEVEL_WARN, ClientLog);

    if (sRAEnabled && sRAUsername[0] != '\0' && sRAToken[0] != '\0') {
        BeginLogin(NULL);
    } else if (sRAEnabled) {
        sRAStatus = RA_STATUS_NO_ACCOUNT;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "NO SAVED LOGIN; USE LOGIN");
    } else {
        sRAStatus = RA_STATUS_DISABLED;
    }
}

void Port_RA_Shutdown(void) {
    /* Stop the worker before destroying the client: a request in flight is
     * holding an rc_client callback pointer. */
    sWorkerStop = true;
#ifdef RA_CURL_PORT
    if (sWorkerRunning) {
        pthread_join(sWorkerThread, NULL);
        sWorkerRunning = false;
    }
#else
    if (sWorkerThread) {
        threadJoin(sWorkerThread, U64_MAX);
        threadFree(sWorkerThread);
        sWorkerThread = NULL;
        sWorkerRunning = false;
    }
#endif
    FreeBadges();

    if (sClient) {
        rc_client_destroy(sClient);
        sClient = NULL;
    }
    if (sHttpInitialized) {
#ifdef RA_CURL_PORT
        RaNet_Release();
#else
        httpcExit();
#endif
        sHttpInitialized = false;
    }
}

void Port_RA_Update(void) {
    DrainServerResponses();

    if (sLoadRetryDelay > 0) {
        --sLoadRetryDelay;
    }

    if (sClient) {
        /* Keeps the session alive and retries pending unlocks while the game
         * itself is not running frames. */
        rc_client_idle(sClient);
    }

    ToastLock();
    if (sToast.active) {
        if (sToast.timer > 0) {
            --sToast.timer;
        } else {
            sToast.active = false;
        }
    }
    if (!sToast.active && sToastQueueCount > 0) {
        StartToastLocked(&sToastQueue[sToastQueueHead]);
        sToastQueueHead = (sToastQueueHead + 1) % RA_TOAST_QUEUE_MAX;
        --sToastQueueCount;
    }
    RaLock_Unlock(&sToastLock);
}

void Port_RA_EvaluateTriggers(void) {
    if (!sClient || !sRAEnabled) {
        return;
    }

    /* The ROM is not mapped yet when Port_RA_Init runs, so the game is
     * identified on the first frame that has one. */
    if (!rc_client_is_game_loaded(sClient) && sRAStatus == RA_STATUS_CONNECTED) {
        BeginLoadGame();
    }

    rc_client_do_frame(sClient);
}

/* ========================================================================= */
/* Settings and status, read by the bottom-screen UI                         */
/* ========================================================================= */

bool Port_RA_IsEnabled(void) { return sRAEnabled; }

void Port_RA_SetEnabled(bool enabled) {
    sRAEnabled = enabled;
    if (!enabled) {
        sRAStatus = RA_STATUS_DISABLED;
        return;
    }
    if (sRAUsername[0] != '\0' && sRAToken[0] != '\0') {
        BeginLogin(NULL);
    } else {
        /* Turning achievements on is not logging in. Without a saved token
         * there is nothing to connect with, and calling that "offline" sends
         * people hunting for a network fault that does not exist. */
        sRAStatus = RA_STATUS_NO_ACCOUNT;
        snprintf(sLastStatusMsg, sizeof(sLastStatusMsg), "NOT LOGGED IN; USE LOGIN");
    }
}

bool Port_RA_IsHardcore(void) { return sRAHardcore; }

bool Port_RA_HardcoreAllowed(void) {
    /* Always off for now: RetroAchievements does not sanction unofficial
     * ports, so a hardcore unlock from this build would never be honoured.
     * Rather than let players grind a run under rules that will not count,
     * the mode is forced off and its toggle is removed from the settings
     * UI. Everything else (the rc_client hardcore flag, the gold
     * hardcore-styled toast, the HC unlock counters) is left intact so this
     * is a one-line change to undo if that ever changes.
     *
     * (Debug-tools builds carry a god-mode / no-clip cheat harness and were
     * already barred here for the same "must never count" reason.) */
    return false;
}

void Port_RA_SetHardcore(bool hardcore) {
    if (hardcore && !Port_RA_HardcoreAllowed()) {
        hardcore = false;
    }
    sRAHardcore = hardcore;
    if (sClient) {
        rc_client_set_hardcore_enabled(sClient, sRAHardcore ? 1 : 0);
        RefreshAchievementList();
    }
}

bool Port_RA_GetNotificationSound(void) { return sRANotifSound; }
void Port_RA_SetNotificationSound(bool sound) { sRANotifSound = sound; }

bool Port_RA_GetNotifyOnTopScreen(void) { return sRANotifyTop; }
void Port_RA_SetNotifyOnTopScreen(bool onTop) { sRANotifyTop = onTop; }

/* Fires a sample unlock toast (with the jingle, if the sound is on) so the
 * player can see where it lands before an achievement actually unlocks.
 * Same struct a real unlock fills, so it honours the bottom/top setting and
 * the on-screen duration exactly. */
void Port_RA_ShowPreviewToast(void) {
    RaToast toast;

    memset(&toast, 0, sizeof(toast));
    static const char* const kPreview[8] = { "PREVIEW", "PREVIEW", "PREVIEW", "VORSCHAU",
                                             "APERCU", "ANTEPRIMA", "VISTA PREVIA", "PREVIA" };
    const int lang = Port_BottomUI_Language();
    snprintf(toast.title, sizeof(toast.title), "%s", kPreview[(lang >= 0 && lang < 8) ? lang : 2]);
    toast.badge[0] = '\0'; /* no badge -> drawn trophy fallback */
    toast.points = 5;
    toast.hardcore = false;

    ToastLock();
    StartToastLocked(&toast); /* 3 s at 60 fps, same as a real unlock */
    RaLock_Unlock(&sToastLock);
}

const char* Port_RA_GetUsername(void) { return sRAUsername; }

void Port_RA_SetUsername(const char* username) {
    if (username) {
        snprintf(sRAUsername, sizeof(sRAUsername), "%s", username);
    }
}

const char* Port_RA_GetToken(void) { return sRAToken; }

void Port_RA_SetToken(const char* token) {
    if (token) {
        snprintf(sRAToken, sizeof(sRAToken), "%s", token);
    }
}

#ifdef RA_CURL_PORT
/* The system's keyboard (the Vita's IME dialog, frontend_vita.c; the Wii U's and the PC's text
 * box, frontend_sdl.c), once for the name and once for the password. */
void Port_RA_PromptLogin(void) {
    char inputUser[64] = { 0 };
    char inputPass[64] = { 0 };

    if (!RaTextInput("RetroAchievements: username", sRAUsername, false, inputUser,
                                 sizeof(inputUser)) ||
        inputUser[0] == '\0') {
        return;
    }
    if (!RaTextInput("RetroAchievements: password", "", true, inputPass, sizeof(inputPass)) ||
        inputPass[0] == '\0') {
        return;
    }

    Port_RA_SetUsername(inputUser);
    sRAEnabled = true;
    BeginLogin(inputPass);
    memset(inputPass, 0, sizeof(inputPass));
}
#else
void Port_RA_PromptLogin(void) {
    SwkbdState swkbd;
    char inputUser[64] = { 0 };
    char inputPass[64] = { 0 };
    SwkbdButton btn;

    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
    swkbdSetHintText(&swkbd, "Enter RetroAchievements Username");
    if (sRAUsername[0] != '\0') {
        swkbdSetInitialText(&swkbd, sRAUsername);
    }
    btn = swkbdInputText(&swkbd, inputUser, sizeof(inputUser));
    if (btn != SWKBD_BUTTON_CONFIRM || inputUser[0] == '\0') {
        return;
    }

    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
    swkbdSetPasswordMode(&swkbd, SWKBD_PASSWORD_HIDE_DELAY);
    swkbdSetHintText(&swkbd, "Enter RetroAchievements Password");
    btn = swkbdInputText(&swkbd, inputPass, sizeof(inputPass));
    if (btn != SWKBD_BUTTON_CONFIRM || inputPass[0] == '\0') {
        return;
    }

    Port_RA_SetUsername(inputUser);
    sRAEnabled = true;
    BeginLogin(inputPass);
    memset(inputPass, 0, sizeof(inputPass));
}
#endif

RetroAchievementsStatus Port_RA_GetStatus(void) { return sRAStatus; }

const char* Port_RA_GetLastDebugLog(void) {
    return sLastStatusMsg[0] != '\0' ? sLastStatusMsg : "NO NETWORK LOG";
}

const char* Port_RA_GetStatusString(int lang) {
    switch (lang) {
        case 0: /* JP */
        case 1: /* HIRA */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "むこう";
                case RA_STATUS_OFFLINE: return "オフライン";
                case RA_STATUS_CONNECTING: return "せつぞくちゅう...";
                case RA_STATUS_CONNECTED: return "せつぞくずみ";
                case RA_STATUS_ERROR: return "ログインエラー";
                case RA_STATUS_NO_ACCOUNT: return "みとうろく";
            }
            break;
        case 3: /* DE */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "DEAKTIVIERT";
                case RA_STATUS_OFFLINE: return "OFFLINE";
                case RA_STATUS_CONNECTING: return "VERBINDEN...";
                case RA_STATUS_CONNECTED: return "VERBUNDEN";
                case RA_STATUS_ERROR: return "ANMELDEFEHLER";
                case RA_STATUS_NO_ACCOUNT: return "NICHT ANGEMELDET";
            }
            break;
        case 4: /* FR */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "DESACTIVE";
                case RA_STATUS_OFFLINE: return "HORS LIGNE";
                case RA_STATUS_CONNECTING: return "CONNEXION...";
                case RA_STATUS_CONNECTED: return "CONNECTE";
                case RA_STATUS_ERROR: return "ERREUR LOGIN";
                case RA_STATUS_NO_ACCOUNT: return "NON CONNECTE";
            }
            break;
        case 5: /* IT */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "DISATTIVATO";
                case RA_STATUS_OFFLINE: return "NON IN LINEA";
                case RA_STATUS_CONNECTING: return "CONNESSIONE...";
                case RA_STATUS_CONNECTED: return "CONNESSO";
                case RA_STATUS_ERROR: return "ERRORE LOGIN";
                case RA_STATUS_NO_ACCOUNT: return "NON COLLEGATO";
            }
            break;
        case 6: /* ES */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "DESACTIVADO";
                case RA_STATUS_OFFLINE: return "SIN CONEXION";
                case RA_STATUS_CONNECTING: return "CONECTANDO...";
                case RA_STATUS_CONNECTED: return "CONECTADO";
                case RA_STATUS_ERROR: return "ERROR DE LOGIN";
                case RA_STATUS_NO_ACCOUNT: return "SIN CUENTA";
            }
            break;
        default: /* EN */
            switch (sRAStatus) {
                case RA_STATUS_DISABLED: return "DISABLED";
                case RA_STATUS_OFFLINE: return "OFFLINE";
                case RA_STATUS_CONNECTING: return "CONNECTING...";
                case RA_STATUS_CONNECTED: return "CONNECTED";
                case RA_STATUS_ERROR: return "LOGIN ERROR";
                case RA_STATUS_NO_ACCOUNT: return "NOT LOGGED IN";
            }
            break;
    }
    return "UNKNOWN";
}

uint32_t Port_RA_GetAchievementCount(void) { return sAchievementCount; }

uint32_t Port_RA_GetUnlockedCount(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < sAchievementCount; ++i) {
        if (sAchievements[i].unlocked) ++count;
    }
    return count;
}

uint32_t Port_RA_GetHardcoreUnlockedCount(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < sAchievementCount; ++i) {
        if (sAchievements[i].hardcoreUnlocked) ++count;
    }
    return count;
}

uint32_t Port_RA_GetTotalPoints(void) {
    uint32_t points = 0;
    for (uint32_t i = 0; i < sAchievementCount; ++i) {
        points += sAchievements[i].points;
    }
    return points;
}

uint32_t Port_RA_GetUnlockedPoints(void) {
    uint32_t points = 0;
    for (uint32_t i = 0; i < sAchievementCount; ++i) {
        if (sAchievements[i].unlocked) points += sAchievements[i].points;
    }
    return points;
}

const RetroAchievementItem* Port_RA_GetAchievement(uint32_t index) {
    return (index < sAchievementCount) ? &sAchievements[index] : NULL;
}

uint32_t Port_RA_GetSubsetCount(void) { return sSubsetCount; }

const RetroAchievementSubset* Port_RA_GetSubset(uint32_t index) {
    return (index < sSubsetCount) ? &sSubsets[index] : NULL;
}

void Port_RA_SetListSubset(uint32_t subsetId) {
    if (sViewSubset == subsetId) return;
    sViewSubset = subsetId;
    RebuildView();
}

uint32_t Port_RA_GetListSubset(void) { return sViewSubset; }

void Port_RA_SetListSort(RetroAchievementSort sort) {
    if (sort >= RA_SORT_COUNT || sViewSort == sort) return;
    sViewSort = sort;
    RebuildView();
}

RetroAchievementSort Port_RA_GetListSort(void) { return sViewSort; }

void Port_RA_SetListDescending(bool descending) {
    if (sViewDescending == descending) return;
    sViewDescending = descending;
    RebuildView();
}

bool Port_RA_GetListDescending(void) { return sViewDescending; }

uint32_t Port_RA_GetViewCount(void) { return sViewCount; }

const RetroAchievementItem* Port_RA_GetViewAchievement(uint32_t index) {
    return (index < sViewCount) ? &sAchievements[sView[index]] : NULL;
}

/* Toast Graphic & Text Drawing */
static const uint8_t* GetToastGlyph(char c) {
    static const uint8_t digits[10][7] = {
        { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, /* 0 */
        { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
        { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, /* 2 */
        { 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E }, /* 3 */
        { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, /* 4 */
        { 0x1F, 0x10, 0x10, 0x1E, 0x01, 0x01, 0x1E }, /* 5 */
        { 0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E }, /* 6 */
        { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
        { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, /* 8 */
        { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E }, /* 9 */
    };
    static const uint8_t letters[26][7] = {
        { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* A */
        { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, /* B */
        { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, /* C */
        { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C }, /* D */
        { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, /* E */
        { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, /* F */
        { 0x0E, 0x11, 0x10, 0x13, 0x11, 0x11, 0x0F }, /* G */
        { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* H */
        { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* I */
        { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, /* J */
        { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, /* K */
        { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, /* L */
        { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 }, /* M */
        { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 }, /* N */
        { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* O */
        { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, /* P */
        { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, /* Q */
        { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, /* R */
        { 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E }, /* S */
        { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* T */
        { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* U */
        { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, /* V */
        { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A }, /* W */
        { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, /* X */
        { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 }, /* Y */
        { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F }, /* Z */
    };
    static const uint8_t colon[7]   = { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 };
    static const uint8_t dot[7]     = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C };
    static const uint8_t exclam[7]  = { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 };
    static const uint8_t plus[7]    = { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 };
    static const uint8_t lbracket[7]= { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E };
    static const uint8_t rbracket[7]= { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E };
    static const uint8_t comma[7]   = { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 };
    static const uint8_t semicol[7] = { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08 };
    static const uint8_t apos[7]    = { 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t quote[7]   = { 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t dash[7]    = { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 };
    static const uint8_t slash[7]   = { 0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10 };
    static const uint8_t question[7]= { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 };

    static const uint8_t n_tilde[7] = { 0x1A, 0x00, 0x11, 0x19, 0x15, 0x13, 0x11 }; /* Ñ */
    static const uint8_t c_cedil[7] = { 0x0E, 0x11, 0x10, 0x10, 0x11, 0x0E, 0x04 }; /* Ç */
    static const uint8_t a_acute[7] = { 0x02, 0x04, 0x0E, 0x11, 0x1F, 0x11, 0x11 }; /* Á */
    static const uint8_t e_acute[7] = { 0x02, 0x04, 0x1F, 0x10, 0x1E, 0x10, 0x1F }; /* É */
    static const uint8_t i_acute[7] = { 0x02, 0x04, 0x0E, 0x04, 0x04, 0x04, 0x0E }; /* Í */
    static const uint8_t o_acute[7] = { 0x02, 0x04, 0x0E, 0x11, 0x11, 0x11, 0x0E }; /* Ó */
    static const uint8_t u_acute[7] = { 0x02, 0x04, 0x11, 0x11, 0x11, 0x11, 0x0E }; /* Ú */
    static const uint8_t a_umlaut[7]= { 0x0A, 0x00, 0x0E, 0x11, 0x1F, 0x11, 0x11 }; /* Ä */
    static const uint8_t o_umlaut[7]= { 0x0A, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E }; /* Ö */
    static const uint8_t u_umlaut[7]= { 0x0A, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0E }; /* Ü */
    static const uint8_t eszett[7]  = { 0x1E, 0x11, 0x1E, 0x11, 0x11, 0x11, 0x1C }; /* ß */

    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= 'a' && c <= 'z') return letters[c - 'a'];
    if (c == ':') return colon;
    if (c == '.') return dot;
    if (c == '!') return exclam;
    if (c == '+') return plus;
    if (c == '(' || c == '[') return lbracket;
    if (c == ')' || c == ']') return rbracket;
    if (c == ',') return comma;
    if (c == ';') return semicol;
    if (c == '\'') return apos;
    if (c == '"') return quote;
    if (c == '-') return dash;
    if (c == '/') return slash;
    if (c == '?') return question;

    switch ((uint8_t)c) {
        case 0xD1: case 0xF1: return n_tilde;
        case 0xC7: case 0xE7: return c_cedil;
        case 0xC1: case 0xE1: case 0xC0: case 0xE0: return a_acute;
        case 0xC9: case 0xE9: case 0xC8: case 0xE8: case 0xCA: case 0xEA: return e_acute;
        case 0xCD: case 0xED: case 0xCC: case 0xEC: return i_acute;
        case 0xD3: case 0xF3: case 0xD2: case 0xF2: return o_acute;
        case 0xDA: case 0xFA: case 0xD9: case 0xF9: return u_acute;
        case 0xC4: case 0xE4: return a_umlaut;
        case 0xD6: case 0xF6: return o_umlaut;
        case 0xDC: case 0xFC: return u_umlaut;
        case 0xDF: return eszett;
        default: break;
    }
    return NULL;
}

static const uint8_t* GetToastUtf8Glyph(const char** textPtr) {
    const uint8_t* s = (const uint8_t*)*textPtr;
    if (!*s) return NULL;
    if (s[0] < 0x80) {
        (*textPtr)++;
        return GetToastGlyph((char)s[0]);
    }
    if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        uint16_t code = (uint16_t)(((s[0] & 0x1F) << 6) | (s[1] & 0x3F));
        *textPtr += 2;
        if (code >= 0x00A0 && code <= 0x00FF) {
            return GetToastGlyph((char)code);
        }
        return NULL;
    }
    if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        const uint16_t code = (uint16_t)(((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F));
        *textPtr += 3;
        if (code == 0x2018 || code == 0x2019) return GetToastGlyph('\'');
        if (code == 0x201C || code == 0x201D) return GetToastGlyph('"');
        return NULL;
    }
    if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) { *textPtr += 4; return NULL; }
    (*textPtr)++;
    return NULL;
}

/* Every coordinate here is snapped to a whole pixel. The bitmap font is
 * drawn as integer rects (1px at scale 1.0, 1-2px at 1.25) so a non-integer
 * scale can't land a glyph edge on a fractional pixel -- that is what made
 * the top-screen toast text look fuzzy / jittery in 3D. With integer
 * coordinates the only per-eye difference is the whole-pixel parallax
 * shift, same as every other stereo overlay. Inputs are all >= 0 here, so
 * (int)v is a floor. */
static void DrawToastText(int ox, int oy, const char* text, uint32_t color, float scale) {
    const int adv = (int)(6.0f * scale + 0.5f);
    while (*text) {
        const uint8_t* glyph = GetToastUtf8Glyph(&text);
        if (!glyph) { ox += adv; continue; }
        for (int row = 0; row < 7; ++row) {
            int y0 = oy + (int)((float)row * scale);
            int y1 = oy + (int)((float)(row + 1) * scale);
            if (y1 <= y0) y1 = y0 + 1;
            uint8_t rowVal = glyph[row];
            for (int col = 0; col < 5;) {
                if ((rowVal & (1u << (4 - col))) == 0) { ++col; continue; }
                int end = col + 1;
                while (end < 5 && (rowVal & (1u << (4 - end))) != 0) ++end;
                int x0 = ox + (int)((float)col * scale);
                int x1 = ox + (int)((float)end * scale);
                if (x1 <= x0) x1 = x0 + 1;
                RaRect((float)x0, (float)y0, 0.96f,
                                  (float)(x1 - x0), (float)(y1 - y0), color);
                col = end;
            }
        }
        ox += adv;
    }
}

/* Draws the toast box + text. screenW centres it; xShift is the per-eye
 * stereo parallax offset (0 on the bottom screen); scale sizes the whole
 * thing -- 1.0 on the 320px bottom screen, 1.25 on the 400px top screen so
 * it covers the same fraction of the wider panel instead of reading small.
 * xShift is NOT scaled: parallax is a fixed pixel amount. Everything is
 * pixel-snapped -- see DrawToastText. */
static void RA_DrawToast(float screenW, float xShift, float scale) {
    bool hc = sToast.hardcore;

    /* S(k): k design-units at the current scale, floored to a whole pixel. */
    #define S(k) ((int)((float)(k) * scale))

    const int boxW = S(280);
    const int boxH = S(36);
    const int boxX = (int)((screenW - (float)boxW) / 2.0f + xShift);
    const int boxY = S(6);

    /* Hardcore and softcore toasts read differently at a glance: hardcore gets
     * a gold double frame and a red accent stripe, softcore a single green
     * frame and no stripe. */
    uint32_t frameCol = hc ? RA_COLOR(255, 215, 0, 255) : RA_COLOR(80, 220, 120, 255);
    uint32_t accentCol = hc ? RA_COLOR(230, 60, 60, 255) : RA_COLOR(40, 150, 90, 255);

    RaRect((float)boxX, (float)boxY, 0.94f, (float)boxW, (float)boxH, frameCol);
    RaRect((float)(boxX + S(1)), (float)(boxY + S(1)), 0.945f,
                      (float)(boxW - S(2)), (float)(boxH - S(2)), RA_COLOR(14, 20, 32, 250));
    if (hc) {
        RaRect((float)(boxX + S(2)), (float)(boxY + S(2)), 0.946f, (float)(boxW - S(4)), (float)S(1), frameCol);
        RaRect((float)(boxX + S(2)), (float)(boxY + boxH - S(3)), 0.946f, (float)(boxW - S(4)), (float)S(1), frameCol);
    }
    RaRect((float)(boxX + S(2)), (float)(boxY + S(2)), 0.95f, (float)S(2), (float)(boxH - S(4)), accentCol);

    /* Achievement badge on the left. Falls back to a drawn trophy when the
     * 20x20 pixel copy for this badge is not bundled. */
    const int iconX = boxX + S(7);
    const int iconY = boxY + S(8);
    const uint32_t* badge = Port_RA_GetBadgePixels(sToast.badge);
    if (badge) {
        RaRect((float)(iconX - S(1)), (float)(iconY - S(1)), 0.955f, (float)S(22), (float)S(22), frameCol);
        for (int by = 0; by < 20; ++by) {
            int py0 = iconY + (int)((float)by * scale);
            int py1 = iconY + (int)((float)(by + 1) * scale);
            if (py1 <= py0) py1 = py0 + 1;
            for (int bx = 0; bx < 20; ++bx) {
                int px0 = iconX + (int)((float)bx * scale);
                int px1 = iconX + (int)((float)(bx + 1) * scale);
                if (px1 <= px0) px1 = px0 + 1;
                RaRect((float)px0, (float)py0, 0.96f,
                                  (float)(px1 - px0), (float)(py1 - py0), badge[by * 20 + bx]);
            }
        }
    } else {
        uint32_t goldCol = RA_COLOR(255, 215, 0, 255);
        RaRect((float)(iconX + S(4)), (float)iconY, 0.96f, (float)S(12), (float)S(7), goldCol);
        RaRect((float)(iconX + S(8)), (float)(iconY + S(7)), 0.96f, (float)S(4), (float)S(6), goldCol);
        RaRect((float)(iconX + S(5)), (float)(iconY + S(13)), 0.96f, (float)S(10), (float)S(3), goldCol);
    }

    const int textX = boxX + S(34);
    /* In the interface's language; Japanese gets English (this font has no kana). */
    static const char* const kUnlocked[8] = { "ACHIEVEMENT UNLOCKED", "ACHIEVEMENT UNLOCKED", "ACHIEVEMENT UNLOCKED",
                                              "ERFOLG FREIGESCHALTET", "SUCCES DEBLOQUE", "OBIETTIVO SBLOCCATO",
                                              "LOGRO DESBLOQUEADO", "CONQUISTA DESBLOQUEADA" };
    const int lang = Port_BottomUI_Language();
    char headBuf[64];
    snprintf(headBuf, sizeof(headBuf), hc ? "! %s (HARDCORE) !" : "! %s !", kUnlocked[(lang >= 0 && lang < 8) ? lang : 2]);
    DrawToastText(textX, boxY + S(6), headBuf, hc ? RA_COLOR(255, 120, 120, 255) : frameCol, scale);

    char titleBuf[80];
    snprintf(titleBuf, sizeof(titleBuf), "%s (+%lu PTS)", sToast.title, (unsigned long)sToast.points);
    DrawToastText(textX, boxY + S(20), titleBuf, RA_COLOR(255, 255, 255, 255), scale);

    #undef S
}

/* Bottom screen: called from the bottom UI's own C2D pass, so the render
 * state is already what RA_DrawToast wants. Skipped when the player put the
 * toast on the top screen. */
#ifdef __vita__
/* The Vita has one screen: the toast is drawn over everything by the frontend
 * (Port_RA_RenderToastOverlayVita), never inside the options overlay. */
void Port_RA_RenderToastOverlay(void) {}

/* frontend_vita.c, at the end of every frame: at the top of the 960x544 screen, three times the
 * 3DS's bottom-screen size (the share of the width the top-screen toast has on the 3DS). */
void Port_RA_RenderToastOverlayVita(void) {
    bool active;
    ToastLock();
    active = sToast.active;
    RaLock_Unlock(&sToastLock);
    if (!active) return;
    RA_DrawToast(960.0f, 0.0f, 3.0f);
}
#elif defined(PORT_PC_NET) || defined(__WIIU__)
/* The PC's single window and the Wii U's TV: drawn over the game by screens_pc.c (Screens_FillOverlayRect), at the
 * share of the width the Vita's has, never inside the options overlay. */
void Port_RA_RenderToastOverlay(void) {}

bool Port_RA_ToastActive(void) {
    bool active;
    ToastLock();
    active = sToast.active;
    RaLock_Unlock(&sToastLock);
    return active;
}

void Port_RA_RenderToastOverlayPc(float screenW, float scale) {
    if (!Port_RA_ToastActive()) return;
    RA_DrawToast(screenW, 0.0f, scale);
}
#else
void Port_RA_RenderToastOverlay(void) {
    if (!sToast.active || sRANotifyTop) return;
    RA_DrawToast(320.0f, 0.0f, 1.0f);
}

/* Top screen: called once per eye from the GPU renderer right after the FPS
 * overlay, so it lands in front of everything. Flush + reset the TEV first
 * (same reason as PlatformGpu3DS_DrawFpsOverlay: textured tile quads may
 * still be queued, and RA_DrawToast draws only solid rects). */
void Port_RA_RenderToastOverlayTop(float eyeXOffset) {
    if (!sToast.active || !sRANotifyTop) return;
    extern void PlatformGpu3DS_ResetSolidTexEnv(void);
    C2D_Flush();
    PlatformGpu3DS_ResetSolidTexEnv();
    /* 400/320: match the fraction of screen width the bottom-screen toast
     * covers, so it does not read smaller on the wider top panel. */
    RA_DrawToast(400.0f, eyeXOffset, 1.25f);
}
#endif
