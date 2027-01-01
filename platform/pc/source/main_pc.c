/* PC reference build (Linux and Windows): command line, ROM loading, crash
 * reports and the GBA address-range reservation. See ../README.md. */
#include "platform_pc.h"
#include "platform_pc_options.h"
#include "port_trace_pc.h"
#include "screens_pc.h"
#include "audio_pc.h"
#include "port_rom.h"
#include "port_gba_mem.h"
#include "port_lang.h"
#ifdef PORT_PC_GL
#define SDL_MAIN_HANDLED
#include <SDL.h>
#endif

#ifdef MZM_PORT_VERSION
#define MZM_PORT_VERSION_STRING MZM_PORT_VERSION
#else
#define MZM_PORT_VERSION_STRING "(no version)"
#endif
#ifdef MZM_PORT_BETA
#define MZM_PORT_BETA_SUFFIX " BETA"
#else
#define MZM_PORT_BETA_SUFFIX ""
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <io.h>
#define chdir _chdir
#define getcwd _getcwd
#elif defined(__WIIU__)
#include <sys/stat.h>
#include <unistd.h>
#include "wiiu_support.h"
#elif defined(__vita__)
#include <sys/stat.h>
#include <unistd.h>
#include "vita_support.h"
#else
#include <execinfo.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

extern void agbmain(void);

PcOptions gPcOptions;

/* ---- GBA address ranges ------------------------------------------------------
 * port_resolve_addr() treats a value in 0x02000000-0x0A000000 or the SRAM
 * window as a GBA address to translate. A host allocation landing there would
 * be translated as if it were one (the program image is linked at 0x20000000
 * for the same reason, see the Makefile). Reserve both windows before anything
 * else is allocated, so the OS never hands them out. On Linux the default
 * layout keeps them free anyway. On 32-bit Windows the heap grows into them
 * (the ROM buffer landed on 0x0384A020-0x0404A020, over the I/O registers),
 * and the system already maps a view at 0x02000000 before main() runs, so
 * the free parts are reserved one by one. CheckHostBuffers() then verifies
 * the buffers the game does reach stayed out. */
static const struct { uintptr_t base, size; } kGbaRanges[] = {
    { 0x02000000u, 0x08000000u }, /* EWRAM .. ROM mirrors */
    { 0x0E000000u, 0x00010000u }, /* SRAM */
};

static void ReserveGbaRanges(void) {
#if defined(__WIIU__) || defined(__vita__)
    /* Nothing to reserve: wut's layout keeps every data address at
     * 0x10000000 and above (the code, at 0x02000000, is never resolved).
     * CheckHostBuffers still checks the buffers. On the Vita an app's memory
     * starts at 0x81000000. */
#else
    size_t i;
    for (i = 0; i < sizeof(kGbaRanges) / sizeof(kGbaRanges[0]); ++i) {
        const uintptr_t end = kGbaRanges[i].base + kGbaRanges[i].size;
#ifdef _WIN32
        uintptr_t addr = kGbaRanges[i].base;
        while (addr < end) {
            MEMORY_BASIC_INFORMATION mbi;
            uintptr_t regionEnd;
            if (!VirtualQuery((void*)addr, &mbi, sizeof(mbi))) break;
            regionEnd = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            if (regionEnd > end) regionEnd = end;
            if (mbi.State == MEM_FREE)
                VirtualAlloc((void*)addr, regionEnd - addr, MEM_RESERVE, PAGE_NOACCESS);
            addr = regionEnd;
        }
#else
        void* p = mmap((void*)kGbaRanges[i].base, kGbaRanges[i].size, PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p != (void*)kGbaRanges[i].base)
            fprintf(stderr, "[PC] Warning: could not reserve 0x%08lx-0x%08lx\n",
                    (unsigned long)kGbaRanges[i].base, (unsigned long)end);
#endif
    }
#endif /* __WIIU__ || __vita__ */
}

/* The ROM buffer (port_rom.c). On Windows the C heap is the process heap,
 * which the loader may have put at 0x02000000; allocating from the top of the
 * address space keeps the ROM out of the GBA ranges. */
void* Platform_PC_AllocRom(size_t size) {
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
#else
    return malloc(size);
#endif
}

