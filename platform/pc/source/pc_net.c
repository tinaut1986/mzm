/* libcurl opened at run time for the PC's RetroAchievements and updater (pc_net.h). */
#ifdef PORT_PC_NET
#include "pc_net.h"

#include <SDL.h>
#include <dlfcn.h>
#include <stdio.h>

PcCurlApi gPcCurl;

static SDL_SpinLock sLock; /* needs no set-up, so either thread may come first */
static int sUsers;
static void* sLib;
static bool sTried;

static bool Open(void) {
    static const char* const kNames[] = { "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so" };
    if (sLib) return true;
    if (sTried) return false;
    sTried = true;
    for (unsigned i = 0; i < sizeof(kNames) / sizeof(kNames[0]) && !sLib; ++i) sLib = dlopen(kNames[i], RTLD_NOW);
    if (!sLib) {
        fprintf(stderr, "[NET] No libcurl (32-bit libcurl.so.4): no RetroAchievements, no updates. %s\n", dlerror());
        return false;
    }
#define LOAD(field, name)                                                         \
    if (!(*(void**)&gPcCurl.field = dlsym(sLib, name))) {                         \
        fprintf(stderr, "[NET] libcurl has no %s\n", name);                       \
        dlclose(sLib);                                                            \
        sLib = NULL;                                                              \
        return false;                                                             \
    }
    LOAD(global_init, "curl_global_init")
    LOAD(global_cleanup, "curl_global_cleanup")
    LOAD(easy_init, "curl_easy_init")
    LOAD(easy_setopt, "curl_easy_setopt")
    LOAD(easy_perform, "curl_easy_perform")
    LOAD(easy_getinfo, "curl_easy_getinfo")
    LOAD(easy_cleanup, "curl_easy_cleanup")
    LOAD(easy_strerror, "curl_easy_strerror")
    LOAD(slist_append, "curl_slist_append")
    LOAD(slist_free_all, "curl_slist_free_all")
#undef LOAD
    return true;
}

bool PortPcNet_Acquire(void) {
    bool ok;
    SDL_AtomicLock(&sLock);
    ok = Open();
    if (ok && sUsers == 0) ok = gPcCurl.global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    if (ok) ++sUsers;
    SDL_AtomicUnlock(&sLock);
    return ok;
}

void PortPcNet_Release(void) {
    SDL_AtomicLock(&sLock);
    if (sUsers > 0 && --sUsers == 0) gPcCurl.global_cleanup();
    SDL_AtomicUnlock(&sLock);
}
#endif /* PORT_PC_NET */
