/* Wii U pieces of the PC build (OS_TARGET=wiiu): where the ROM and mzm.sav
 * live, and stdout/stderr on the system console, which Cemu shows in its log
 * (Debug -> Logging -> Coreinit Logging) and a console sends to its debug
 * output. See wiiu_support.h. */
#ifdef __WIIU__
#include "wiiu_support.h"

#include <coreinit/context.h>
#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/exception.h>
#include <coreinit/memorymap.h>
#include <coreinit/thread.h>
#include <coreinit/mcp.h>
#include <coreinit/spinlock.h>
#include <coreinit/systeminfo.h>
#include <coreinit/time.h>
#include <coreinit/title.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform_pc.h"

/* A copy of the output in the SD card's folder (WIIU_LOG_FILE), each line
 * with the seconds since start, so a console run can be read afterwards. */
static FILE* sLogFile;
static OSTime sStartTime;
static bool sAtLineStart = true;

static ssize_t ConsoleWrite(struct _reent* r, void* fd, const char* ptr, size_t len) {
    size_t i;
    (void)r;
    (void)fd;
    OSConsoleWrite(ptr, (uint32_t)len);
    if (sLogFile) {
        for (i = 0; i < len; ++i) {
            if (sAtLineStart) {
                OSTime ms = OSTicksToMilliseconds(OSGetTime() - sStartTime);
                fprintf(sLogFile, "[%5u.%03u] ", (unsigned)(ms / 1000), (unsigned)(ms % 1000));
            }
            fputc(ptr[i], sLogFile);
            sAtLineStart = ptr[i] == '\n';
        }
        fflush(sLogFile);
    }
    return (ssize_t)len;
}

static const devoptab_t kConsoleDevoptab = {
    .name = "console",
    .write_r = ConsoleWrite,
};

static void RedirectConsole(void) {
    devoptab_list[STD_OUT] = &kConsoleDevoptab;
    devoptab_list[STD_ERR] = &kConsoleDevoptab;
}

/* mkdir -p, for the SD card's folder. */
static void MakePath(const char* path) {
    char buf[256];
    size_t i, n = strlen(path);
    if (n >= sizeof(buf)) return;
    memcpy(buf, path, n + 1);
    for (i = 1; i <= n; ++i) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char c = buf[i];
            buf[i] = '\0';
            if (strchr(buf, '/') && mkdir(buf, 0777) != 0 && errno != EEXIST) { /* the volume itself fails: fine */ }
            buf[i] = c;
        }
    }
}

/* 64-bit atomics (a timestamp in port/ui/port_bottom_ui.c): the 750 has no
 * 64-bit atomic instructions and devkitPPC no libatomic, so gcc's calls land
 * here, behind one lock shared by the three cores. */
static OSSpinLock sAtomicLock;
static int sAtomicLockReady;

static void AtomicLock(void) {
    if (!sAtomicLockReady) {
        OSInitSpinLock(&sAtomicLock);
        sAtomicLockReady = 1;
    }
    OSUninterruptibleSpinLock_Acquire(&sAtomicLock);
}

static void AtomicUnlock(void) {
    OSUninterruptibleSpinLock_Release(&sAtomicLock);
}

uint64_t __atomic_load_8(const volatile void* p, int order) {
    uint64_t v;
    (void)order;
    AtomicLock();
    v = *(const volatile uint64_t*)p;
    AtomicUnlock();
    return v;
}

void __atomic_store_8(volatile void* p, uint64_t v, int order) {
    (void)order;
    AtomicLock();
    *(volatile uint64_t*)p = v;
    AtomicUnlock();
}

bool __atomic_compare_exchange_8(volatile void* p, void* expected, uint64_t desired, bool weak, int success,
                                 int failure) {
    bool ok;
    (void)weak;
    (void)success;
    (void)failure;
    AtomicLock();
    ok = *(volatile uint64_t*)p == *(uint64_t*)expected;
    if (ok)
        *(volatile uint64_t*)p = desired;
    else
        *(uint64_t*)expected = *(volatile uint64_t*)p;
    AtomicUnlock();
    return ok;
}

