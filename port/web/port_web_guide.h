#ifndef PORT_WEB_GUIDE_H
#define PORT_WEB_GUIDE_H

/* The web guide (docs/web-guide.md) in two halves. The server (port_web_guide_server.c)
 * knows HTTP and nothing of the game; the game's half (port_web_guide_game.c) knows what to tell and
 * nothing of the network. These are the calls between them, all made on the server's thread. */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char* p;
    unsigned n, cap;
    bool full; /* something did not fit: the text is not to be used */
} WebGuideText;

__attribute__((format(printf, 2, 3))) void WebGuide_Put(WebGuideText* t, const char* fmt, ...);

/* The messages a page gets, each sent when its text changes. */
typedef enum {
    WEB_GUIDE_META,     /* version, language: once */
    WEB_GUIDE_MAP,      /* the squares visited */
    WEB_GUIDE_STATE,    /* items, equipment, events */
    WEB_GUIDE_POSITION, /* where Samus is */
    WEB_GUIDE_EVENTS
} WebGuideEvent;

enum { WEB_GUIDE_TEXT_MAX = 3584 }; /* the longest message */

const char* WebGuideGame_EventName(WebGuideEvent event);
void WebGuideGame_Write(WebGuideEvent event, WebGuideText* t);

/* Whether the page may know where everything is (never in RetroAchievements hardcore mode). */
bool WebGuideGame_PlacesAllowed(void);

/* The map's graphics from the ROM: pieces of memory to send one after the other. `work` keeps what
 * has to be unpacked, WEB_GUIDE_WORK bytes that live as long as the server; it is filled once, by
 * WebGuideGame_Prepare. */
enum { WEB_GUIDE_PIECES = 40, WEB_GUIDE_WORK = 7 * 32 * 32 * 2 };
typedef struct {
    const uint8_t* data;
    uint32_t size;
} WebGuidePiece;
typedef struct {
    WebGuidePiece pieces[WEB_GUIDE_PIECES];
    unsigned count;
    uint32_t sizes[WEB_GUIDE_PIECES]; /* the first piece of a room's answers: how many follow and their sizes, little-endian */
} WebGuideAnswer;
void WebGuideGame_Prepare(uint8_t* work);
void WebGuideGame_MapGraphics(const uint8_t* work, WebGuideAnswer* answer);

/* /icons, /common and the paths under /tiles/ and /room/: what the page needs to draw the things on the
 * map and the real rooms, as the ROM has it, packed. False when there is no such thing. `answer` must stay where it is until it is sent. */
bool WebGuideGame_RoomGraphics(const char* path, WebGuideAnswer* answer);

#endif /* PORT_WEB_GUIDE_H */
