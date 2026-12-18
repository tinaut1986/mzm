/* The PC's network (Linux, PORT_PC_NET): libcurl, opened at run time (pc_net.c), for
 * RetroAchievements (platform/3ds/source/port_retroachievements_3ds.c) and the updater
 * (port_updater_console.c). Opened, not linked: the binary starts on a system without it (the
 * Steam Deck has SteamOS's /usr/lib32/libcurl.so.4, Ubuntu its libcurl4t64:i386) and only those
 * two say it is missing. Include it in place of <curl/curl.h>: the curl_* calls below go through
 * the table. */
#ifndef PC_NET_H
#define PC_NET_H

#include <stdbool.h>

#define CURL_DISABLE_TYPECHECK 1
#include <curl/curl.h>

typedef struct {
    CURLcode (*global_init)(long flags);
    void (*global_cleanup)(void);
    CURL* (*easy_init)(void);
    CURLcode (*easy_setopt)(CURL* curl, CURLoption option, ...);
    CURLcode (*easy_perform)(CURL* curl);
    CURLcode (*easy_getinfo)(CURL* curl, CURLINFO info, ...);
    void (*easy_cleanup)(CURL* curl);
    const char* (*easy_strerror)(CURLcode code);
    struct curl_slist* (*slist_append)(struct curl_slist* list, const char* string);
    void (*slist_free_all)(struct curl_slist* list);
} PcCurlApi;

extern PcCurlApi gPcCurl;

/* Opens libcurl and runs curl_global_init, once, from any thread; the users count, the last one
 * cleans up. False when the library is not there (said once on stderr). */
bool PortPcNet_Acquire(void);
void PortPcNet_Release(void);

/* curl.h defines some of these names as macros of themselves. */
#undef curl_easy_setopt
#undef curl_easy_getinfo
#define curl_global_init gPcCurl.global_init
#define curl_global_cleanup gPcCurl.global_cleanup
#define curl_easy_init gPcCurl.easy_init
#define curl_easy_setopt gPcCurl.easy_setopt
#define curl_easy_perform gPcCurl.easy_perform
#define curl_easy_getinfo gPcCurl.easy_getinfo
#define curl_easy_cleanup gPcCurl.easy_cleanup
#define curl_easy_strerror gPcCurl.easy_strerror
#define curl_slist_append gPcCurl.slist_append
#define curl_slist_free_all gPcCurl.slist_free_all

#endif /* PC_NET_H */
