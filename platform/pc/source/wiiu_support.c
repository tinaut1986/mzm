/* Wii U pieces of the PC build (OS_TARGET=wiiu): where the ROM and mzm.sav
 * live, and stdout/stderr on the system console, which Cemu shows in its log
 * (Debug -> Logging -> Coreinit Logging) and a console sends to its debug
 * output. See wiiu_support.h. */
#ifdef __WIIU__
#include "wiiu_support.h"

#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/mcp.h>
#include <coreinit/spinlock.h>
#include <coreinit/systeminfo.h>
#include <coreinit/time.h>
#include <coreinit/title.h>

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <unistd.h>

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
#ifdef PORT_WIIU_DEBUG
    /* A tester often opens the game again after the problem: the debug build
     * keeps the previous run's log next to the new one. */
    remove(WIIU_LOG_PREVIOUS_FILE);
    rename(WIIU_LOG_FILE, WIIU_LOG_PREVIOUS_FILE);
#endif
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
#endif /* __WIIU__ */
