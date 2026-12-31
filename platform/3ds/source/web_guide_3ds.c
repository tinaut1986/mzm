#include "web_guide_3ds.h"

#include "net_3ds.h"
#include "platform_3ds.h"
#include "port_web_guide.h"

#include <3ds.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* The web guide's server (docs/web-guide.md), from the Minish Cap port's. What it says of the game
 * comes from port/web/port_web_guide_game.c. */

extern void Port_DebugLog(const char* msg);
extern bool Port_Config_GetWebGuide(void);

enum {
    WG_CLIENTS = 6,          /* a page takes one; its other requests come and go, two at a time */
    WG_REQUEST_MAX = 1024,   /* only the first line is used; a longer request is refused */
    WG_OUT_SIZE = 4096,      /* what one client has waiting to be sent */
    WG_IDLE_NAP_MS = 200,    /* nobody connected */
    WG_OPEN_NAP_MS = 50,     /* pages open, nothing to send */
    WG_ALERT_MS = 300,       /* after an answer the next request is expected: naps stay short */
    WG_BUSY_NAP_MS = 10,     /* a file on its way: at most 4 KB per nap */
    WG_PING_MS = 15000,      /* a comment line, to notice a page that went away */
    WG_REQUEST_TIMEOUT_MS = 5000,
    WG_STALL_TIMEOUT_MS = 20000,
    WG_LISTEN_RETRY_MS = 2000,
    WG_STACK = 16 * 1024,
};

/* The shortest time between two messages of each kind; 0 = once. */
static const uint16_t kEventMs[WEB_GUIDE_EVENTS] = {
    [WEB_GUIDE_META] = 0, [WEB_GUIDE_MAP] = 1000, [WEB_GUIDE_STATE] = 1000, [WEB_GUIDE_POSITION] = 250,
};

typedef enum { WG_FREE, WG_READING, WG_SENDING, WG_EVENTS } WgMode;

typedef struct {
    int fd;
    WgMode mode;
    char in[WG_REQUEST_MAX];
    unsigned inUsed;
    char out[WG_OUT_SIZE];
    unsigned outUsed, outSent;
    FILE* file;                            /* WG_SENDING: a file of the romfs */
    WebGuideAnswer answer;                 /* WG_SENDING: pieces of memory */
    uint8_t piece;
    uint32_t pieceSent;                    /* of the current one */
    uint64_t since;                        /* the last progress, osGetTime() */
    uint64_t eventAt[WEB_GUIDE_EVENTS];
    uint32_t eventHash[WEB_GUIDE_EVENTS];  /* of the last text sent */
    bool eventSent[WEB_GUIDE_EVENTS];
} WgClient;

/* Everything the server needs while it runs, in one allocation. */
typedef struct {
    WgClient clients[WG_CLIENTS];
    char text[WEB_GUIDE_TEXT_MAX];
    uint8_t work[WEB_GUIDE_WORK];
} WgData;

static Thread sThread;
static volatile bool sRun, sDone;
static bool sNetHeld, sRomfs;
static WgData* sData;
static int sListen = -1;
static volatile uint32_t sIp;
static const char* volatile sReason = "OFF";

void WebGuide_Put(WebGuideText* t, const char* fmt, ...) {
    if (t->full) return;
    va_list args;
    va_start(args, fmt);
    const int w = vsnprintf(t->p + t->n, t->cap - t->n, fmt, args);
    va_end(args);
    if (w < 0 || (unsigned)w >= t->cap - t->n) t->full = true;
    else t->n += (unsigned)w;
}

static uint32_t Hash(const char* p, unsigned n) {
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}

/* ---- clients ---- */