const char* WiiU_Init(void) {
    RedirectConsole();
    AtomicLock(); /* initialised here, before any thread starts */
    AtomicUnlock();
    sStartTime = OSGetTime();
    MakePath(WIIU_DATA_DIR);
    if (chdir(WIIU_DATA_DIR) != 0) return NULL;
    sLogFile = fopen(WIIU_LOG_FILE, "w");
    return WIIU_DATA_DIR;
}
void WiiU_LogSystemInfo(void) {
    int mcp = MCP_Open();
    MCPSystemVersion version;
    const OSSystemInfo* system = OSGetSystemInfo();
    DIR* dir;

    if (mcp >= 0 && MCP_GetSystemVersion(mcp, &version) == 0)
        printf("[Wii U] System %u.%u.%u%c\n", (unsigned)version.major, (unsigned)version.minor,
               (unsigned)version.patch, version.region ? version.region : '?');
    else
        printf("[Wii U] System version unavailable\n");
    if (mcp >= 0) MCP_Close(mcp);
    printf("[Wii U] Title %016llX, main thread on core %u, CPU %u MHz, bus %u MHz\n",
           (unsigned long long)OSGetTitleID(), (unsigned)OSGetCoreId(),
           system ? (unsigned)(system->coreClockSpeed / 1000000) : 0u,
           system ? (unsigned)(system->busClockSpeed / 1000000) : 0u);
    /* What the folder holds: which ROMs, a save, a replay, the updater's files. */
    dir = opendir(".");
    if (dir) {
        struct dirent* entry;
        printf("[Wii U] Files in %s:\n", WIIU_DATA_DIR);
        while ((entry = readdir(dir)) != NULL) {
            struct stat st;
            if (entry->d_name[0] == '.') continue;
            if (stat(entry->d_name, &st) != 0)
                printf("[Wii U]   %s\n", entry->d_name);
            else if (S_ISDIR(st.st_mode))
                printf("[Wii U]   %s/\n", entry->d_name);
            else
                printf("[Wii U]   %s (%ld bytes)\n", entry->d_name, (long)st.st_size);
        }
        closedir(dir);
    }
}

uint32_t WiiU_Milliseconds(void) { return (uint32_t)OSTicksToMilliseconds(OSGetTime() - sStartTime); }

/* ---- Crash and freeze reports ------------------------------------------------------------ */

/* An address with the function it falls in, when the loader knows the symbol (the RPX keeps
 * its symbol table); else the bare address, which addr2line on mzm-wiiu.elf resolves. */
static int FormatAddress(char* out, size_t cap, uint32_t addr) {
    char name[96];
    uint32_t start = OSGetSymbolName(addr, name, sizeof(name));
    if (start && start <= addr) return snprintf(out, cap, "0x%08X %s+0x%X", (unsigned)addr, name, (unsigned)(addr - start));
    return snprintf(out, cap, "0x%08X", (unsigned)addr);
}

/* A report built with snprintf into a fixed buffer: nothing here takes a lock or allocates,
 * so it can run from an exception handler. */
typedef struct {
    char* buf;
    size_t cap;
    size_t len;
} Report;

static void Put(Report* r, const char* fmt, ...) {
    va_list args;
    int n;
    if (r->len + 1 >= r->cap) return;
    va_start(args, fmt);
    n = vsnprintf(r->buf + r->len, r->cap - r->len, fmt, args);
    va_end(args);
    if (n > 0) r->len += (size_t)n < r->cap - r->len ? (size_t)n : r->cap - r->len - 1;
}

static void PutAddress(Report* r, const char* label, uint32_t addr) {
    char line[160];
    FormatAddress(line, sizeof(line), addr);
    Put(r, "%s%s\n", label, line);
}

