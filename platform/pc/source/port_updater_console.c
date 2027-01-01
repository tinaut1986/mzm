/* The consoles' self-updater (Wii U and PS Vita): the same releases endpoint, notes and
 * prompts as the 3DS one (platform/3ds/source/port_updater_3ds.c), with each console's own
 * release tags and asset (port_updater_parse.c: "wiiu-vX.Y.Z" / "vita-vX.Y.Z" and the general
 * "vX.Y.Z"; the .wuhb / the .vpk).
 *
 * Wii U: the WUHB is downloaded next to the one Aroma runs (WIIU_DATA_DIR, the folder of the
 * ROM and the save) and put in its place once whole; the new version runs from the next launch.
 *
 * PS Vita: the system does not let a running app replace its own eboot.bin (0x8001000D, what
 * broke Sonic Mania's v0.5.0 and v0.5.1 updaters), so the game does not touch ux0:app. The VPK
 * (a zip) is downloaded to ux0:data/mzm/update/ and unpacked into update/pkg; the game writes
 * update/install.txt, installs its helper (Metroid Zero Mission Updater, MZMU00001: the new
 * package's app0:helper/ if it has one, else this one's; platform/pc/vita/helper/main.c), opens
 * it and closes. The helper installs the new version over the old one with the system
 * installer (a failure leaves the old one) and opens the game, which uninstalls the helper at
 * its next start. The same scheme as VSA's updater. If the helper cannot be
 * installed (the system installer needs an unsafe homebrew: vita-make-fself -s), the VPK stays
 * in the update folder and the message says to install it with VitaShell.
 *
 * Linux (the Steam Deck package, PORT_PC_NET): the release's mzm-linux-vX.Y.Z.tar.gz (the
 * package's folder: the binary, its launcher and libraries, no ROM, save or settings) is
 * downloaded to mzm-pc-data/update/mzm-linux.tar.gz.part and renamed once whole. The game cannot
 * swap its own binary or the launcher running it, so the launcher (steamdeck/mzm-deck.sh) does it:
 * RESTART exits with UPDATER_RESTART_CODE, and the launcher unpacks the file over its folder and
 * starts the new version; an update left there when the game was closed is applied at the next
 * start. Only the package can do that: started otherwise (no MZM_PACKAGE in the environment) the
 * game checks but does not download. libcurl is opened at run time (pc_net.c). */
#if defined(__WIIU__) || defined(__vita__) || defined(PORT_PC_NET)

#include <SDL.h>
#ifdef PORT_PC_NET
#include "pc_net.h"
#else
#include <curl/curl.h>
#endif
#ifdef __WIIU__
#include <nn/ac.h>
#include <sysapp/launch.h>
#elif defined(__vita__)
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <stdarg.h>
#include <zlib.h>

#include "pkg.h"
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_updater_3ds.h"
#include "port_updater_parse.h"
#ifdef __WIIU__
#include "wiiu_support.h"
#else
#include "port_paths.h"
#endif

#ifndef MZM_PORT_VERSION
#define MZM_PORT_VERSION "v0.0.0"
#endif

#define UPDATER_DEFAULT_URL "https://api.github.com/repos/tinaut1986/mzm/releases?per_page=8"
#define UPDATER_URL_MAX 200
#ifdef __WIIU__
#define UPDATER_AGENT "mzm-wiiu-updater/"
#define UPDATER_WUHB_PATH WIIU_DATA_DIR "/mzm-wiiu.wuhb"
#define UPDATER_PART_PATH WIIU_DATA_DIR "/mzm-wiiu.wuhb.part"
#define UPDATER_OLD_PATH WIIU_DATA_DIR "/mzm-wiiu.wuhb.old"
#define UPDATER_SETTINGS_PATH WIIU_DATA_DIR "/updater.ini"
#elif defined(PORT_PC_NET)
#define UPDATER_AGENT "mzm-linux-updater/"
#define UPDATER_TAR_PATH PORT_UPDATE_DIR "/mzm-linux.tar.gz" /* steamdeck/mzm-deck.sh unpacks it */
#define UPDATER_PART_PATH PORT_UPDATE_DIR "/mzm-linux.tar.gz.part"
#define UPDATER_SETTINGS_PATH PORT_APP_DIR "/updater.ini"
#define UPDATER_RESTART_CODE 42 /* the launcher: apply the update and start again */
#else
#ifndef VITA_TITLE_ID
#define VITA_TITLE_ID "MZMV00001"
#endif
#define UPDATER_AGENT "mzm-vita-updater/"
#define UPDATER_VPK_PATH PORT_UPDATE_DIR "/mzm-vita.vpk"
#define UPDATER_PART_PATH PORT_UPDATE_DIR "/mzm-vita.vpk.part"
#define UPDATER_APP_DIR "ux0:app/" VITA_TITLE_ID
#define UPDATER_PKG_DIR PORT_UPDATE_DIR "/pkg"      /* the unpacked new version */
#define UPDATER_MARK PORT_UPDATE_DIR "/install.txt" /* tells the helper to install it */
#define HELPER_ID "MZMU00001"                       /* platform/pc/vita/helper/main.c */
#define HELPER_STAGE PORT_APP_DIR "/helper"
#define UPDATER_SETTINGS_PATH PORT_APP_DIR "/updater.ini"
#endif
#define UPDATER_JSON_MAX (192 * 1024)
#define UPDATER_CHUNK (64 * 1024)
#define UPDATER_FILE_BUF (256 * 1024)
#define UPDATER_MSG_MAX 64
#define UPDATER_NOTES_MAX 6144