static void CloseClient(WgClient* c) {
    if (c->file) fclose(c->file);
    if (c->fd >= 0) {
        shutdown(c->fd, SHUT_RDWR);
        close(c->fd);
    }
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* What still fits in the client's buffer, once what was sent is dropped. */
static unsigned Room(WgClient* c) {
    if (c->outSent) {
        memmove(c->out, c->out + c->outSent, c->outUsed - c->outSent);
        c->outUsed -= c->outSent;
        c->outSent = 0;
    }
    return WG_OUT_SIZE - c->outUsed;
}

static bool Queue(WgClient* c, const char* p, unsigned n) {
    if (Room(c) < n) return false;
    memcpy(c->out + c->outUsed, p, n);
    c->outUsed += n;
    return true;
}

static bool QueueEvent(WgClient* c, const char* name, const char* text, unsigned n) {
    char head[40];
    const unsigned h = (unsigned)snprintf(head, sizeof(head), "event: %s\ndata: ", name);
    if (Room(c) < h + n + 2) return false;
    Queue(c, head, h);
    Queue(c, text, n);
    Queue(c, "\n\n", 2);
    return true;
}

/* One non-blocking send. False when the connection is gone. */
static bool Flush(WgClient* c, uint64_t now) {
    if (c->outSent >= c->outUsed) return true;
    const ssize_t w = send(c->fd, c->out + c->outSent, c->outUsed - c->outSent, 0);
    if (w > 0) {
        c->outSent += (unsigned)w;
        c->since = now;
        return true;
    }
    if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return now - c->since < WG_STALL_TIMEOUT_MS;
    return false;
}

static void AnswerCached(WgClient* c, const char* status, const char* type, const char* cache, long length,
                         const char* body) {
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nCache-Control: %s\r\n"
                     "X-Content-Type-Options: nosniff\r\nConnection: close\r\n",
                     status, type, cache);
    if (length >= 0) n += snprintf(head + n, sizeof(head) - (unsigned)n, "Content-Length: %ld\r\n", length);
    n += snprintf(head + n, sizeof(head) - (unsigned)n, "\r\n");
    c->outUsed = c->outSent = 0;
    Queue(c, head, (unsigned)n);
    if (body) Queue(c, body, (unsigned)strlen(body));
    c->mode = WG_SENDING;
}

static void Answer(WgClient* c, const char* status, const char* type, long length, const char* body) {
    AnswerCached(c, status, type, "no-store", length, body);
}

static void AnswerText(WgClient* c, const char* status, const char* text) {
    Answer(c, status, "text/plain; charset=utf-8", (long)strlen(text), text);
}

static void AnswerFile(WgClient* c, const char* name, const char* type) {
    char path[48];
    snprintf(path, sizeof(path), "romfs:/web/%s", name);
    c->file = fopen(path, "rb");
    if (!c->file) {
        AnswerText(c, "500 Internal Server Error", "The file is missing.\n");
        return;
    }
    fseek(c->file, 0, SEEK_END);
    const long size = ftell(c->file);
    fseek(c->file, 0, SEEK_SET);
    Answer(c, "200 OK", type, size, NULL);
}

/* What comes from the ROM never changes: the page asks with the build in the address (?v=), so the
 * browser may keep the answer. */
static const char kKeep[] = "private, max-age=2592000, immutable";

static void AnswerPieces(WgClient* c) {
    long bytes = 0;
    for (unsigned i = 0; i < c->answer.count; ++i) bytes += (long)c->answer.pieces[i].size;
    AnswerCached(c, "200 OK", "application/octet-stream", kKeep, bytes, NULL);
    c->piece = 0;
    c->pieceSent = 0;
}

static void Route(WgClient* c) {
    char path[64];
    if (strncmp(c->in, "GET ", 4) != 0) {
        AnswerText(c, "405 Method Not Allowed", "Read only.\n");
        return;
    }
    const unsigned n = (unsigned)strcspn(c->in + 4, " ?\r\n");
    snprintf(path, sizeof(path), "%.*s", n < sizeof(path) ? (int)n : (int)sizeof(path) - 1, c->in + 4);
    if (!strcmp(path, "/")) {
        AnswerFile(c, "index.html", "text/html; charset=utf-8");
    } else if (!strcmp(path, "/game.js")) {
        AnswerFile(c, "game.js", "text/javascript; charset=utf-8");
    } else if (!strcmp(path, "/places")) {
        if (WebGuideGame_PlacesAllowed()) AnswerFile(c, "places.json", "application/json");
        else AnswerText(c, "403 Forbidden", "Not in hardcore mode.\n");
    } else if (!strcmp(path, "/map")) {
        WebGuideGame_MapGraphics(sData->work, &c->answer);
        AnswerPieces(c);
    } else if (!strcmp(path, "/rooms.js")) {
        AnswerFile(c, "rooms.js", "text/javascript; charset=utf-8");
    } else if (!strcmp(path, "/rooms")) {
        AnswerFile(c, "rooms.json", "application/json");
    } else if (WebGuideGame_RoomGraphics(path, &c->answer)) {
        AnswerPieces(c);
    } else if (!strcmp(path, "/events")) {
        Answer(c, "200 OK", "text/event-stream", -1, "retry: 2000\n\n");
        c->mode = WG_EVENTS;
    } else {
        c->answer.count = 0;
        AnswerText(c, "404 Not Found", "Not found.\n");
    }
}

