/* The web guide's system half on the 3DS (port/web/port_web_guide_host.h). */
#include "port_web_guide_host.h"

#include "net_3ds.h"
#include "platform_3ds.h"

#include <3ds.h>
#include <fcntl.h>
#include <unistd.h>

enum { WG_STACK = 16 * 1024 };

static Thread sThread;
static bool sRomfs;

bool WebGuideHost_Wanted(void) {
    extern bool Port_Config_GetWebGuide(void);
    return Port_Config_GetWebGuide();
}

bool WebGuideHost_Start(void) {
    if (!Net3DS_Acquire()) return false;
    if (!sRomfs) sRomfs = R_SUCCEEDED(romfsInit()); /* stays mounted */
    return true;
}

void WebGuideHost_Stop(void) { Net3DS_Release(); }

uint32_t WebGuideHost_Address(void) { return Net3DS_WifiConnected() ? (uint32_t)gethostid() : 0; }

bool WebGuideHost_NonBlocking(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) == 0; }

uint64_t WebGuideHost_Ms(void) { return osGetTime(); }

void WebGuideHost_Sleep(int ms) { svcSleepThread((s64)ms * 1000000); }

bool WebGuideHost_RunThread(void (*function)(void*)) {
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    priority = priority + 5 <= 0x3F ? priority + 5 : 0x3F; /* below the FTP server's too */
    sThread = threadCreate(function, NULL, WG_STACK, priority, Platform3DS_CanUseCore1() ? 1 : 0, false);
    return sThread != NULL;
}

void WebGuideHost_JoinThread(void) {
    threadJoin(sThread, U64_MAX);
    threadFree(sThread);
    sThread = NULL;
}

bool WebGuideHost_Page(const char* name, WebGuidePage* page) {
    char path[48];
    snprintf(path, sizeof(path), "romfs:/web/%s", name);
    page->file = fopen(path, "rb");
    if (!page->file) return false;
    fseek(page->file, 0, SEEK_END);
    page->size = (uint32_t)ftell(page->file);
    fseek(page->file, 0, SEEK_SET);
    return true;
}