typedef enum { JOB_CHECK, JOB_AUTO_CHECK, JOB_INSTALL } UpdaterJob;

static volatile UpdaterState sState = UPDATER_IDLE;
static volatile int sProgress = 0;
static volatile bool sBusy = false;
static volatile UpdaterPrompt sPrompt = UPDATER_PROMPT_NONE;
static bool sAuto = true;
static bool sBeta = MZM_PORT_IS_BETA; /* a beta build follows the betas until told otherwise */
static char sUrlOverride[UPDATER_URL_MAX] = "";
static char sRemoteTag[32] = "";
static char sNotes[UPDATER_NOTES_MAX] = ""; /* under sTextLock */
static char sMessage[96] = "";
static UpdaterRelease sRelease;
static SDL_mutex* sTextLock;
static bool sNetUp = false;

static void Lock(void) {
    if (!sTextLock) sTextLock = SDL_CreateMutex();
    if (sTextLock) SDL_LockMutex(sTextLock);
}

static void Unlock(void) {
    if (sTextLock) SDL_UnlockMutex(sTextLock);
}

static void SetMessage(const char* msg) {
    Lock();
    snprintf(sMessage, sizeof(sMessage), "%s", msg ? msg : "");
    Unlock();
}

static void Fail(const char* msg) {
    fprintf(stderr, "[UPDATER] %s\n", msg ? msg : "");
    SetMessage(msg);
    sState = UPDATER_ERROR;
}

/* ---- Settings: auto check, betas and the endpoint, kept on the SD card ------------------- */

static void SaveSettings(void) {
    FILE* f = fopen(UPDATER_SETTINGS_PATH, "w");
    if (!f) return;
    fprintf(f, "auto=%d\nbeta=%d\n", sAuto ? 1 : 0, sBeta ? 1 : 0);
    if (sUrlOverride[0]) fprintf(f, "update_url=%s\n", sUrlOverride);
    fclose(f);
}

static void LoadSettings(void) {
    char line[UPDATER_URL_MAX + 16];
    FILE* f = fopen(UPDATER_SETTINGS_PATH, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "auto=", 5) == 0) sAuto = atoi(line + 5) != 0;
        else if (strncmp(line, "beta=", 5) == 0) sBeta = atoi(line + 5) != 0;
        else if (strncmp(line, "update_url=", 11) == 0) snprintf(sUrlOverride, sizeof(sUrlOverride), "%s", line + 11);
    }
    fclose(f);
}

/* ---- HTTP (libcurl + mbedtls, as on the 3DS) --------------------------------------------- */

typedef struct {
    bool (*begin)(void* user, uint32_t total); /* the final 200 response; false aborts */
    bool (*data)(void* user, const uint8_t* buf, uint32_t size);
    void* user;
} HttpSink;

typedef struct {
    const HttpSink* sink;
    CURL* curl;
    bool started;
    bool aborted;
} CurlCtx;

static size_t CurlWrite(char* ptr, size_t size, size_t nmemb, void* userdata) {
    CurlCtx* c = (CurlCtx*)userdata;
    size_t n = size * nmemb;

    if (!c->started) {
        long status = 0;
        curl_off_t total = -1;

        curl_easy_getinfo(c->curl, CURLINFO_RESPONSE_CODE, &status);
        if (status != 200) return n; /* an error page's body */
        curl_easy_getinfo(c->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &total);
        c->started = true;
        if (c->sink->begin && !c->sink->begin(c->sink->user, total > 0 ? (uint32_t)total : 0)) {
            c->aborted = true;
            return 0;
        }
    }
    if (!c->sink->data(c->sink->user, (const uint8_t*)ptr, (uint32_t)n)) {
        c->aborted = true;
        return 0;
    }
    return n;
}