/* Tops up a response's buffer from its source. True while there is more. */
static bool Refill(WgClient* c) {
    const unsigned room = Room(c);
    if (c->file) {
        const size_t r = fread(c->out + c->outUsed, 1, room, c->file);
        c->outUsed += (unsigned)r;
        if (r < room) {
            fclose(c->file);
            c->file = NULL;
        }
    }
    while (c->piece < c->answer.count && c->outUsed < WG_OUT_SIZE) {
        const WebGuidePiece* piece = &c->answer.pieces[c->piece];
        uint32_t n = piece->size - c->pieceSent;
        if (n > WG_OUT_SIZE - c->outUsed) n = WG_OUT_SIZE - c->outUsed;
        memcpy(c->out + c->outUsed, piece->data + c->pieceSent, n);
        c->outUsed += n;
        c->pieceSent += n;
        if (c->pieceSent == piece->size) {
            c->piece++;
            c->pieceSent = 0;
        }
    }
    return c->outSent < c->outUsed || c->file || c->piece < c->answer.count;
}

static void Events(WgClient* c, uint64_t now) {
    for (int e = 0; e < WEB_GUIDE_EVENTS; ++e) {
        if (c->eventSent[e] && (kEventMs[e] == 0 || now - c->eventAt[e] < kEventMs[e])) continue;
        WebGuideText t = { sData->text, 0, sizeof(sData->text), false };
        WebGuideGame_Write((WebGuideEvent)e, &t);
        const uint32_t h = Hash(t.p, t.n);
        /* One that does not fit yet waits for the buffer to empty, and the later ones behind it. */
        if (!t.full && (!c->eventSent[e] || h != c->eventHash[e])) {
            if (!QueueEvent(c, WebGuideGame_EventName((WebGuideEvent)e), t.p, t.n)) break;
            c->eventSent[e] = true;
            c->eventHash[e] = h;
        }
        c->eventAt[e] = now;
    }
    if (c->outSent >= c->outUsed && now - c->since >= WG_PING_MS) Queue(c, ":\n\n", 3);
}

/* One step of one client. True when it has data on its way (the thread naps less). */
static bool Serve(WgClient* c, uint64_t now) {
    struct pollfd p = { .fd = c->fd, .events = POLLIN, .revents = 0 };
    if (poll(&p, 1, 0) < 0 || (p.revents & (POLLHUP | POLLERR | POLLNVAL))) {
        CloseClient(c);
        return false;
    }
    if (p.revents & POLLIN) {
        char drop[128];
        const bool reading = c->mode == WG_READING;
        char* to = reading ? c->in + c->inUsed : drop;
        const ssize_t r = recv(c->fd, to, reading ? sizeof(c->in) - 1 - c->inUsed : sizeof(drop), 0);
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
            CloseClient(c);
            return false;
        }
        if (reading && r > 0) {
            c->inUsed += (unsigned)r;
            c->in[c->inUsed] = 0;
            if (strstr(c->in, "\r\n\r\n")) Route(c);
            else if (c->inUsed >= sizeof(c->in) - 1) AnswerText(c, "431 Request Header Fields Too Large", "");
        }
    }
    if (c->mode == WG_READING) {
        if (now - c->since > WG_REQUEST_TIMEOUT_MS) CloseClient(c);
        return false;
    }
    if (c->mode == WG_EVENTS) Events(c, now);
    const bool more = c->mode == WG_SENDING ? Refill(c) : c->outSent < c->outUsed;
    if (!Flush(c, now) || (c->mode == WG_SENDING && !more)) {
        CloseClient(c);
        return false;
    }
    return more;
}

/* ---- the server ---- */

static void CloseListener(void) {
    if (sListen >= 0) close(sListen);
    sListen = -1;
}

static bool OpenListener(void) {
    sIp = 0;
    if (!Net3DS_WifiConnected()) {
        sReason = "NO WI-FI";
        return false;
    }
    sListen = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (sListen >= 0) {
        int yes = 1;
        setsockopt(sListen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET;
        a.sin_port = htons(WEB_GUIDE_PORT);
        a.sin_addr.s_addr = INADDR_ANY;
        if (bind(sListen, (struct sockaddr*)&a, sizeof(a)) == 0 && listen(sListen, WG_CLIENTS) == 0 &&
            fcntl(sListen, F_SETFL, fcntl(sListen, F_GETFL, 0) | O_NONBLOCK) == 0) {
            sIp = (uint32_t)gethostid();
            return true;
        }
        CloseListener();
    }
    sReason = "PORT BUSY";
    return false;
}

/* False when the listening socket no longer works (Wi-Fi lost, the console slept). */
static bool Accept(uint64_t now) {
    struct pollfd p = { .fd = sListen, .events = POLLIN, .revents = 0 };
    if (poll(&p, 1, 0) < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) return false;
    if (!(p.revents & POLLIN)) return true;
    struct sockaddr_in peer;
    socklen_t len = sizeof(peer);
    const int fd = accept(sListen, (struct sockaddr*)&peer, &len);
    if (fd < 0) return errno == EAGAIN || errno == EWOULDBLOCK;
    for (int i = 0; i < WG_CLIENTS; ++i) {
        WgClient* c = &sData->clients[i];
        if (c->mode != WG_FREE) continue;
        if (fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) != 0) break;
        const int sendBuffer = 32 * 1024; /* the system's own is small: each 4 KB waited for the browser's answer */
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof(sendBuffer));
        c->fd = fd;
        c->mode = WG_READING;
        c->since = now;
        return true;
    }
    close(fd); /* full: the browser tries again */
    return true;
}

