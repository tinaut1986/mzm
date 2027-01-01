#ifndef PORT_WEB_GUIDE_HOST_H
#define PORT_WEB_GUIDE_HOST_H

/* What the web guide's server (port_web_guide_server.c) needs from the system: on the 3DS
 * platform/3ds/source/web_guide_3ds.c, on the PS Vita and the Wii U platform/pc/source/web_guide_pc.c. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* The option (web_guide in the settings file). */
bool WebGuideHost_Wanted(void);

/* The network, for as long as the server runs: Start on the logic thread, Stop once the thread ended. */
bool WebGuideHost_Start(void);
void WebGuideHost_Stop(void);
/* The console's address as in s_addr, 0 while it has no connection. On the server's thread. */
uint32_t WebGuideHost_Address(void);
bool WebGuideHost_NonBlocking(int fd);

uint64_t WebGuideHost_Ms(void);
void WebGuideHost_Sleep(int ms);
/* One thread, below the game's priority. */
bool WebGuideHost_RunThread(void (*function)(void*));
void WebGuideHost_JoinThread(void);

/* A file of the page: open (`file`) or in memory (`data`). */
typedef struct {
    FILE* file;
    const uint8_t* data;
    uint32_t size;
} WebGuidePage;
bool WebGuideHost_Page(const char* name, WebGuidePage* page);

#endif /* PORT_WEB_GUIDE_HOST_H */