/* The back chain from a stack pointer: each frame's first word is the caller's stack
 * pointer, its second the return address saved there. */
static void PutStack(Report* r, uint32_t sp) {
    int i;
    Put(r, "Call stack (newest first):\n");
    for (i = 0; i < 24; ++i) {
        const uint32_t* frame = (const uint32_t*)sp;
        char line[160];
        if (!sp || (sp & 3) || !OSIsAddressValid(sp) || !OSIsAddressValid(sp + 4)) break;
        if (i > 0 || frame[1]) { /* the innermost frame's LR word is not written yet */
            FormatAddress(line, sizeof(line), frame[1]);
            Put(r, "  %2d  %s\n", i, line);
        }
        if (frame[0] <= sp) break; /* the chain only goes up */
        sp = frame[0];
    }
}

static void PutContext(Report* r, const OSContext* c, bool full) {
    int i;
    PutAddress(r, "PC  (SRR0) = ", c->srr0);
    PutAddress(r, "LR         = ", c->lr);
    if (full) {
        Put(r, "DAR = 0x%08X  DSISR = 0x%08X  SRR1 = 0x%08X  CR = 0x%08X  CTR = 0x%08X\n", (unsigned)c->dar,
            (unsigned)c->dsisr, (unsigned)c->srr1, (unsigned)c->cr, (unsigned)c->ctr);
        for (i = 0; i < 16; ++i)
            Put(r, "r%-2d = 0x%08X   r%-2d = 0x%08X\n", i, (unsigned)c->gpr[i], i + 16, (unsigned)c->gpr[i + 16]);
    }
    PutStack(r, c->gpr[1]);
}

#ifndef MZM_PORT_VERSION
#define MZM_PORT_VERSION "(no version)"
#endif
#ifdef MZM_PORT_BETA
#define MZM_PORT_BUILD_BETA 1
#else
#define MZM_PORT_BUILD_BETA 0
#endif

static char sCrashText[8192];
static size_t sCrashLength;
static char sCrashSummary[256];
static volatile uint32_t sCrashed;
static OSThread sCrashThread __attribute__((aligned(16)));
static uint8_t sCrashThreadStack[16 * 1024] __attribute__((aligned(16)));
static OSThread* sMainThread;

/* The crashed thread stays suspended; this one writes the report to the SD card with
 * open/write (no stdio lock, which the crashed thread may hold), then shows the summary
 * on the system's error screen. */
static int CrashReportThread(int argc, void* argv) {
    int fd;
    (void)argc;
    (void)argv;
    OSConsoleWrite(sCrashText, (uint32_t)sCrashLength);
    fd = open(WIIU_DATA_DIR "/" WIIU_CRASH_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        write(fd, sCrashText, sCrashLength);
        fsync(fd);
        close(fd);
    }
    OSFatal(sCrashSummary);
    return 0;
}

static BOOL HandleException(const char* kind, OSContext* context) {
    Report r = { sCrashText, sizeof(sCrashText), 0 };
    char where[96];
    OSThread* thread = OSGetCurrentThread();
    const char* threadName = thread ? OSGetThreadName(thread) : NULL;

    if (sCrashed++) return FALSE; /* a second one, maybe from the report itself: the system's */

    Platform_PC_DescribeState(where, sizeof(where));
    Put(&r, "Metroid: Zero Mission (Wii U) %s%s crashed\n", MZM_PORT_VERSION, MZM_PORT_BUILD_BETA ? " BETA" : "");
    Put(&r, "Exception: %s on core %u, thread '%s', %u.%03u s after start\n", kind, (unsigned)OSGetCoreId(),
        threadName ? threadName : "?", (unsigned)(WiiU_Milliseconds() / 1000), (unsigned)(WiiU_Milliseconds() % 1000));
    Put(&r, "Game: %s\n", where);
    PutContext(&r, context, true);
    if (sMainThread && thread != sMainThread) {
        Put(&r, "\nMain thread (as last switched out):\n");
        PutContext(&r, &sMainThread->context, false);
    }
    sCrashLength = r.len;

    snprintf(sCrashSummary, sizeof(sCrashSummary),
             "MZM crashed (%s at 0x%08X, %s).\nThe details are in sd:/wiiu/apps/mzm/" WIIU_CRASH_FILE
             ".\nHold POWER to turn the console off.",
             kind, (unsigned)context->srr0, where);

    OSCreateThread(&sCrashThread, CrashReportThread, 0, NULL, sCrashThreadStack + sizeof(sCrashThreadStack),
                   sizeof(sCrashThreadStack), 0, OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED);
    OSResumeThread(&sCrashThread);
    OSSuspendThread((OSThread*)context); /* an exception's context is its thread's */
    return TRUE;
}

