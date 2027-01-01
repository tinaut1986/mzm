/* The web guide's system half on the PS Vita and the Wii U (port/web/port_web_guide_host.h). The
 * page's files are in the binary (tools/web-guide/embed_pages.py), so the updaters and the packages
 * need nothing more. */
#if defined(__vita__) || defined(__WIIU__)

#include "port_web_guide_host.h"

#include <SDL.h>
#include <string.h>
#include <sys/socket.h>

#ifdef __vita__
#include <psp2/net/netctl.h>
#else
#include <fcntl.h>
#include <nn/ac.h>
#endif

enum { WG_STACK = 64 * 1024 };

/* port_updater_console.c: shared with the updater (and the Vita's RetroAchievements). */
#ifdef __vita__
extern bool PortVitaNet_Acquire(void);
extern void PortVitaNet_Release(void);
#else
extern void PortWiiuNet_Acquire(void);
extern void PortWiiuNet_Release(void);
static bool sNetHeld;
#endif

/* The generated web_guide_pages.c. */
typedef struct {
    const char* name;
    const unsigned char* data;
    unsigned size;
} WebGuideFile;
extern const WebGuideFile gWebGuideFiles[];
extern const unsigned gWebGuideFileCount;

static SDL_Thread* sThread;
static void (*sFunction)(void*);

bool WebGuideHost_Wanted(void) {
    extern bool PortUi_WebGuideOn(void);
    return PortUi_WebGuideOn();
}

#ifdef __vita__
bool WebGuideHost_Start(void) { return PortVitaNet_Acquire(); }

void WebGuideHost_Stop(void) { PortVitaNet_Release(); }

uint32_t WebGuideHost_Address(void) {
    SceNetCtlInfo info;
    unsigned part[4];
    uint8_t bytes[4];
    uint32_t address;
    int state = 0;
    if (sceNetCtlInetGetState(&state) < 0 || state != SCE_NETCTL_STATE_CONNECTED) return 0;
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0) return 0;
    if (sscanf(info.ip_address, "%u.%u.%u.%u", &part[0], &part[1], &part[2], &part[3]) != 4) return 0;
    for (int i = 0; i < 4; ++i) bytes[i] = (uint8_t)part[i];
    memcpy(&address, bytes, sizeof(address));
    return address;
}

bool WebGuideHost_NonBlocking(int fd) {
    const int yes = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &yes, sizeof(yes)) == 0;
}
#else
/* Connecting can take seconds: it is done on the server's thread, the first time it asks. */
bool WebGuideHost_Start(void) { return true; }

void WebGuideHost_Stop(void) {
    if (sNetHeld) PortWiiuNet_Release();
    sNetHeld = false;
}

uint32_t WebGuideHost_Address(void) {
    uint32_t address = 0;
    if (!sNetHeld) {
        PortWiiuNet_Acquire();
        sNetHeld = true;
    }
    return NNResult_IsSuccess(ACGetAssignedAddress(&address)) ? address : 0;
}

bool WebGuideHost_NonBlocking(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) == 0; }
#endif

uint64_t WebGuideHost_Ms(void) { return SDL_GetTicks64(); }

void WebGuideHost_Sleep(int ms) { SDL_Delay((Uint32)ms); }

static int ThreadMain(void* argument) {
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
    sFunction(argument);
    return 0;
}

bool WebGuideHost_RunThread(void (*function)(void*)) {
    sFunction = function;
    sThread = SDL_CreateThreadWithStackSize(ThreadMain, "web guide", WG_STACK, NULL);
    return sThread != NULL;
}

void WebGuideHost_JoinThread(void) {
    SDL_WaitThread(sThread, NULL);
    sThread = NULL;
}

bool WebGuideHost_Page(const char* name, WebGuidePage* page) {
    for (unsigned i = 0; i < gWebGuideFileCount; ++i) {
        if (strcmp(name, gWebGuideFiles[i].name) != 0) continue;
        page->data = gWebGuideFiles[i].data;
        page->size = gWebGuideFiles[i].size;
        return true;
    }
    return false;
}

#endif /* __vita__ || __WIIU__ */