#ifdef __WIIU__
/* Shared with the web guide (web_guide_pc.c): the last user brings it down. Both call it from
 * their own threads, as connecting can take a while. */
static SDL_SpinLock sNetLock; /* needs no set-up, so either thread may come first */
static int sNetUsers;

void PortWiiuNet_Acquire(void) {
    SDL_AtomicLock(&sNetLock);
    if (sNetUsers++ == 0) {
        /* The console's own network connection (the system settings'): without it the
         * sockets have nowhere to go. */
        ACInitialize();
        ACConnect();
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    SDL_AtomicUnlock(&sNetLock);
}

void PortWiiuNet_Release(void) {
    SDL_AtomicLock(&sNetLock);
    if (sNetUsers > 0 && --sNetUsers == 0) {
        curl_global_cleanup();
        ACFinalize();
    }
    SDL_AtomicUnlock(&sNetLock);
}

static bool NetUp(void) {
    if (!sNetUp) PortWiiuNet_Acquire();
    sNetUp = true;
    return true;
}

static void NetDown(void) {
    if (sNetUp) PortWiiuNet_Release();
    sNetUp = false;
}
#elif defined(PORT_PC_NET)
static bool NetUp(void) {
    if (!sNetUp) sNetUp = PortPcNet_Acquire();
    return sNetUp;
}

static void NetDown(void) {
    if (sNetUp) {
        PortPcNet_Release();
        sNetUp = false;
    }
}
#else
#define VITA_NET_MEM (1024 * 1024)
static uint8_t* sNetMem;
/* The network is shared with RetroAchievements (port_retroachievements_3ds.c), which keeps it for
 * the whole run: the last user brings it down. */
static SDL_SpinLock sNetLock; /* needs no set-up, so either thread may come first */
static int sNetUsers;

bool PortVitaNet_Acquire(void) {
    bool ok = true;
    SDL_AtomicLock(&sNetLock);
    if (sNetUsers == 0) {
        /* SceNet needs its module and a memory pool before any socket (libcurl's) opens;
         * SceNetCtl is the system's Wi-Fi connection. */
        SceNetInitParam param;
        int rc;

        sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
        if (!sNetMem) sNetMem = (uint8_t*)malloc(VITA_NET_MEM);
        ok = sNetMem != NULL;
        if (ok) {
            param.memory = sNetMem;
            param.size = VITA_NET_MEM;
            param.flags = 0;
            rc = sceNetInit(&param);
            ok = rc >= 0 || rc == (int)SCE_NET_ERROR_EBUSY;
        }
        if (ok) {
            sceNetCtlInit();
            curl_global_init(CURL_GLOBAL_DEFAULT);
        }
    }
    if (ok) ++sNetUsers;
    SDL_AtomicUnlock(&sNetLock);
    return ok;
}

void PortVitaNet_Release(void) {
    SDL_AtomicLock(&sNetLock);
    if (sNetUsers > 0 && --sNetUsers == 0) {
        curl_global_cleanup();
        sceNetCtlTerm();
        sceNetTerm();
        sceSysmoduleUnloadModule(SCE_SYSMODULE_NET);
    }
    SDL_AtomicUnlock(&sNetLock);
}

static bool NetUp(void) {
    if (!sNetUp) sNetUp = PortVitaNet_Acquire();
    return sNetUp;
}

static void NetDown(void) {
    if (sNetUp) {
        PortVitaNet_Release();
        sNetUp = false;
    }
}
#endif

static int HttpGet(const char* url, const HttpSink* sink) {
    CurlCtx ctx;
    CURL* curl;
    CURLcode cc;
    long status = 0;
    char buf[UPDATER_MSG_MAX];

    if (!NetUp()) {
        Fail("NO NETWORK");
        return -1;
    }
    curl = curl_easy_init();
    if (!curl) {
        Fail("CURL INIT");
        return -1;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.sink = sink;
    ctx.curl = curl;

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, UPDATER_AGENT MZM_PORT_VERSION);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
#ifndef PORT_PC_NET
    /* No CA bundle on the console, as on the 3DS: the download is a release asset the
     * player chose to install from this repository's page. The PC checks with the system's. */
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
#endif
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, (long)UPDATER_CHUNK);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);

    cc = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);

    if (ctx.aborted) return -2; /* the sink already said why */
    if (cc != CURLE_OK) {
        snprintf(buf, sizeof(buf), "CURL %d %s", (int)cc, curl_easy_strerror(cc));
        Fail(buf);
        return -3;
    }
    if (status != 200) {
        snprintf(buf, sizeof(buf), "HTTP %ld", status);
        Fail(buf);
        return -4;
    }
    return 0;
}