void Platform_PC_FreeRom(void* mem) {
#ifdef _WIN32
    VirtualFree(mem, 0, MEM_RELEASE);
#else
    free(mem);
#endif
}

static bool OverlapsGbaRange(const void* p, size_t size) {
    const uintptr_t lo = (uintptr_t)p, hi = lo + size;
    size_t i;
    for (i = 0; i < sizeof(kGbaRanges) / sizeof(kGbaRanges[0]); ++i)
        if (lo < kGbaRanges[i].base + kGbaRanges[i].size && hi > kGbaRanges[i].base) return true;
    return false;
}

/* The buffers that stand in for GBA memory and the ROM must not sit at
 * addresses the resolver reads as GBA addresses: refuse to run if one does. */
static bool CheckHostBuffers(void) {
    int stackProbe;
    const struct { const char* name; const void* p; size_t size; } kBuffers[] = {
        { "stack", &stackProbe, sizeof(stackProbe) },
        { "ROM", gRomData, gRomSize },        { "EWRAM", gEwram, sizeof(gEwram) },
        { "IWRAM", gIwram, sizeof(gIwram) },  { "I/O", gIoMem, sizeof(gIoMem) },
        { "VRAM", gVram, sizeof(gVram) },     { "SRAM", gSramMem, sizeof(gSramMem) },
    };
    size_t i;
    bool ok = true;
    for (i = 0; i < sizeof(kBuffers) / sizeof(kBuffers[0]); ++i) {
        if (OverlapsGbaRange(kBuffers[i].p, kBuffers[i].size)) {
            fprintf(stderr, "FATAL: the %s buffer is at %p, inside a GBA address range\n", kBuffers[i].name,
                    kBuffers[i].p);
            ok = false;
        }
    }
    return ok;
}

/* ---- Crash reports -------------------------------------------------------------
 * Resolve the printed addresses with: addr2line -f -e <executable> <addresses> */