static void WebGuideMain(void* argument) {
    (void)argument;
    uint64_t checkedAt = 0, busyAt = 0;
    while (sRun) {
        const uint64_t now = osGetTime();
        if (now - checkedAt >= WG_LISTEN_RETRY_MS) {
            /* After a sleep or a change of network the old socket answers nobody. */
            checkedAt = now;
            if (sListen >= 0 && (!Net3DS_WifiConnected() || (uint32_t)gethostid() != sIp)) {
                for (int i = 0; i < WG_CLIENTS; ++i) CloseClient(&sData->clients[i]);
                CloseListener();
            }
            if (sListen < 0) OpenListener();
        }
        int nap = WG_IDLE_NAP_MS;
        if (sListen >= 0 && !Accept(now)) {
            CloseListener();
            sIp = 0;
        }
        bool open = false, busy = false;
        for (int i = 0; i < WG_CLIENTS; ++i) {
            WgClient* c = &sData->clients[i];
            if (c->mode == WG_FREE) continue;
            open = true;
            busy |= Serve(c, now);
        }
        if (busy) busyAt = now;
        if (open) nap = now - busyAt < WG_ALERT_MS ? WG_BUSY_NAP_MS : WG_OPEN_NAP_MS;
        svcSleepThread((s64)nap * 1000000);
    }
    for (int i = 0; i < WG_CLIENTS; ++i) CloseClient(&sData->clients[i]);
    CloseListener();
    sIp = 0;
    sDone = true;
}

static bool Start(void) {
    if (!Net3DS_Acquire()) {
        sReason = "NO NETWORK";
        return false;
    }
    sNetHeld = true;
    if (!sRomfs) sRomfs = R_SUCCEEDED(romfsInit()); /* stays mounted */
    sData = calloc(1, sizeof(*sData));
    if (sData) {
        WebGuideGame_Prepare(sData->work);
        for (int i = 0; i < WG_CLIENTS; ++i) sData->clients[i].fd = -1;
        s32 priority = 0x30;
        svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
        priority = priority + 5 <= 0x3F ? priority + 5 : 0x3F; /* below the FTP server's too */
        sReason = "STARTING";
        sDone = false;
        sRun = true;
        sThread = threadCreate(WebGuideMain, NULL, WG_STACK, priority, Platform3DS_CanUseCore1() ? 1 : 0, false);
    }
    if (!sThread) {
        sRun = false;
        free(sData);
        sData = NULL;
        Net3DS_Release();
        sNetHeld = false;
        sReason = "NO MEMORY";
        return false;
    }
    Port_DebugLog("web guide: on");
    return true;
}

/* Frees a thread that has ended. */
static void Reap(void) {
    threadJoin(sThread, U64_MAX);
    threadFree(sThread);
    sThread = NULL;
    free(sData);
    sData = NULL;
    if (sNetHeld) Net3DS_Release();
    sNetHeld = false;
    sReason = "OFF";
    Port_DebugLog("web guide: off");
}

void WebGuide_Tick(void) {
    static unsigned retry = 120;
    const bool want = Port_Config_GetWebGuide();
    if (sThread) {
        if (!want) sRun = false;
        if (sDone) Reap();
        retry = 120;
    } else if (!want) {
        sReason = "OFF";
        retry = 120;
    } else if (++retry >= 120) {
        retry = 0;
        Start();
    }
}

bool WebGuide_Address(char* out, unsigned cap) {
    const uint32_t ip = sIp;
    if (!ip) {
        snprintf(out, cap, "%s", sReason);
        return false;
    }
    snprintf(out, cap, "%lu.%lu.%lu.%lu:%d", (unsigned long)(ip & 0xFF), (unsigned long)((ip >> 8) & 0xFF),
             (unsigned long)((ip >> 16) & 0xFF), (unsigned long)(ip >> 24), WEB_GUIDE_PORT);
    return true;
}