/* ---- Sinks ------------------------------------------------------------------------------- */

typedef struct {
    char* buf;
    uint32_t len;
} JsonSink;

static bool JsonData(void* user, const uint8_t* data, uint32_t size) {
    JsonSink* s = (JsonSink*)user;
    uint32_t room = UPDATER_JSON_MAX - 1 - s->len;
    if (size > room) size = room; /* the releases we want are at the top */
    memcpy(s->buf + s->len, data, size);
    s->len += size;
    s->buf[s->len] = '\0';
    return true;
}

typedef struct {
    FILE* file;
    uint32_t total;
    uint32_t written;
} FileSink;

static bool FileBegin(void* user, uint32_t total) {
    FileSink* s = (FileSink*)user;
    if (total == 0) {
        Fail("NO CONTENT-LENGTH");
        return false;
    }
    s->total = total;
    s->file = fopen(UPDATER_PART_PATH, "wb");
    if (!s->file) {
        Fail("CANNOT WRITE SD");
        return false;
    }
    setvbuf(s->file, NULL, _IOFBF, UPDATER_FILE_BUF);
    return true;
}

static bool FileData(void* user, const uint8_t* data, uint32_t size) {
    FileSink* s = (FileSink*)user;
    if (fwrite(data, 1, size, s->file) != size) {
        Fail("SD FULL?");
        return false;
    }
    s->written += size;
    sProgress = (int)(((uint64_t)s->written * 95) / s->total);
    return true;
}

/* ---- Worker ------------------------------------------------------------------------------ */

static bool DoCheck(void) {
    JsonSink js;
    HttpSink sink = { NULL, JsonData, &js };
    UpdaterRelease rel;
    char* notes;

    js.buf = (char*)malloc(UPDATER_JSON_MAX);
    js.len = 0;
    if (!js.buf) {
        Fail("OUT OF MEMORY");
        return false;
    }
    js.buf[0] = '\0';

    sState = UPDATER_CHECKING;
    SetMessage("");
    if (HttpGet(sUrlOverride[0] ? sUrlOverride : UPDATER_DEFAULT_URL, &sink) != 0) {
        free(js.buf);
        return false;
    }
    if (!Updater_PickRelease(js.buf, sBeta, &rel)) {
        free(js.buf);
        Fail("NO RELEASE FOUND");
        return false;
    }
    notes = (char*)malloc(UPDATER_NOTES_MAX);
    if (notes && Updater_CollectNotes(js.buf, sBeta, MZM_PORT_VERSION, MZM_PORT_IS_BETA, notes, UPDATER_NOTES_MAX) == 0)
        Updater_CollectNotes(js.buf, sBeta, "v0.0.0", false, notes, UPDATER_NOTES_MAX);
    free(js.buf);

    Lock();
    snprintf(sRemoteTag, sizeof(sRemoteTag), "%s%s", rel.tag, rel.prerelease ? " BETA" : "");
    snprintf(sNotes, sizeof(sNotes), "%s", notes ? notes : "");
    Unlock();
    free(notes);

    fprintf(stderr, "[UPDATER] latest %s%s\n", rel.tag, rel.prerelease ? " (beta)" : "");
    if (!Updater_IsNewerBuild(MZM_PORT_VERSION, MZM_PORT_IS_BETA, rel.tag, rel.prerelease)) {
        sState = UPDATER_UP_TO_DATE;
        return false;
    }
    sRelease = rel;
    sState = UPDATER_AVAILABLE;
    return true;
}

#ifdef __vita__
/* ---- VPK staging (PS Vita) ---------------------------------------------------------------
 * A VPK is a plain zip. Each file is inflated (zlib, raw deflate) into UPDATER_PKG_DIR; the
 * helper installs that folder once the game is closed (see the top of this file). */

#define VPK_MAX_FILES 64
#define VPK_NAME_MAX 160

static bool sViaHelper; /* an update is staged for the helper: Port_Updater_Restart opens it */

/* pkg.c's log (PkgLog.h): this app's log, through stderr. */
void log_line(const char* fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fprintf(stderr, "[UPDATER] pkg: %s\n", line);
}

typedef struct {
    char name[VPK_NAME_MAX];
    uint32_t offset; /* of the local header */
    uint32_t packedSize;
    uint32_t size;
    uint16_t method; /* 0 stored, 8 deflate */
} VpkEntry;