#ifdef _WIN32
static LONG WINAPI HandleCrash(EXCEPTION_POINTERS* info) {
    const CONTEXT* c = info->ContextRecord;
    const DWORD* frame = (const DWORD*)c->Ebp;
    int depth;
    fprintf(stderr, "\n[PC] Fatal exception 0x%08lx at frame %u, eip 0x%08lx. Return addresses:\n",
            (unsigned long)info->ExceptionRecord->ExceptionCode, (unsigned)Platform_PC_CurrentFrame(),
            (unsigned long)c->Eip);
    /* Walk saved frame pointers; stops at the first one that does not look valid. */
    for (depth = 0; depth < 32 && frame && !IsBadReadPtr(frame, 8); ++depth) {
        fprintf(stderr, "  0x%08lx\n", (unsigned long)frame[1]);
        if ((const DWORD*)frame[0] <= frame) break;
        frame = (const DWORD*)frame[0];
    }
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void InstallCrashHandler(void) {
    SetUnhandledExceptionFilter(HandleCrash);
}
#elif defined(__WIIU__) || defined(__vita__)
/* The system's own crash screen (and Cemu's log; the Vita's crash dump) say where it stopped. */
static void InstallCrashHandler(void) {}
#else
static void HandleCrash(int sig) {
    void* frames[64];
    int n = backtrace(frames, 64);
    fprintf(stderr, "\n[PC] Fatal signal %d at frame %u. Backtrace:\n", sig, (unsigned)Platform_PC_CurrentFrame());
    backtrace_symbols_fd(frames, n, 2);
    _exit(128 + sig);
}

static void InstallCrashHandler(void) {
    signal(SIGSEGV, HandleCrash);
    signal(SIGBUS, HandleCrash);
    signal(SIGFPE, HandleCrash);
    signal(SIGILL, HandleCrash);
    signal(SIGABRT, HandleCrash);
}
#endif

static void HandleInterrupt(int sig) {
    /* The game loop quits at the end of the frame (platform_pc.c), saving as on a closed window.
     * A second signal, or one while the game is not running frames (stuck), ends it at once. */
    if (gPlatformPcInterrupted) _exit(128 + sig);
    gPlatformPcInterrupted = 1;
}

/* ---- Paths ----------------------------------------------------------------------- */

static bool IsAbsolutePath(const char* p) {
#ifdef _WIN32
    return p[0] == '/' || p[0] == '\\' || (p[0] && p[1] == ':');
#else
    return p[0] == '/';
#endif
}

/* Output paths given relative to where the program was started, since a
 * replay run moves into its own save directory (see SaveDirForRun). */
static const char* Absolute(const char* path) {
    char cwd[1024];
    size_t len;
    char* out;
    if (IsAbsolutePath(path) || !getcwd(cwd, sizeof(cwd))) return path;
    len = strlen(cwd) + 1 + strlen(path) + 1;
    out = (char*)malloc(len);
    snprintf(out, len, "%s/%s", cwd, path);
    return out;
}

static bool MakeDir(const char* path) {
#ifdef _WIN32
    return _mkdir(path) == 0;
#else
    return mkdir(path, 0777) == 0;
#endif
}

/* A replay or trace run must not depend on whatever mzm.sav happens to be in
 * the current directory, nor leave one behind: it gets an empty directory of
 * its own, so the game starts from a blank save. --save-dir overrides it. */
static const char* SaveDirForRun(void) {
    static char dir[1024];
    const char* base;
    unsigned attempt;
#ifdef _WIN32
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(sizeof(tmp), tmp);
    base = n ? tmp : ".";
    for (attempt = 0; attempt < 1000; ++attempt) {
        snprintf(dir, sizeof(dir), "%smzm-pc-%lu-%u", base, (unsigned long)GetCurrentProcessId(), attempt);
        if (MakeDir(dir)) return dir;
    }
#else
    base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    for (attempt = 0; attempt < 1000; ++attempt) {
        snprintf(dir, sizeof(dir), "%s/mzm-pc-%ld-%u", base, (long)getpid(), attempt);
        if (MakeDir(dir)) return dir;
    }
#endif
    return NULL;
}

/* The save a run starts from (--load-save). */
static bool CopyFileTo(const char* from, const char* to) {
    char buffer[4096];
    size_t n;
    bool ok = true;
    FILE* in = fopen(from, "rb");
    FILE* out;
    if (!in) return false;
    out = fopen(to, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    while ((n = fread(buffer, 1, sizeof(buffer), in)) > 0)
        ok = ok && fwrite(buffer, 1, n, out) == n;
    ok = !ferror(in) && ok;
    fclose(in);
    return (fclose(out) == 0) && ok;
}

/* ---- Command line ------------------------------------------------------------------ */

static void Usage(const char* argv0) {
    printf("Usage: %s [options]\n"
           "  --rom PATH            ROM to load (default: mzm_eu/us/jp.gba, mzm.gba, baserom.gba)\n"
           "  --headless            no window\n"
           "  --scale N             window scale (default 3)\n"
           "  --frames N            run N frames, then exit (implies --headless)\n"
           "  --test [N]            --frames N (default 300); taps A to get through menus\n"
           "                        unless --replay is given\n"
           "  --replay FILE         feed the input from FILE (implies --headless unless\n"
           "                        --window; runs to its last line unless --frames is given)\n"
           "  --window              show the window even with --replay or --frames\n"
           "  --record FILE         write the input of this run as a replay\n"
           "  --trace FILE          write one state line per frame ('-' = stdout)\n"
           "  --shot N PATH         write frame N as a PPM image (repeatable)\n"
           "  --dump N DIR          write frame N's raw GBA memory into DIR (repeatable)\n"
           "  --layout NAME         stacked (default), side, two-windows or game-only;\n"
           "                        F2 cycles them while playing\n"
           "  --bottom              run the bottom-screen UI even without a window\n"
           "  --bottom-shot N PATH  write frame N's bottom screen as a PPM image (repeatable)\n"
           "  --text-language NAME  draw the text in a port language: game (default) or pt_br\n"
           "  --tap N X Y           touch the bottom screen at (X, Y) on frame N (repeatable)\n"
           "  --save-dir DIR        directory for mzm.sav (replay and trace runs default\n"
           "                        to a new empty one, so they start from a blank save)\n"
           "  --load-save FILE      start from a copy of FILE as mzm.sav (a replay's\n"
           "                        'save FILE' line does the same)\n"
           "  --mute                no sound (the sound engine still runs)\n"
           "  --wav PATH            also write the sound to a WAV file\n"
           "  --quiet               no progress lines\n"
#ifdef PORT_PC_GL
           "  --ppu                 draw every frame with the software PPU (F5 switches)\n"
           "  --gpu                 draw with the GPU (OpenGL 3.3) even with --trace or --shot,\n"
           "                        which otherwise use the PPU; the GPU is the default in a window\n"
           "  --original, --wide, --wide-ai  start in ORIGINAL, WIDE or WIDE + AI (the generated\n"
           "                        scene art); F3 cycles\n"
           "  --style N             display style: 0 PIXEL PERFECT, 3 to 6 one to four steps\n"
           "                        smaller, down to X1 (in play), 1 SCALED, 2 BLUR; F4 cycles\n"
           "  --fullscreen          full screen (F11 or Alt+Enter switches)\n"
           "  --window-size WxH     the main window's size in pixels (e.g. 1280x800)\n"
           "  --no-settings         neither read nor write mzm-pc.ini (the settings a played run\n"
           "                        keeps next to the binary; the options above win over it)\n"
           "  --shot-pairs N DIR [FIRST LAST]  every Nth GPU frame (FIRST..LAST), also the\n"
           "                        PPU's picture: DIR/fNNNNNN-gpu.ppm and -ppu.ppm\n"
#endif
           "See platform/pc/README.md.\n", argv0);
}

static bool ParseUInt(const char* s, uint32_t* out) {
    char* end;
    unsigned long v = strtoul(s, &end, 10);
    if (*s == '\0' || *end != '\0') return false;
    *out = (uint32_t)v;
    return true;
}

int main(int argc, char** argv) {
    const char* romPath = "mzm_eu.gba";
    const char* replayPath = NULL;
    const char* recordPath = NULL;
    const char* tracePath = NULL;
    const char* saveDir = NULL;
    const char* loadSave = NULL;
    bool headless = false;
    bool forceWindow = false;
    bool framesGiven = false;
    bool testMode = false;
#ifdef PORT_PC_GL
    int gpuChoice = -1; /* --gpu 1, --ppu 0, else by the run */
    bool noSettings = false;
    gPcOptions.wideChoice = gPcOptions.styleChoice = gPcOptions.gpuChoice = -1;
#endif
#ifdef PORT_WIIU_DEBUG
    bool debugStartSave = false;
#endif
    int i;

    ReserveGbaRanges();
    InstallCrashHandler();
    signal(SIGINT, HandleInterrupt);
    signal(SIGTERM, HandleInterrupt);
    gPcOptions.scale = 3;
#ifdef __WIIU__
    /* No command line: the ROM and mzm.sav are in the SD card's folder, the
     * game on the TV and the bottom-screen UI on the GamePad. */
    if (!WiiU_Init()) fprintf(stderr, "[Wii U] No SD card folder %s\n", WIIU_DATA_DIR);
    printf("[PC] mzm %s%s, built %s %s\n", MZM_PORT_VERSION_STRING, MZM_PORT_BETA_SUFFIX, __DATE__, __TIME__);
    WiiU_LogSystemInfo();
    gPcOptions.layout = SCREENS_TWO_WINDOWS;
    /* A replay in that folder plays instead of the pad, on screen (for
     * testing on Cemu or a console without touching the controls). */
    {
        FILE* f = fopen(WIIU_REPLAY_FILE, "rb");
        if (f) {
            fclose(f);
            replayPath = WIIU_REPLAY_FILE;
            forceWindow = true;
            /* Its saves go to a folder of their own, not over mzm.sav, and
             * it leaves a trace to compare with the PC builds'. */
            saveDir = WIIU_DATA_DIR "/replay-run";
            MakeDir(saveDir);
            tracePath = WIIU_DATA_DIR "/" WIIU_TRACE_FILE;
            fprintf(stdout, "[Wii U] Playing %s\n", WIIU_REPLAY_FILE);
        }
    }
#ifdef PORT_WIIU_DEBUG
    /* The debug build, played by hand: a session folder on the SD card with the
     * save it started from, the buttons pressed and a trace, so the same run can
     * be replayed on Cemu and compared frame by frame (compare_traces.py). The
     * debug snapshot combo (ZL+ZR) adds pictures and memory dumps to it. Nothing
     * goes over the network: the tester sends the folder. */
    if (!replayPath) {
        static char sessionDir[256], sessionInput[300], sessionTrace[300], sessionSave[300];
        unsigned n;
        MakeDir(WIIU_DATA_DIR "/debug");
        for (n = 1; n < 1000; ++n) {
            snprintf(sessionDir, sizeof(sessionDir), WIIU_DATA_DIR "/debug/session-%03u", n);
            if (MakeDir(sessionDir)) break;
        }
        if (n < 1000) {
            gPcOptions.debugSessionDir = sessionDir;
            snprintf(sessionInput, sizeof(sessionInput), "%s/input.txt", sessionDir);
            snprintf(sessionTrace, sizeof(sessionTrace), "%s/trace.txt", sessionDir);
            snprintf(sessionSave, sizeof(sessionSave), "%s/start.sav", sessionDir);
            recordPath = sessionInput;
            tracePath = sessionTrace;
            /* The game keeps its own mzm.sav, in the folder it is in. */
            saveDir = WIIU_DATA_DIR;
            debugStartSave = CopyFileTo("mzm.sav", sessionSave);
            printf("[Debug] Session %s (%s)\n", sessionDir,
                   debugStartSave ? "starts from mzm.sav, copied as start.sav" : "no mzm.sav: a new save");
        } else {
            printf("[Debug] Cannot create a session folder in %s/debug\n", WIIU_DATA_DIR);
        }
    }
#endif
#endif
#ifdef __vita__
    /* No command line: the ROM and mzm.sav are in VITA_DATA_DIR, the game alone
     * on the screen (the bottom-screen UI has no place there yet). */
    if (!Vita_Init()) fprintf(stderr, "[Vita] No data folder %s\n", VITA_DATA_DIR);
    printf("[PC] mzm %s%s, built %s %s\n", MZM_PORT_VERSION_STRING, MZM_PORT_BETA_SUFFIX, __DATE__, __TIME__);
    gPcOptions.layout = SCREENS_GAME_ONLY;
    {
        FILE* f = fopen(VITA_REPLAY_FILE, "rb");
        if (f) {
            fclose(f);
            replayPath = VITA_REPLAY_FILE;
            forceWindow = true;
            saveDir = VITA_DATA_DIR "/replay-run";
            MakeDir(saveDir);
            tracePath = VITA_DATA_DIR "/" VITA_TRACE_FILE;
            printf("[Vita] Playing %s\n", VITA_REPLAY_FILE);
        }
    }
#endif

    for (i = 1; i < argc; i++) {
        const char* a = argv[i];
        bool hasValue = i + 1 < argc;
        if (strcmp(a, "--test") == 0) {
            testMode = true;
            headless = true;
            gPcOptions.maxFrames = 300;
            framesGiven = true;
            if (hasValue && argv[i + 1][0] != '-') ParseUInt(argv[++i], &gPcOptions.maxFrames);
        } else if (strcmp(a, "--frames") == 0 && hasValue) {
            if (!ParseUInt(argv[++i], &gPcOptions.maxFrames)) { Usage(argv[0]); return 2; }
            framesGiven = true;
            headless = true;
        } else if (strcmp(a, "--headless") == 0) {
            headless = true;
        } else if (strcmp(a, "--window") == 0) {
            forceWindow = true;
        } else if (strcmp(a, "--scale") == 0 && hasValue) {
            uint32_t s;
            if (!ParseUInt(argv[++i], &s) || s < 1 || s > 10) { Usage(argv[0]); return 2; }
            gPcOptions.scale = (int)s;
        } else if (strcmp(a, "--rom") == 0 && hasValue) {
            romPath = argv[++i];
        } else if (strcmp(a, "--replay") == 0 && hasValue) {
            replayPath = argv[++i];
            headless = true;
        } else if (strcmp(a, "--record") == 0 && hasValue) {
            recordPath = argv[++i];
        } else if (strcmp(a, "--trace") == 0 && hasValue) {
            tracePath = argv[++i];
        } else if (strcmp(a, "--save-dir") == 0 && hasValue) {
            saveDir = argv[++i];
        } else if (strcmp(a, "--load-save") == 0 && hasValue) {
            loadSave = argv[++i];
        } else if (strcmp(a, "--shot") == 0 && i + 2 < argc) {
            if (gPcOptions.shotCount >= PC_MAX_SHOTS ||
                !ParseUInt(argv[i + 1], &gPcOptions.shots[gPcOptions.shotCount].frame)) {
                Usage(argv[0]);
                return 2;
            }
            gPcOptions.shots[gPcOptions.shotCount].path = Absolute(argv[i + 2]);
            gPcOptions.shotCount++;
            i += 2;
        } else if (strcmp(a, "--dump") == 0 && i + 2 < argc) {
            if (gPcOptions.dumpCount >= PC_MAX_SHOTS ||
                !ParseUInt(argv[i + 1], &gPcOptions.dumps[gPcOptions.dumpCount].frame)) {
                Usage(argv[0]);
                return 2;
            }
            gPcOptions.dumps[gPcOptions.dumpCount].dir = Absolute(argv[i + 2]);
            gPcOptions.dumpCount++;
            i += 2;
        } else if (strcmp(a, "--layout") == 0 && hasValue) {
            static const char* const kNames[] = { "stacked", "side", "two-windows", "game-only" };
            const char* name = argv[++i];
            int l;
            gPcOptions.layout = -1;
            for (l = 0; l < SCREENS_LAYOUT_COUNT; ++l)
                if (strcmp(name, kNames[l]) == 0) gPcOptions.layout = l;
            if (gPcOptions.layout < 0) { Usage(argv[0]); return 2; }
        } else if (strcmp(a, "--text-language") == 0 && hasValue) {
            const char* name = argv[++i];
            if (strcmp(name, "pt_br") == 0) Port_Lang_Set(PORT_TEXT_LANGUAGE_PT_BR);
            else if (strcmp(name, "game") == 0) Port_Lang_Set(PORT_TEXT_LANGUAGE_GAME);
            else { Usage(argv[0]); return 2; }
            gPcOptions.langChoice = true;
        } else if (strcmp(a, "--bottom") == 0) {
            gPcOptions.bottomAlways = true;
        } else if (strcmp(a, "--bottom-shot") == 0 && i + 2 < argc) {
            if (gPcOptions.bottomShotCount >= PC_MAX_SHOTS ||
                !ParseUInt(argv[i + 1], &gPcOptions.bottomShots[gPcOptions.bottomShotCount].frame)) {
                Usage(argv[0]);
                return 2;
            }
            gPcOptions.bottomShots[gPcOptions.bottomShotCount].path = Absolute(argv[i + 2]);
            gPcOptions.bottomShotCount++;
            i += 2;
        } else if (strcmp(a, "--tap") == 0 && i + 3 < argc) {
            uint32_t x, y;
            if (gPcOptions.tapCount >= PC_MAX_SHOTS ||
                !ParseUInt(argv[i + 1], &gPcOptions.taps[gPcOptions.tapCount].frame) ||
                !ParseUInt(argv[i + 2], &x) || !ParseUInt(argv[i + 3], &y) || x >= 320 || y >= 240) {
                Usage(argv[0]);
                return 2;
            }
            gPcOptions.taps[gPcOptions.tapCount].x = (int)x;
            gPcOptions.taps[gPcOptions.tapCount].y = (int)y;
            gPcOptions.tapCount++;
            i += 3;
        } else if (strcmp(a, "--mute") == 0) {
            gPcOptions.mute = true;
        } else if (strcmp(a, "--wav") == 0 && hasValue) {
            if (!Audio_PC_OpenWav(Absolute(argv[++i]))) {
                fprintf(stderr, "Cannot write '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(a, "--quiet") == 0) {
            gPcOptions.quiet = true;
#ifdef PORT_PC_GL
        } else if (strcmp(a, "--ppu") == 0) {
            gpuChoice = 0;
        } else if (strcmp(a, "--gpu") == 0) {
            gpuChoice = 1;
        } else if (strcmp(a, "--original") == 0) {
            gPcOptions.wideChoice = 0;
        } else if (strcmp(a, "--wide") == 0 || strcmp(a, "--wide-ai") == 0) {
            gPcOptions.wideChoice = strcmp(a, "--wide-ai") == 0 ? 2 : 1;
        } else if (strcmp(a, "--style") == 0 && hasValue) {
            uint32_t style;
            if (!ParseUInt(argv[++i], &style) || style > 6) { Usage(argv[0]); return 2; }
            gPcOptions.styleChoice = (int)style;
        } else if (strcmp(a, "--fullscreen") == 0) {
            gPcOptions.fullscreenChoice = true;
        } else if (strcmp(a, "--no-settings") == 0) {
            noSettings = true;
        } else if (strcmp(a, "--window-size") == 0 && hasValue) {
            int w = 0, h = 0;
            if (sscanf(argv[++i], "%dx%d", &w, &h) != 2 || w < 240 || h < 160) { Usage(argv[0]); return 2; }
            Screens_SetWindowSize(w, h);
        } else if (strcmp(a, "--shot-pairs") == 0 && i + 2 < argc) {
            if (!ParseUInt(argv[i + 1], &gPcOptions.shotPairEvery)) { Usage(argv[0]); return 2; }
            gPcOptions.shotPairDir = Absolute(argv[i + 2]);
            MakeDir(gPcOptions.shotPairDir);
            gPcOptions.shotPairFirst = 0;
            gPcOptions.shotPairLast = 0xFFFFFFFFu;
            i += 2;
            if (i + 2 < argc && argv[i + 1][0] != '-' && argv[i + 2][0] != '-') {
                if (!ParseUInt(argv[i + 1], &gPcOptions.shotPairFirst) || !ParseUInt(argv[i + 2], &gPcOptions.shotPairLast)) {
                    Usage(argv[0]);
                    return 2;
                }
                i += 2;
            }
#endif
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            Usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option '%s'\n", a);
            Usage(argv[0]);
            return 2;
        }
    }
    if (forceWindow) headless = false;
#ifdef PORT_PC_GL
    /* The PC is the deterministic reference: a run that writes a trace or pictures draws with the
     * PPU unless told otherwise (the GPU's frames are not in the trace's picture checksums). */
    if (gpuChoice >= 0) gPcOptions.gpu = gpuChoice == 1;
    else gPcOptions.gpu = !tracePath && gPcOptions.shotCount == 0 && gPcOptions.dumpCount == 0;
    if (gPcOptions.shotPairEvery > 0 && gpuChoice != 0) gPcOptions.gpu = true;
    gPcOptions.gpuChoice = gpuChoice;
    {
        extern void PortServicesPc_ApplyCommandLine(void);
        PortServicesPc_ApplyCommandLine();
    }
    /* mzm-pc.ini, next to the binary, for a run someone plays: not for one that replays, traces,
     * writes pictures or presses buttons by itself, whose result must not depend on the file
     * (frontend_sdl.c reads it when the window opens). */
    if (!noSettings && !replayPath && !tracePath && !testMode && gPcOptions.shotCount == 0 &&
        gPcOptions.dumpCount == 0 && gPcOptions.bottomShotCount == 0 && gPcOptions.tapCount == 0 &&
        gPcOptions.shotPairEvery == 0 && !gPcOptions.bottomAlways) {
        static char sSettingsPath[1024];
        char* base = SDL_GetBasePath();
        snprintf(sSettingsPath, sizeof(sSettingsPath), "%smzm-pc.ini", base ? base : "");
        SDL_free(base);
        gPcOptions.settingsPath = sSettingsPath;
    }
#endif

    if (replayPath) {
        if (!Trace_LoadReplay(replayPath)) return 2;
        if (!framesGiven) gPcOptions.maxFrames = Trace_ReplayLength();
        if (!loadSave) loadSave = Trace_ReplaySave();
    }
    /* Opened after the run moves into its save directory. */
    if (loadSave) loadSave = Absolute(loadSave);
    gPcOptions.pulseA = testMode && !replayPath;
    if (recordPath && !Trace_OpenRecord(recordPath)) return 2;
#ifdef PORT_WIIU_DEBUG
    if (gPcOptions.debugSessionDir) {
        Trace_RecordComment("mzm " MZM_PORT_VERSION_STRING MZM_PORT_BETA_SUFFIX ", Wii U debug session, "
                            "built " __DATE__ " " __TIME__);
        if (debugStartSave) Trace_RecordSave("start.sav");
    }
#endif
    if (tracePath && !Trace_OpenLog(tracePath)) return 2;
    /* With the trace on stdout, keep everything else off it. */
    if (tracePath && strcmp(tracePath, "-") == 0) gPcOptions.quiet = true;
    FILE* info = gPcOptions.quiet ? stderr : stdout;

    /* 1. Load the ROM */
    {
        /* Any region's ROM: the region comes from its header, not the name. */
        const char* candidatePaths[] = { romPath, "mzm_eu.gba", "mzm_us.gba", "mzm_jp.gba", "mzm.gba", "baserom.gba",
                                         "../mzm_eu.gba", "../../mzm_eu.gba", NULL };
        bool romLoaded = false;
        for (i = 0; candidatePaths[i] != NULL; i++) {
            FILE* f = fopen(candidatePaths[i], "rb");
            if (f) {
                fclose(f);
                fprintf(info, "[PC] Loading ROM from '%s'...\n", candidatePaths[i]);
                if (Port_LoadRom(candidatePaths[i])) {
                    romLoaded = true;
                    break;
                }
            }
        }
        if (!romLoaded) {
            fprintf(stderr, "FATAL: Could not load Metroid Zero Mission ROM (tried %s, mzm_eu/us/jp.gba, mzm.gba, baserom.gba).\n", romPath);
            return 1;
        }
        fprintf(info, "[PC] ROM loaded (region %d, %u bytes at %p; EWRAM at %p)\n", gRomRegion,
                (unsigned int)gRomSize, (void*)gRomData, (void*)gEwram);
        if (!CheckHostBuffers()) return 1;
    }

    /* 2. Where mzm.sav lives (the game opens it relative to the current directory) */
    if (!saveDir && (replayPath || tracePath)) {
        saveDir = SaveDirForRun();
        if (!saveDir) {
            fprintf(stderr, "FATAL: could not create a save directory for this run\n");
            return 1;
        }
    }
    if (saveDir) {
        if (chdir(saveDir) != 0) {
            fprintf(stderr, "FATAL: cannot enter save directory '%s'\n", saveDir);
            return 1;
        }
        fprintf(info, "[PC] Save directory: %s\n", saveDir);
    }
    if (loadSave) {
        if (!CopyFileTo(loadSave, "mzm.sav")) {
            fprintf(stderr, "FATAL: cannot copy '%s' to mzm.sav\n", loadSave);
            return 1;
        }
        fprintf(info, "[PC] Starting from the save '%s'\n", loadSave);
    }

    /* 3. Platform */
    if (!Platform_PC_Init(headless)) return 1;

    /* 4. The save (mzm.sav in the current directory; none on a blank run), as the 3DS does */
    {
        extern void Port_LoadSram(void);
        Port_LoadSram();
    }

#ifdef PORT_PC_GL
    /* A run someone plays: mzm-pc-data/ next to mzm.sav (save states, RetroAchievements' badges,
     * the updater's download), RetroAchievements and the updater, as on the Vita. Never in a
     * replay, a trace or a picture run (no settingsPath): those stay offline and alone. */
    if (gPcOptions.settingsPath) {
        extern int Port_Paths_Ensure(void);
        Port_Paths_Ensure();
#ifdef PORT_PC_NET
        extern void Port_Updater_Init(void);
        extern void Port_RA_Init(void);
        Port_Updater_Init();
        Port_RA_Init();
#endif
    }
#endif
#ifdef __WIIU__
    {
        extern int Port_Paths_Ensure(void);
        Port_Paths_Ensure(); /* states/ */
    }
#endif
#if defined(__WIIU__) || defined(__vita__)
    /* The self-updater's check at boot (port_updater_console.c), as the 3DS does once its
     * config is loaded. Not during a replay: a test run stays offline. */
    if (!replayPath) {
        extern void Port_Updater_Init(void);
        Port_Updater_Init();
#ifdef PORT_PC_RA
        /* RetroAchievements: logs in with the saved token when it is on (the config is loaded). */
        extern void Port_RA_Init(void);
        Port_RA_Init();
#endif
    }
#endif

    /* 5. Run; the platform layer exits once --frames is reached. */
    agbmain();

    Platform_PC_Cleanup();
    return 0;
}
