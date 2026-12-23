#ifndef SCREENS_PC_H
#define SCREENS_PC_H

/* The PC's two screens: the game (240x160) and the bottom-screen UI (320x240,
 * port/ui/port_bottom_ui.c). F2 cycles how they are shown:
 *
 *   STACKED     one window, the game above the UI (like a 3DS)
 *   SIDE        one window, side by side
 *   TWO_WINDOWS a window each (like a Wii U: TV and GamePad)
 *   GAME_ONLY   one window, the game alone
 *
 * The mouse on the UI is the stylus. */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SCREENS_STACKED = 0,
    SCREENS_SIDE,
    SCREENS_TWO_WINDOWS,
    SCREENS_GAME_ONLY,
    SCREENS_LAYOUT_COUNT
} ScreensLayout;

bool Screens_Open(int scale, ScreensLayout layout);
void Screens_Close(void);
bool Screens_IsOpen(void);

ScreensLayout Screens_Layout(void);
void Screens_CycleLayout(void);
/* True when the current layout shows the UI. */
bool Screens_ShowsBottom(void);

/* Takes the SDL events that concern the screens (mouse, window close/resize).
 * `event` is an SDL_Event*. Returns true when the user closed the game. */
bool Screens_HandleEvent(const void* event);

/* Once per frame, before the game runs: hands the stylus to the UI the way
 * the 3DS does (every frame while held, then a release). */
void Screens_PumpTouch(void);

/* bottom may be NULL when the layout does not show it. */
void Screens_Present(const uint32_t* top, const uint32_t* bottom);

#ifdef __WIIU__
/* The GPU renderer's canvas (port_gpu_wiiu.c): an RGBA8888 texture of the TV's window, linear,
 * that the renderer draws into with GX2. `generation` changes when the window (and so the
 * texture) is made again. False when there is none. */
bool Screens_GpuCanvas(void** image, int* width, int* height, int* pitchBytes, unsigned* generation);
/* Presents as Screens_Present does, the TV showing the canvas rectangle src (x, y, w, h, in
 * canvas pixels) on the TV rectangle dst (1280x720 pixels), smoothed or not. In a layout that
 * puts the game in a part of a window (stacked, side by side), the GBA frame alone (`frame`, in
 * canvas pixels) goes where the software frame would. */
void Screens_PresentCanvas(const float src[4], const float dst[4], const float frame[4], bool smooth,
                           const uint32_t* bottom);
#endif

#ifdef PORT_PC_GL
/* The PC's GPU renderer (port_gpu_gl.c). The WIDE view's extent, a side (GBA px): its canvas
 * holds no more. */
/* A Steam Deck's whole 1280x800 at X1: (1280 - 240) / 2 and (800 - 160) / 2. */
enum { PORT_PC_WIDE_MAX_X = 520, PORT_PC_WIDE_MAX_Y = 320 };
/* How much more than the GBA frame the main window shows a side (GBA px) with display style
 * `style` (port/gpu/port_wide_view.c asks, for the WIDE margins). */
void PortPc_WideMargins(int style, int* mx, int* my);
/* The whole scale a PIXEL PERFECT style draws at in this window; 0 when the layout fixes it. */
int PortPc_PixelPerfectScale(int style);
/* Presents as Screens_Present does, the game being `pixels` (w x h, 0xAABBGGRR): the GBA frame
 * with `mx` and `my` more a side, the frame where the software one would be. */
void Screens_PresentGame(const uint32_t* pixels, int w, int h, int mx, int my, const uint32_t* bottom);
void Screens_SetFullscreen(bool on);
bool Screens_Fullscreen(void);
/* Before Screens_Open: the main window's size in pixels (--window-size), whatever the layout. */
void Screens_SetWindowSize(int width, int height);
/* The options overlay (frontend_sdl.c): in the game-only layout, the UI over the game, dimmed,
 * at the largest whole scale the window holds; the mouse or a finger on it is the stylus. */
void Screens_SetOverlay(bool open);
/* Once each: a press (mouse or finger) in the bottom-right corner of the game-only window while
 * the overlay is shut, and one outside the UI while it is open. */
bool Screens_TakeCornerTap(void);
bool Screens_TakeOutsideTap(void);
#endif

/* What a window really shows: its whole picture as composed for the display
 * (scaled, both screens placed), read back from the renderer just before the
 * next present. window 0 is the main one (the TV on the Wii U), 1 the second
 * (the GamePad). Screens_TakeReadback hands over the pixels once they are
 * there (0xAABBGGRR words by value; free them); *pixels is NULL if the
 * renderer could not read them. Returns false while the frame is still due. */
void Screens_RequestReadback(int window);
bool Screens_TakeReadback(uint32_t** pixels, int* width, int* height);

#endif /* SCREENS_PC_H */