static uint32_t Le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t Le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* Reads the zip's central directory. Returns the entry count, or -1. */
static int VpkList(FILE* f, VpkEntry* out, int cap) {
    uint8_t tail[22 + 256];
    long size, at;
    int tailLen, i, n = 0;
    uint32_t cdOffset, cdCount;

    if (fseek(f, 0, SEEK_END) != 0) return -1;
    size = ftell(f);
    tailLen = size < (long)sizeof(tail) ? (int)size : (int)sizeof(tail);
    if (tailLen < 22 || fseek(f, size - tailLen, SEEK_SET) != 0 || fread(tail, 1, (size_t)tailLen, f) != (size_t)tailLen)
        return -1;
    for (i = tailLen - 22; i >= 0 && Le32(tail + i) != 0x06054b50u; --i) {}
    if (i < 0) return -1;
    cdCount = Le16(tail + i + 10);
    cdOffset = Le32(tail + i + 16);
    at = (long)cdOffset;
    for (uint32_t k = 0; k < cdCount; ++k) {
        uint8_t h[46];
        uint16_t nameLen, extraLen, commentLen;
        if (fseek(f, at, SEEK_SET) != 0 || fread(h, 1, sizeof(h), f) != sizeof(h) || Le32(h) != 0x02014b50u) return -1;
        nameLen = Le16(h + 28);
        extraLen = Le16(h + 30);
        commentLen = Le16(h + 32);
        if (n >= cap || nameLen >= VPK_NAME_MAX) return -1;
        if (fread(out[n].name, 1, nameLen, f) != nameLen) return -1;
        out[n].name[nameLen] = '\0';
        out[n].method = Le16(h + 10);
        out[n].packedSize = Le32(h + 20);
        out[n].size = Le32(h + 24);
        out[n].offset = Le32(h + 42);
        /* No path that climbs out of the folder. */
        if (out[n].name[0] == '/' || strstr(out[n].name, "..") || strchr(out[n].name, ':') || strchr(out[n].name, '\\') ||
            (out[n].method != 0 && out[n].method != 8))
            return -1;
        ++n;
        at += 46 + nameLen + extraLen + commentLen;
    }
    return n;
}

/* Makes every folder on the way to `path` (a file's path under UPDATER_PKG_DIR). */
static void MakeParents(const char* path) {
    char dir[VPK_NAME_MAX + 64];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char* p = dir + strlen(UPDATER_PKG_DIR) + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        sceIoMkdir(dir, 0777);
        *p = '/';
    }
}

/* Inflates one entry into `dest`. */
static bool VpkExtract(FILE* f, const VpkEntry* e, const char* dest, uint8_t* inBuf, uint8_t* outBuf) {
    uint8_t h[30];
    z_stream zs;
    FILE* o;
    uint32_t left = e->packedSize, written = 0;
    bool ok = true;

    if (fseek(f, (long)e->offset, SEEK_SET) != 0 || fread(h, 1, sizeof(h), f) != sizeof(h) || Le32(h) != 0x04034b50u)
        return false;
    if (fseek(f, (long)(Le16(h + 26) + Le16(h + 28)), SEEK_CUR) != 0) return false;
    MakeParents(dest);
    o = fopen(dest, "wb");
    if (!o) return false;
    memset(&zs, 0, sizeof(zs));
    if (e->method == 8 && inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        fclose(o);
        return false;
    }
    while (ok && left > 0) {
        size_t chunk = left < UPDATER_CHUNK ? left : UPDATER_CHUNK;
        if (fread(inBuf, 1, chunk, f) != chunk) { ok = false; break; }
        left -= (uint32_t)chunk;
        if (e->method == 0) {
            ok = fwrite(inBuf, 1, chunk, o) == chunk;
            written += (uint32_t)chunk;
            continue;
        }
        zs.next_in = inBuf;
        zs.avail_in = (uInt)chunk;
        do {
            int zr;
            size_t got;
            zs.next_out = outBuf;
            zs.avail_out = UPDATER_CHUNK;
            zr = inflate(&zs, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END) { ok = false; break; }
            got = UPDATER_CHUNK - zs.avail_out;
            if (fwrite(outBuf, 1, got, o) != got) { ok = false; break; }
            written += (uint32_t)got;
        } while (zs.avail_out == 0);
    }
    if (e->method == 8) inflateEnd(&zs);
    if (fclose(o) != 0) ok = false;
    return ok && written == e->size;
}