static BOOL OnDsi(OSContext* c) { return HandleException("DSI (bad data address)", c); }
static BOOL OnIsi(OSContext* c) { return HandleException("ISI (bad code address)", c); }
static BOOL OnAlignment(OSContext* c) { return HandleException("ALIGNMENT", c); }
static BOOL OnProgram(OSContext* c) { return HandleException("PROGRAM (illegal instruction or trap)", c); }

/* Every second: has a frame finished? After WATCHDOG_SECONDS without one it logs where the
 * game was and where the main thread stands (blocked on a lock, its saved registers show
 * on what), and again when frames come back. */
#define WATCHDOG_SECONDS 5
static OSThread sWatchdogThread __attribute__((aligned(16)));
static uint8_t sWatchdogStack[16 * 1024] __attribute__((aligned(16)));
static char sWatchdogText[4096];

static int WatchdogThread(int argc, void* argv) {
    uint32_t last = 0, idle = 0;
    (void)argc;
    (void)argv;
    for (;;) {
        uint32_t frame;
        OSSleepTicks(OSMillisecondsToTicks(1000));
        frame = Platform_PC_CurrentFrame();
        if (frame != last) {
            if (idle >= WATCHDOG_SECONDS)
                printf("[Wii U] Frames again after %u s without any (frame %u)\n", (unsigned)idle, (unsigned)frame);
            last = frame;
            idle = 0;
            continue;
        }
        if (frame == 0 || ++idle != WATCHDOG_SECONDS) continue;
        {
            Report r = { sWatchdogText, sizeof(sWatchdogText), 0 };
            char where[96];
            Platform_PC_DescribeState(where, sizeof(where));
            Put(&r, "[Wii U] WATCHDOG: no frame for %u s (a freeze, or the HOME menu). Game: %s\n", WATCHDOG_SECONDS,
                where);
            if (sMainThread) {
                Put(&r, "Main thread (registers as last switched out; current if it is blocked):\n");
                PutContext(&r, &sMainThread->context, false);
            }
            fwrite(sWatchdogText, 1, r.len, stdout);
            fflush(stdout);
        }
    }
    return 0;
}

void WiiU_StartDiagnostics(void) {
    sMainThread = OSGetCurrentThread();
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_DSI, OnDsi);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_ISI, OnIsi);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_ALIGNMENT, OnAlignment);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_PROGRAM, OnProgram);
    /* A crash file from an earlier run would be mistaken for this one's. */
    remove(WIIU_CRASH_FILE);
    if (OSCreateThread(&sWatchdogThread, WatchdogThread, 0, NULL, sWatchdogStack + sizeof(sWatchdogStack),
                       sizeof(sWatchdogStack), 15, OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED)) {
        OSSetThreadName(&sWatchdogThread, "mzm watchdog");
        OSResumeThread(&sWatchdogThread);
    }
    printf("[Wii U] Crash handler and watchdog on (a crash writes %s)\n", WIIU_CRASH_FILE);
}
#endif /* __WIIU__ */
