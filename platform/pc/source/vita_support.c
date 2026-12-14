/* PS Vita pieces of the PC build (OS_TARGET=vita): the clocks, the heap, where
 * the ROM and mzm.sav live, and a log file in place of a console. See
 * vita_support.h and docs/gpu-renderer-common.md (step 5). */
#ifdef __vita__
#include "vita_support.h"

#include <psp2/kernel/clib.h>
#include <psp2/power.h>

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

/* newlib's heap; the default is far below what the ROM (8 MiB, read whole) and
 * the game's buffers take. param.sfo's ATTRIBUTE2=12 gives the app the memory. */
int _newlib_heap_size_user = 192 * 1024 * 1024;

const char* Vita_Init(void) {
    /* The GBA-speed game loop and the software PPU on one core: the fastest
     * clocks an app may set (as the RSDKv5 Vita port does). */
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);

    if (mkdir(VITA_DATA_DIR, 0777) != 0 && errno != EEXIST) {
        sceClibPrintf("[Vita] Cannot create %s\n", VITA_DATA_DIR);
        return NULL;
    }
    if (chdir(VITA_DATA_DIR) != 0) {
        sceClibPrintf("[Vita] Cannot enter %s\n", VITA_DATA_DIR);
        return NULL;
    }
    /* Emptied, then both streams append to it, so neither writes over the other. */
    FILE* log = fopen(VITA_LOG_FILE, "w");
    if (log) fclose(log);
    if (freopen(VITA_LOG_FILE, "a", stdout)) setvbuf(stdout, NULL, _IOLBF, 0);
    if (freopen(VITA_LOG_FILE, "a", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
    return VITA_DATA_DIR;
}
#endif /* __vita__ */