static bool Exists(const char* path) {
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

/* The helper's install: its eboot.bin and param.sfo from `dir` (app0:helper, or the new
 * package's), the game's icon, a package header made from the game's own. A few seconds. */
static int InstallHelperFrom(const char* dir) {
    char from[96];
    int ret;

    pkg_remove_tree(HELPER_STAGE);
    sceIoMkdir(HELPER_STAGE, 0777);
    sceIoMkdir(HELPER_STAGE "/sce_sys", 0777);
    snprintf(from, sizeof(from), "%s/eboot.bin", dir);
    ret = pkg_copy_file(from, HELPER_STAGE "/eboot.bin");
    if (ret >= 0) {
        snprintf(from, sizeof(from), "%s/param.sfo", dir);
        ret = pkg_copy_file(from, HELPER_STAGE "/sce_sys/param.sfo");
    }
    pkg_copy_file("app0:sce_sys/icon0.png", HELPER_STAGE "/sce_sys/icon0.png");
    if (ret >= 0) ret = pkg_make_head_bin(HELPER_STAGE, UPDATER_APP_DIR "/sce_sys/package/head.bin");
    if (ret >= 0) ret = pkg_promote(HELPER_STAGE);
    if (ret < 0) pkg_remove_tree(HELPER_STAGE);
    return ret;
}

/* Unpacks the VPK into UPDATER_PKG_DIR and hands it to the helper. */
static bool StageVpk(const char* vpkPath) {
    static VpkEntry entries[VPK_MAX_FILES];
    char dest[VPK_NAME_MAX + 64], title[16];
    uint8_t *inBuf, *outBuf;
    FILE* f;
    int n, i, ret;
    bool ok = true;

    f = fopen(vpkPath, "rb");
    if (!f) {
        Fail("CANNOT READ VPK");
        return false;
    }
    pkg_remove_tree(UPDATER_PKG_DIR);
    sceIoMkdir(UPDATER_PKG_DIR, 0777);
    n = VpkList(f, entries, VPK_MAX_FILES);
    inBuf = (uint8_t*)malloc(UPDATER_CHUNK);
    outBuf = (uint8_t*)malloc(UPDATER_CHUNK);
    if (n <= 0 || !inBuf || !outBuf) ok = false;
    for (i = 0; ok && i < n; ++i) {
        size_t len = strlen(entries[i].name);
        if (len == 0 || entries[i].name[len - 1] == '/') continue; /* a folder */
        snprintf(dest, sizeof(dest), "%s/%s", UPDATER_PKG_DIR, entries[i].name);
        ok = VpkExtract(f, &entries[i], dest, inBuf, outBuf);
        sProgress = 95 + (3 * (i + 1)) / n;
    }
    fclose(f);
    free(inBuf);
    free(outBuf);
    /* It is this game: an eboot.bin and a param.sfo with our title. */
    if (ok && (!Exists(UPDATER_PKG_DIR "/eboot.bin") || pkg_title_id(UPDATER_PKG_DIR, title, sizeof(title)) < 0 ||
               strcmp(title, VITA_TITLE_ID) != 0))
        ok = false;
    if (!ok) {
        pkg_remove_tree(UPDATER_PKG_DIR);
        Fail(n <= 0 ? "BAD VPK" : "CANNOT UNPACK VPK");
        return false;
    }

    /* The helper (the new package's own if it has one, else ours) installs it once the game
     * is closed. */
    {
        const char* src = Exists(UPDATER_PKG_DIR "/helper/eboot.bin") ? UPDATER_PKG_DIR "/helper" : "app0:helper";
        FILE* mark = fopen(UPDATER_MARK, "w");
        if (mark) {
            fputs("pkg\n", mark);
            fclose(mark);
        }
        ret = mark ? InstallHelperFrom(src) : -1;
        fprintf(stderr, "[UPDATER] helper from %s: 0x%08X\n", src, (unsigned)ret);
    }
    if (ret < 0) {
        sceIoRemove(UPDATER_MARK);
        pkg_remove_tree(UPDATER_PKG_DIR);
        /* The system installer refused (no unsafe homebrew access?): VitaShell can still do it. */
        Fail("INSTALL IT WITH VITASHELL: UX0:DATA/MZM/UPDATE");
        return false;
    }
    sViaHelper = true;
    return true;
}

/* The helper is only needed for the install: removed at the next start. It opened us and may
 * still be closing: close it first (as VSA does), or removing an open app sends the system to
 * the home screen. */
static int RemoveHelper(void* arg) {
    int closed, ret;
    (void)arg;
    sceKernelDelayThread(2 * 1000 * 1000);
    closed = sceAppMgrDestroyOtherApp();
    sceKernelDelayThread(500 * 1000);
    ret = pkg_uninstall(HELPER_ID);
    pkg_remove_tree(HELPER_STAGE);
    fprintf(stderr, "[UPDATER] helper removed: 0x%08X (closed 0x%08X)\n", (unsigned)ret, (unsigned)closed);
    return 0;
}

/* At boot: what an update left behind, and the helper if it is still installed. */
static void VitaUpdaterBoot(void) {
    sceIoMkdir(PORT_APP_DIR, 0777);
    sceIoMkdir(PORT_UPDATE_DIR, 0777);
    remove(UPDATER_PART_PATH);
    sceIoRemove(UPDATER_MARK);
    pkg_remove_tree(UPDATER_PKG_DIR);
    if (Exists("ux0:app/" HELPER_ID)) {
        SDL_Thread* t = SDL_CreateThread(RemoveHelper, "helper-remove", NULL);
        if (t) SDL_DetachThread(t);
    } else if (Exists(HELPER_STAGE)) {
        pkg_remove_tree(HELPER_STAGE);
    }
}
#endif

#ifdef PORT_PC_NET
/* Started by the Steam Deck package's launcher, which applies the update (the top of this file). */
static bool Packaged(void) { return getenv("MZM_PACKAGE") != NULL; }
#endif

static void DoInstall(void) {
    FileSink fs;
    HttpSink sink = { FileBegin, FileData, &fs };
    int rc;
#ifdef PORT_PC_NET
    if (!Packaged()) {
        Fail("START IT WITH MZM-DECK.SH TO UPDATE");
        return;
    }
#endif

    memset(&fs, 0, sizeof(fs));
    sProgress = 0;
    sState = UPDATER_DOWNLOADING;
    SetMessage("");

    rc = HttpGet(sRelease.cia_url, &sink);
    if (fs.file) fclose(fs.file);
    if (rc != 0 || fs.written != fs.total) {
        remove(UPDATER_PART_PATH);
        if (sState != UPDATER_ERROR) Fail("DOWNLOAD CUT");
        return;
    }
#ifdef PORT_PC_NET
    /* Whole: the launcher takes it from here (RESTART, or the next start). */
    remove(UPDATER_TAR_PATH);
    if (rename(UPDATER_PART_PATH, UPDATER_TAR_PATH) != 0) {
        Fail("CANNOT WRITE THE UPDATE");
        return;
    }
#elif defined(__vita__)
    remove(UPDATER_VPK_PATH);
    if (rename(UPDATER_PART_PATH, UPDATER_VPK_PATH) != 0) {
        Fail("CANNOT WRITE SD");
        return;
    }
    if (!StageVpk(UPDATER_VPK_PATH)) return; /* StageVpk said why; the VPK stays for VitaShell */
    remove(UPDATER_VPK_PATH);
#else
    /* The whole file is there: it takes the old one's place (kept as .old until then, so a
     * failed rename leaves something that runs). */
    remove(UPDATER_OLD_PATH);
    rename(UPDATER_WUHB_PATH, UPDATER_OLD_PATH);
    if (rename(UPDATER_PART_PATH, UPDATER_WUHB_PATH) != 0) {
        rename(UPDATER_OLD_PATH, UPDATER_WUHB_PATH);
        Fail("CANNOT REPLACE WUHB");
        return;
    }
    remove(UPDATER_OLD_PATH);
#endif
    sProgress = 100;
    sState = UPDATER_INSTALLED;
    sPrompt = UPDATER_PROMPT_ASK_RESTART;
}

static int WorkerMain(void* arg) {
    UpdaterJob job = (UpdaterJob)(uintptr_t)arg;

    if (job == JOB_INSTALL) {
        DoInstall();
    } else if (DoCheck() && job == JOB_AUTO_CHECK) {
        sPrompt = UPDATER_PROMPT_ASK_INSTALL;
    }
    /* Only an install the player is watching reports its failure in the prompt. */
    if (sState == UPDATER_ERROR && sPrompt == UPDATER_PROMPT_PROGRESS) sPrompt = UPDATER_PROMPT_ERROR;
    NetDown();
    sBusy = false;
    return 0;
}

static void StartJob(UpdaterJob job) {
    SDL_Thread* t;
    if (sBusy) return;
    sBusy = true;
    t = SDL_CreateThread(WorkerMain, "updater", (void*)(uintptr_t)job);
    if (!t) {
        sBusy = false;
        Fail("THREAD");
        return;
    }
    SDL_DetachThread(t);
}

/* ---- Public API (port_updater_3ds.h) ----------------------------------------------------- */

void Port_Updater_Init(void) {
#ifdef __vita__
    VitaUpdaterBoot();
#endif
#ifdef PORT_PC_NET
    remove(UPDATER_PART_PATH); /* a download the last run did not finish */
#endif
    LoadSettings();
    fprintf(stderr, "[UPDATER] %s, auto %d, beta %d%s%s\n", MZM_PORT_VERSION, sAuto ? 1 : 0, sBeta ? 1 : 0,
            sUrlOverride[0] ? ", from " : "", sUrlOverride);
#if defined(PORT_PC_NET)
    /* Only the package can apply an update: started otherwise, UPDATES > CHECK still says what
     * there is. */
    if (sAuto && Packaged()) StartJob(JOB_AUTO_CHECK);
#elif !defined(PORT_WIIU_DEBUG)
    if (sAuto) StartJob(JOB_AUTO_CHECK);
#else
    /* A debug build (DEBUG_TOOLS=1) is a test build sent to one tester: offering them a
     * published release at launch would replace it. New test builds come from the owner;
     * UPDATES > CHECK still works by hand. */
#endif
}

void Port_Updater_CheckNow(void) { StartJob(JOB_CHECK); }

void Port_Updater_Install(void) {
    if (sState == UPDATER_AVAILABLE) StartJob(JOB_INSTALL);
}

#ifdef __WIIU__
/* Back to the Wii U menu: Aroma starts the new WUHB from there. */
void Port_Updater_Restart(void) { SYSLaunchMenu(); }
#elif defined(PORT_PC_NET)
/* The launcher applies the update and starts the game again (the top of this file). The save
 * and the settings are written first. */
void Port_Updater_Restart(void) {
    extern void Port_FlushSramWait(void);
    extern void Port_Config_Save(void);
    Port_FlushSramWait();
    Port_Config_Save();
    fprintf(stderr, "[UPDATER] restarting into the new version\n");
    exit(UPDATER_RESTART_CODE);
}
#else
/* The Vita: an update is staged for the helper, which installs it once this app is closed and
 * opens the game again. */
void Port_Updater_Restart(void) {
    if (sViaHelper) {
        const int ret = sceAppMgrLaunchAppByUri(0xFFFFF, "psgm:play?titleid=" HELPER_ID);
        fprintf(stderr, "[UPDATER] the helper installs the new version: 0x%08X\n", (unsigned)ret);
        if (ret >= 0) sceKernelExitProcess(0);
    }
    sceAppMgrLoadExec("app0:eboot.bin", NULL, NULL);
}
#endif

UpdaterState Port_Updater_GetState(void) { return sState; }
UpdaterPrompt Port_Updater_GetPrompt(void) { return sPrompt; }
bool Port_Updater_KeptCia(void) { return false; }

void Port_Updater_AnswerPrompt(bool yes) {
    switch (sPrompt) {
        case UPDATER_PROMPT_ASK_INSTALL:
            if (yes) {
                sPrompt = UPDATER_PROMPT_PROGRESS;
                Port_Updater_Install();
            } else {
                sPrompt = UPDATER_PROMPT_NONE;
            }
            break;
        case UPDATER_PROMPT_ASK_RESTART:
            if (yes) Port_Updater_Restart();
            else sPrompt = UPDATER_PROMPT_NONE;
            break;
        case UPDATER_PROMPT_ERROR:
            sPrompt = UPDATER_PROMPT_NONE;
            break;
        default:
            break;
    }
}

int Port_Updater_GetProgress(void) { return sProgress; }
const char* Port_Updater_GetRemoteTag(void) { return sRemoteTag; }
const char* Port_Updater_GetMessage(void) { return sMessage; }

size_t Port_Updater_CopyNotes(char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    Lock();
    snprintf(out, cap, "%s", sNotes);
    Unlock();
    return strlen(out);
}

bool Port_Updater_GetAuto(void) { return sAuto; }
void Port_Updater_SetAuto(bool enabled) {
    sAuto = enabled;
    SaveSettings();
}
bool Port_Updater_GetBeta(void) { return sBeta; }
void Port_Updater_SetBeta(bool enabled) {
    sBeta = enabled;
    SaveSettings();
}
const char* Port_Updater_GetUrlOverride(void) { return sUrlOverride; }
void Port_Updater_SetUrlOverride(const char* url) {
    snprintf(sUrlOverride, sizeof(sUrlOverride), "%s", url ? url : "");
    SaveSettings();
}

#endif /* __WIIU__ || __vita__ || PORT_PC_NET */
