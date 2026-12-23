#ifndef PORT_BOTTOM_UI_3DS_H
#define PORT_BOTTOM_UI_3DS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOTTOM_TAB_MAP = 0,
    BOTTOM_TAB_STATUS,
    BOTTOM_TAB_DEBUG,
    BOTTOM_TAB_OPTIONS,
    BOTTOM_TAB_STATE,
    BOTTOM_TAB_ACHIEVEMENTS,   /* appended: the tab index is saved in the config */
    BOTTOM_TAB_COUNT
} PortBottomTab;

void Port_BottomUI_Init(void);
void Port_BottomUI_SetTab(PortBottomTab tab);
PortBottomTab Port_BottomUI_GetTab(void);
int Port_BottomUI_GetZoom(void);
void Port_BottomUI_SetZoom(int zoom);
int Port_BottomUI_GetViewArea(void);
void Port_BottomUI_SetViewArea(int area);
/* The bottom screen's look: 0 MODERN, 1 CLASSIC (the game's pause screens, port_ui_classic.h). */
int Port_BottomUI_GetTheme(void);
void Port_BottomUI_SetTheme(int theme);
bool Port_BottomUI_GetFollowSamus(void);
void Port_BottomUI_SetFollowSamus(bool follow);
void Port_BottomUI_HandleTouchDrag(int touchX, int touchY, bool isNewTap);
void Port_BottomUI_TouchReleased(void);
void Port_BottomUI_Render(void);

/* Advance per-frame state (blink counter, RA session pump). Call every frame,
 * even when the UI itself is not redrawn this frame. */
void Port_BottomUI_FrameTick(void);

/* Whether Port_BottomUI_Render needs to run this frame. The bottom screen is
 * otherwise redrawn on a throttle (see PORT_BOTTOM_UI_REDRAW_INTERVAL) and
 * the persistent render target reused in between. Advances the throttle, so
 * call exactly once per frame. */
bool Port_BottomUI_WantsRedraw(void);

/* Force the next frame to redraw the bottom screen regardless of the
 * throttle -- call on any change the user should see immediately. */
void Port_BottomUI_MarkDirty(void);

/* A short message floating over the bottom screen for a few seconds, in the
 * bottom UI's own style. Safe to call from the game-logic thread; a new one
 * replaces the one showing. */
void Port_BottomUI_ShowNotice(const char* title, const char* body);

/* A line being typed, drawn over the whole bottom screen (the PC's text box, frontend_sdl.c):
 * between Draw2D's begin and end, in place of Port_BottomUI_Render. */
void Port_BottomUI_RenderTextEntry(const char* title, const char* text, bool password, const char* hint1,
                                   const char* hint2);
/* Options > NES Metroid: the GBA hands the machine to an emulator in the ROM
 * that the port cannot run, so the option only says so. */
void Port_NesMetroid_ShowUnavailable(void);
/* Options > Metroid Fusion link, while the gallery is still locked: unlocking
 * it takes a GBA link-cable session the 3DS cannot hold. */
void Port_FusionLink_ShowUnavailable(void);

/* Button control, for a console whose only screen shows this UI over the game
 * (the PS Vita: platform/pc/source/frontend_vita.c). Not on the 3DS. The
 * controls are the boxes the screen last drew and that nothing covers.
 * NavMove moves the focus to the nearest one that way (and shows the focus
 * frame); NavFocus gives its centre, for a tap there; NavTab taps the
 * previous / next tab; NavBack taps the screen's CLOSE / BACK, false when it
 * has none; NavHide hides the focus frame (a finger is used instead). */
void Port_BottomUI_NavMove(int dx, int dy);
bool Port_BottomUI_NavFocus(int* x, int* y);
void Port_BottomUI_NavTab(int delta);
bool Port_BottomUI_NavBack(void);
void Port_BottomUI_NavHide(void);
/* True once after the UI did something that needs the game running (RESTART GAME): a frontend
 * whose UI holds the game (the Vita's overlay) closes it. */
bool Port_BottomUI_TakeCloseRequest(void);

/* Returns true if the Debug tab should be visible (debug builds only).
 * In production builds PORT_DEBUG_TOOLS_ACTIVE is not defined, so this
 * returns false and the tab is hidden from the tab bar. */
bool Port_BottomUI_DebugTabVisible(void);
/* The interface language: 0-1 Japanese, 2 English, 3 German, 4 French, 5 Italian, 6 Spanish, 7 PT-BR. */
int Port_BottomUI_Language(void);

#ifdef __cplusplus
}
#endif

#endif /* PORT_BOTTOM_UI_3DS_H */
