/* See screens_pc.h. */
#include "screens_pc.h"

#include "port_bottom_ui.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#ifdef __WIIU__
#include <gx2/event.h>
#include "port_gpu_wiiu.h"
#endif
#ifdef PORT_PC_GL
#include <math.h>
#include "port_wide_view.h"
#endif

#define TOP_W 240
#define TOP_H 160
#define BOTTOM_W 320
#define BOTTOM_H 240

typedef struct {
    SDL_Window* window;
    SDL_Renderer* renderer;
    SDL_Texture* top;     /* NULL when this window does not show the game */
    SDL_Texture* bottom;  /* NULL when this window does not show the UI */
    SDL_Rect topRect, bottomRect; /* where each one is drawn, in window pixels */
#ifdef __WIIU__
    SDL_Texture* canvas; /* the GPU renderer's (Screens_GpuCanvas); the TV's window only */
    void* canvasImage;
    int canvasPitch;
#endif
#ifdef PORT_PC_GL
    SDL_Texture* wide; /* the GPU renderer's frame with its WIDE margins (Screens_PresentGame) */
    int wideW, wideH;
#endif
} ScreenWindow;

#ifdef __WIIU__
/* The GPU renderer's canvas: as big as port_gpu_wiiu.c's CANVAS_W x CANVAS_H. */
enum { CANVAS_TEX_W = 1024, CANVAS_TEX_H = 576 };
static unsigned sCanvasGeneration;
#endif

static ScreenWindow sMain, sSecond;
static ScreensLayout sLayout;
static int sScale;
#ifdef PORT_PC_GL
static bool sFullscreen;
static int sWindowW, sWindowH; /* --window-size: the main window's size, 0 for the layout's */
#endif

/* Stylus: the mouse button went down on the UI and is still held. */
static bool sTouchHeld, sTouchNew, sTouchReleased;
static int sTouchX, sTouchY;
#ifdef PORT_PC_GL
/* The options overlay (frontend_sdl.c): the UI over the game, in the game-only layout. A press
 * in the window's bottom-right corner while it is shut, or outside it while it is open, is the
 * frontend's to act on (Screens_TakeCornerTap, Screens_TakeOutsideTap). */
static bool sOverlay, sCornerTap, sOutsideTap;
#endif

static const char* const kLayoutNames[SCREENS_LAYOUT_COUNT] = {
    "stacked", "side by side", "two windows", "game only",
};

/* The canvas (in GBA pixels) a single window lays out for this layout. */
static void CanvasSize(ScreensLayout layout, int* w, int* h) {
    switch (layout) {
        case SCREENS_STACKED: *w = BOTTOM_W; *h = TOP_H + BOTTOM_H; break;
        case SCREENS_SIDE:    *w = TOP_W + BOTTOM_W; *h = BOTTOM_H; break;
        default:              *w = TOP_W; *h = TOP_H; break;
    }
}

static bool CreateWindow(ScreenWindow* sw, const char* title, int w, int h, Uint32 flags, bool withTop,
                         bool withBottom) {
    sw->window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
    if (!sw->window) goto fail;
    sw->renderer = SDL_CreateRenderer(sw->window, -1, 0);
    if (!sw->renderer) goto fail;
    /* Both buffers are 0xAABBGGRR words: ABGR8888 in SDL's packed-format terms. */
    if (withTop) {
        sw->top = SDL_CreateTexture(sw->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, TOP_W, TOP_H);
        if (!sw->top) goto fail;
#ifdef __WIIU__
        /* The canvas the GPU renderer draws into: SDL's Wii U textures are linear surfaces the
         * GPU can also draw into, and a lock hands over where it is (SDL_rtexture_wiiu.c). */
        sw->canvas = SDL_CreateTexture(sw->renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING,
                                       CANVAS_TEX_W, CANVAS_TEX_H);
        if (sw->canvas) {
            SDL_SetTextureBlendMode(sw->canvas, SDL_BLENDMODE_NONE);
            if (SDL_LockTexture(sw->canvas, NULL, &sw->canvasImage, &sw->canvasPitch) == 0) {
                SDL_UnlockTexture(sw->canvas);
                ++sCanvasGeneration;
            } else {
                SDL_DestroyTexture(sw->canvas);
                sw->canvas = NULL;
            }
        }
        if (!sw->canvas) fprintf(stderr, "[Screens] No GPU canvas: %s\n", SDL_GetError());
#endif
    }
    if (withBottom) {
        sw->bottom = SDL_CreateTexture(sw->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                       BOTTOM_W, BOTTOM_H);
        if (!sw->bottom) goto fail;
    }
    return true;
fail:
    fprintf(stderr, "[PC] Cannot create the window: %s\n", SDL_GetError());
    return false;
}

static void DestroyWindow(ScreenWindow* sw) {
#ifdef PORT_PC_GL
    if (sw->wide) SDL_DestroyTexture(sw->wide);
    sw->wide = NULL;
    sw->wideW = sw->wideH = 0;
#endif
#ifdef __WIIU__
    if (sw->canvas) SDL_DestroyTexture(sw->canvas);
    sw->canvas = NULL;
    sw->canvasImage = NULL;
#endif
    if (sw->top) SDL_DestroyTexture(sw->top);
    if (sw->bottom) SDL_DestroyTexture(sw->bottom);
    if (sw->renderer) SDL_DestroyRenderer(sw->renderer);
    if (sw->window) SDL_DestroyWindow(sw->window);
    sw->top = sw->bottom = NULL;
    sw->renderer = NULL;
    sw->window = NULL;
}

static bool CreateLayout(ScreensLayout layout) {
    int cw, ch;
    bool ok;
    sLayout = layout;
    CanvasSize(layout, &cw, &ch);
#ifdef __WIIU__
    /* The TV (1280x720) and the GamePad (854x480). Two windows: the game on
     * the TV, the UI on the GamePad; otherwise one window shown on both. */
    (void)cw;
    (void)ch;
    /* With two windows each present would swap and wait for the screen's
     * refresh, halving the frame rate: the TV's skips the swap, and the
     * GamePad's, presented after it (Screens_Present), swaps both. */
    ok = CreateWindow(&sMain, "Metroid: Zero Mission", 1280, 720,
                      layout == SCREENS_TWO_WINDOWS ? SDL_WINDOW_WIIU_TV_ONLY | SDL_WINDOW_WIIU_PREVENT_SWAP : 0,
                      true, layout == SCREENS_STACKED || layout == SCREENS_SIDE);
    if (ok && layout == SCREENS_TWO_WINDOWS)
        ok = CreateWindow(&sSecond, "Bottom screen", 854, 480, SDL_WINDOW_WIIU_GAMEPAD_ONLY, false, true);
#elif defined(__vita__)
    /* The Vita's one screen, 960x544: the canvas integer-scaled in it (PlaceRects). */
    (void)cw;
    (void)ch;
    ok = CreateWindow(&sMain, "Metroid: Zero Mission", 960, 544, 0, true,
                      layout == SCREENS_STACKED || layout == SCREENS_SIDE);
#else
    {
        Uint32 flags = SDL_WINDOW_RESIZABLE;
#ifdef PORT_PC_GL
        if (sFullscreen) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        if (sWindowW > 0 && sWindowH > 0) {
            cw = sWindowW;
            ch = sWindowH;
            sScale = 1;
        }
#endif
        ok = CreateWindow(&sMain, "Metroid: Zero Mission (PC reference build)", cw * sScale, ch * sScale, flags,
                          true, layout == SCREENS_STACKED || layout == SCREENS_SIDE);
    }
    if (ok && layout == SCREENS_TWO_WINDOWS) {
        ok = CreateWindow(&sSecond, "Bottom screen", BOTTOM_W * sScale, BOTTOM_H * sScale, SDL_WINDOW_RESIZABLE,
                          false, true);
        if (ok) {
            int x, y;
            SDL_GetWindowPosition(sMain.window, &x, &y);
            SDL_SetWindowPosition(sSecond.window, x + TOP_W * sScale + 16, y);
        }
    }
#endif
    printf("[PC] Screens: %s (F2 changes it)\n", kLayoutNames[layout]);
    fflush(stdout);
    return ok;
}

bool Screens_Open(int scale, ScreensLayout layout) {
    sScale = scale;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#ifdef __WIIU__
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0"); /* the touch screen arrives as SDL_FINGER* */
    /* Swap at the screen's refresh (GX2 swap interval 1). With 0 the console
     * flips to the new picture while the TV is still scanning out the old one,
     * which tears when the camera scrolls; Cemu does not show it. Only one
     * window swaps per frame (see CreateLayout), so this does not halve the
     * frame rate, and PaceFrame's 59.73 Hz stays below the TV's 60 Hz. */
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");
#elif defined(__vita__)
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");
#endif
    return CreateLayout(layout);
}

void Screens_Close(void) {
    DestroyWindow(&sSecond);
    DestroyWindow(&sMain);
}

bool Screens_IsOpen(void) { return sMain.window != NULL; }
ScreensLayout Screens_Layout(void) { return sLayout; }
bool Screens_ShowsBottom(void) { return sMain.window && sLayout != SCREENS_GAME_ONLY; }

void Screens_CycleLayout(void) {
    ScreensLayout next = (ScreensLayout)((sLayout + 1) % SCREENS_LAYOUT_COUNT);
    if (sTouchHeld) sTouchReleased = true;
    sTouchHeld = false;
    Screens_Close();
    CreateLayout(next);
    Port_BottomUI_MarkDirty();
}

#ifdef PORT_PC_GL
/* Where the game may draw in the main window (output pixels) and the size of a GBA pixel there,
 * for the display style `style` (PortWide_DisplayStyle). Stacked and side by side keep the
 * layout's integer scale: the game's row is the UI's width when stacked (320 GBA px: 40 more a
 * side in WIDE), just the frame side by side. The game alone in a window: PIXEL PERFECT is the
 * largest whole scale that fits (style 0), one less (3), two (4), three (5) or four less (6), down
 * to X1; SCALED and BLUR fill it.
 * The WIDE margins are what the area holds past the frame at that scale (PortPc_WideMargins). */
static void GameView(int style, SDL_Rect* area, float* scale, bool* smooth) {
    int ww = TOP_W, wh = TOP_H;
    *smooth = false;
    if (sMain.renderer) SDL_GetRendererOutputSize(sMain.renderer, &ww, &wh);
    if (sLayout == SCREENS_STACKED || sLayout == SCREENS_SIDE) {
        int cw, ch, s;
        CanvasSize(sLayout, &cw, &ch);
        s = ww / cw < wh / ch ? ww / cw : wh / ch;
        if (s < 1) s = 1;
        const int ox = (ww - cw * s) / 2, oy = (wh - ch * s) / 2;
        if (sLayout == SCREENS_STACKED) *area = (SDL_Rect){ ox, oy, BOTTOM_W * s, TOP_H * s };
        else *area = (SDL_Rect){ ox, oy + (BOTTOM_H - TOP_H) / 2 * s, TOP_W * s, TOP_H * s };
        *scale = (float)s;
        return;
    }
    *area = (SDL_Rect){ 0, 0, ww, wh };
    const float fit = (float)ww / TOP_W < (float)wh / TOP_H ? (float)ww / TOP_W : (float)wh / TOP_H;
    int n = (int)fit;
    if (n < 1) n = 1;
    switch (style) {
        case 0: *scale = (float)n; break;
        case 3: *scale = (float)(n > 1 ? n - 1 : 1); break;
        case 4: *scale = (float)(n > 2 ? n - 2 : 1); break;
        case 5: *scale = (float)(n > 3 ? n - 3 : 1); break;
        case 6: *scale = (float)(n > 4 ? n - 4 : 1); break;
        default:
            *scale = fit > 0.0f ? fit : 1.0f;
            *smooth = style == 2;
            break;
    }
}

void PortPc_WideMargins(int style, int* mx, int* my) {
    SDL_Rect area;
    float scale;
    bool smooth;
    GameView(style, &area, &scale, &smooth);
    *mx = (int)ceilf(((float)area.w / scale - (float)TOP_W) * 0.5f - 0.001f);
    *my = (int)ceilf(((float)area.h / scale - (float)TOP_H) * 0.5f - 0.001f);
    if (*mx < 0) *mx = 0;
    if (*my < 0) *my = 0;
    if (*mx > PORT_PC_WIDE_MAX_X) *mx = PORT_PC_WIDE_MAX_X;
    if (*my > PORT_PC_WIDE_MAX_Y) *my = PORT_PC_WIDE_MAX_Y;
}

int PortPc_PixelPerfectScale(int style) {
    SDL_Rect area;
    float scale;
    bool smooth;
    if (sLayout == SCREENS_STACKED || sLayout == SCREENS_SIDE) return 0;
    GameView(style, &area, &scale, &smooth);
    return (int)scale;
}

void Screens_SetFullscreen(bool on) {
    sFullscreen = on;
    if (sMain.window) SDL_SetWindowFullscreen(sMain.window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    Port_BottomUI_MarkDirty();
}

bool Screens_Fullscreen(void) { return sFullscreen; }

void Screens_SetWindowSize(int width, int height) {
    sWindowW = width;
    sWindowH = height;
}
#endif

/* Integer-scaled placement of the canvas inside the window, centred. */
static void PlaceRects(ScreenWindow* sw, bool second) {
    int ww, wh, cw, ch, scale, ox, oy;
    SDL_GetRendererOutputSize(sw->renderer, &ww, &wh);
    if (second) {
        cw = BOTTOM_W;
        ch = BOTTOM_H;
    } else {
        CanvasSize(sLayout, &cw, &ch);
    }
    scale = ww / cw < wh / ch ? ww / cw : wh / ch;
    if (scale < 1) scale = 1;
    ox = (ww - cw * scale) / 2;
    oy = (wh - ch * scale) / 2;
    if (second) {
        sw->bottomRect = (SDL_Rect){ ox, oy, BOTTOM_W * scale, BOTTOM_H * scale };
        return;
    }
    switch (sLayout) {
        case SCREENS_STACKED:
            sw->topRect = (SDL_Rect){ ox + (BOTTOM_W - TOP_W) / 2 * scale, oy, TOP_W * scale, TOP_H * scale };
            sw->bottomRect = (SDL_Rect){ ox, oy + TOP_H * scale, BOTTOM_W * scale, BOTTOM_H * scale };
            break;
        case SCREENS_SIDE:
            sw->topRect = (SDL_Rect){ ox, oy + (BOTTOM_H - TOP_H) / 2 * scale, TOP_W * scale, TOP_H * scale };
            sw->bottomRect = (SDL_Rect){ ox + TOP_W * scale, oy, BOTTOM_W * scale, BOTTOM_H * scale };
            break;
        default:
            sw->topRect = (SDL_Rect){ ox, oy, TOP_W * scale, TOP_H * scale };
#ifdef PORT_PC_GL
            /* The game alone in the window: where the display style puts it (GameView). */
            {
                SDL_Rect area;
                float fs;
                bool smooth;
                GameView(PortWide_DisplayStyle(), &area, &fs, &smooth);
                const int w = (int)(TOP_W * fs + 0.5f), h = (int)(TOP_H * fs + 0.5f);
                sw->topRect = (SDL_Rect){ area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h };
                /* The options overlay: the UI at the largest whole scale the window holds, centred. */
                sw->bottomRect = (SDL_Rect){ 0, 0, 0, 0 };
                if (sOverlay && sLayout == SCREENS_GAME_ONLY && sw->bottom) {
                    int k = ww / BOTTOM_W < wh / BOTTOM_H ? ww / BOTTOM_W : wh / BOTTOM_H;
                    if (k < 1) k = 1;
                    sw->bottomRect = (SDL_Rect){ (ww - BOTTOM_W * k) / 2, (wh - BOTTOM_H * k) / 2, BOTTOM_W * k, BOTTOM_H * k };
                }
            }
#endif
#ifdef __WIIU__
            /* The game alone on the TV: where the display style puts it, as the GPU frames. */
            {
                float bx, by, fs;
                bool smooth;
                PortGpuWiiu_FrameRect(&bx, &by, &fs, &smooth);
                sw->topRect = (SDL_Rect){ (int)bx, (int)by, (int)(TOP_W * fs + 0.5f), (int)(TOP_H * fs + 0.5f) };
            }
#endif
            break;
    }
}

/* Window pixels -> UI pixels; false when outside the UI. */
static bool ToBottom(Uint32 windowId, int wx, int wy, int* bx, int* by, bool clamp) {
    const ScreenWindow* sw = NULL;
    int ww, wh, lw, lh;
    float sx = 1.0f, sy = 1.0f;
    if (sMain.window && windowId == SDL_GetWindowID(sMain.window) && sMain.bottom) sw = &sMain;
    if (sSecond.window && windowId == SDL_GetWindowID(sSecond.window)) sw = &sSecond;
    if (!sw || sw->bottomRect.w == 0) return false;
    /* Mouse coordinates are in window points; the rects in output pixels. */
    SDL_GetWindowSize(sw->window, &lw, &lh);
    SDL_GetRendererOutputSize(sw->renderer, &ww, &wh);
    if (lw > 0 && lh > 0) {
        sx = (float)ww / (float)lw;
        sy = (float)wh / (float)lh;
    }
    *bx = (int)(((float)wx * sx - (float)sw->bottomRect.x) * BOTTOM_W / (float)sw->bottomRect.w);
    *by = (int)(((float)wy * sy - (float)sw->bottomRect.y) * BOTTOM_H / (float)sw->bottomRect.h);
    if (clamp) {
        if (*bx < 0) *bx = 0;
        if (*by < 0) *by = 0;
        if (*bx >= BOTTOM_W) *bx = BOTTOM_W - 1;
        if (*by >= BOTTOM_H) *by = BOTTOM_H - 1;
        return true;
    }
    return *bx >= 0 && *by >= 0 && *bx < BOTTOM_W && *by < BOTTOM_H;
}

#ifdef PORT_PC_GL
/* A press that missed the UI, in the main window's points: the overlay's corner or its outside. */
static void MissedPress(Uint32 windowId, int wx, int wy) {
    int lw, lh;
    if (!sMain.window || windowId != SDL_GetWindowID(sMain.window) || sLayout != SCREENS_GAME_ONLY) return;
    if (sOverlay) {
        sOutsideTap = true;
        return;
    }
    SDL_GetWindowSize(sMain.window, &lw, &lh);
    const int corner = lh / 8 > 48 ? lh / 8 : 48;
    if (wx >= lw - corner && wy >= lh - corner) sCornerTap = true;
}

bool Screens_TakeCornerTap(void) {
    const bool tap = sCornerTap;
    sCornerTap = false;
    return tap;
}

bool Screens_TakeOutsideTap(void) {
    const bool tap = sOutsideTap;
    sOutsideTap = false;
    return tap;
}

void Screens_SetOverlay(bool open) {
    sOverlay = open;
    sCornerTap = sOutsideTap = false;
    if (sTouchHeld) {
        sTouchHeld = false;
        sTouchReleased = true;
    }
    if (open && sMain.window && !sMain.bottom) {
        sMain.bottom = SDL_CreateTexture(sMain.renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                         BOTTOM_W, BOTTOM_H);
        if (!sMain.bottom) fprintf(stderr, "[Screens] No texture for the options: %s\n", SDL_GetError());
    }
    if (sMain.window) PlaceRects(&sMain, false);
}
#endif

static void PointerDown(Uint32 windowId, int wx, int wy) {
    int bx, by;
    if (ToBottom(windowId, wx, wy, &bx, &by, false)) {
        sTouchHeld = true;
        sTouchNew = true;
        sTouchX = bx;
        sTouchY = by;
        return;
    }
#ifdef PORT_PC_GL
    MissedPress(windowId, wx, wy);
#endif
}

static void PointerMove(Uint32 windowId, int wx, int wy) {
    int bx, by;
    if (sTouchHeld && ToBottom(windowId, wx, wy, &bx, &by, true)) {
        sTouchX = bx;
        sTouchY = by;
    }
}

static void PointerUp(void) {
    if (sTouchHeld) {
        sTouchHeld = false;
        sTouchReleased = true;
    }
}

bool Screens_HandleEvent(const void* event) {
    const SDL_Event* ev = (const SDL_Event*)event;
    int bx, by;
    (void)bx;
    (void)by;
    switch (ev->type) {
        case SDL_MOUSEBUTTONDOWN:
#ifdef PORT_PC_GL
            if (ev->button.which == SDL_TOUCH_MOUSEID) break; /* a finger: SDL_FINGERDOWN has it */
#endif
            if (ev->button.button == SDL_BUTTON_LEFT) PointerDown(ev->button.windowID, ev->button.x, ev->button.y);
            break;
        case SDL_MOUSEMOTION:
#ifdef PORT_PC_GL
            if (ev->motion.which == SDL_TOUCH_MOUSEID) break;
#endif
            PointerMove(ev->motion.windowID, ev->motion.x, ev->motion.y);
            break;
        case SDL_MOUSEBUTTONUP:
#ifdef PORT_PC_GL
            if (ev->button.which == SDL_TOUCH_MOUSEID) break;
#endif
            if (ev->button.button == SDL_BUTTON_LEFT) PointerUp();
            break;
#ifdef PORT_PC_GL
        /* A touch screen (a Steam Deck's): positions from 0 to 1 over the main window. */
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION: {
            int lw, lh;
            if (!sMain.window) break;
            SDL_GetWindowSize(sMain.window, &lw, &lh);
            const Uint32 id = SDL_GetWindowID(sMain.window);
            const int wx = (int)(ev->tfinger.x * (float)lw), wy = (int)(ev->tfinger.y * (float)lh);
            if (ev->type == SDL_FINGERDOWN) PointerDown(id, wx, wy);
            else PointerMove(id, wx, wy);
            break;
        }
        case SDL_FINGERUP:
            PointerUp();
            break;
#endif
#ifdef __WIIU__
        /* The GamePad's touch screen: positions from 0 to 1 over the GamePad,
         * which shows the UI's window (or the only one). */
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION: {
            const ScreenWindow* pad = sSecond.window ? &sSecond : &sMain;
            int lw, lh;
            bool down = ev->type == SDL_FINGERDOWN;
            if (!pad->window) break;
            SDL_GetWindowSize(pad->window, &lw, &lh);
            if (ToBottom(SDL_GetWindowID(pad->window), (int)(ev->tfinger.x * lw), (int)(ev->tfinger.y * lh), &bx,
                         &by, !down)) {
                if (down) {
                    sTouchHeld = true;
                    sTouchNew = true;
                }
                if (sTouchHeld) {
                    sTouchX = bx;
                    sTouchY = by;
                }
            }
            break;
        }
        case SDL_FINGERUP:
            if (sTouchHeld) {
                sTouchHeld = false;
                sTouchReleased = true;
            }
            break;
#endif
        case SDL_WINDOWEVENT:
            if (ev->window.event == SDL_WINDOWEVENT_CLOSE) return true;
            if (ev->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) Port_BottomUI_MarkDirty();
            break;
        default:
            break;
    }
    return false;
}

void Screens_PumpTouch(void) {
    if (sTouchHeld) {
        Port_BottomUI_HandleTouchDrag(sTouchX, sTouchY, sTouchNew);
        sTouchNew = false;
    } else if (sTouchReleased) {
        Port_BottomUI_TouchReleased();
    }
    sTouchReleased = false;
}

/* Screens_RequestReadback: which window, and the pixels once read. */
static int sReadbackWindow = -1;
static bool sReadbackDone;
static uint32_t* sReadbackPixels;
static int sReadbackW, sReadbackH;

void Screens_RequestReadback(int window) {
    free(sReadbackPixels);
    sReadbackPixels = NULL;
    sReadbackDone = false;
    sReadbackWindow = window;
}

bool Screens_TakeReadback(uint32_t** pixels, int* width, int* height) {
    if (!sReadbackDone) return false;
    *pixels = sReadbackPixels;
    *width = sReadbackW;
    *height = sReadbackH;
    sReadbackPixels = NULL;
    sReadbackDone = false;
    return true;
}

static void Readback(ScreenWindow* sw) {
    int w = 0, h = 0;
    uint32_t* px = NULL;
    if (SDL_GetRendererOutputSize(sw->renderer, &w, &h) == 0 && w > 0 && h > 0) {
#ifdef __WIIU__
        /* The draws are still queued for the GPU: send them and wait until it has
         * drawn them, or the read sees the target before this frame. */
        SDL_RenderFlush(sw->renderer);
        GX2DrawDone();
#endif
        px = (uint32_t*)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (px && SDL_RenderReadPixels(sw->renderer, NULL, SDL_PIXELFORMAT_ABGR8888, px, w * (int)sizeof(uint32_t)) != 0) {
            fprintf(stderr, "[Screens] Cannot read the picture back: %s\n", SDL_GetError());
            free(px);
            px = NULL;
        }
    }
    sReadbackPixels = px;
    sReadbackW = w;
    sReadbackH = h;
    sReadbackDone = true;
    sReadbackWindow = -1;
}

#ifdef PORT_PC_GL
static bool Screens_GameSmooth(void) {
    SDL_Rect area;
    float scale;
    bool smooth;
    GameView(PortWide_DisplayStyle(), &area, &scale, &smooth);
    return smooth;
}
#endif

/* The UI, where the layout puts it; the options overlay dims the game under it. */
static void DrawBottom(ScreenWindow* sw, const uint32_t* bottom) {
    if (!sw->bottom || !bottom || sw->bottomRect.w == 0) return;
#ifdef PORT_PC_GL
    if (sOverlay && sw == &sMain && sLayout == SCREENS_GAME_ONLY) {
        SDL_SetRenderDrawBlendMode(sw->renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sw->renderer, 0, 0, 0, 160);
        SDL_RenderFillRect(sw->renderer, NULL);
        SDL_SetRenderDrawBlendMode(sw->renderer, SDL_BLENDMODE_NONE);
    }
#endif
    SDL_UpdateTexture(sw->bottom, NULL, bottom, BOTTOM_W * (int)sizeof(uint32_t));
    SDL_RenderCopy(sw->renderer, sw->bottom, NULL, &sw->bottomRect);
}

#ifdef PORT_PC_RA
/* A RetroAchievements unlock (port_retroachievements_3ds.c), over what the
 * window shows, at the window's whole scale of the 3DS's bottom-screen size: the box takes the
 * share of the width it has on the Vita. Its rects come through Screens_FillOverlayRect. */
static SDL_Renderer* sOverlayRenderer;

void Screens_FillOverlayRect(float x, float y, float w, float h, uint32_t color) {
    const SDL_FRect rect = { x, y, w, h };
    if (!sOverlayRenderer) return;
    SDL_SetRenderDrawColor(sOverlayRenderer, (Uint8)color, (Uint8)(color >> 8), (Uint8)(color >> 16), (Uint8)(color >> 24));
    SDL_RenderFillRectF(sOverlayRenderer, &rect);
}

static void DrawToast(ScreenWindow* sw) {
    extern bool Port_RA_ToastActive(void);
    extern void Port_RA_RenderToastOverlayPc(float screenW, float scale);
    extern bool Port_RA_GetNotifyOnTopScreen(void);
    int w = 0, h = 0, scale;
    /* With two screens the player chooses where (NOTIFY SCREEN). */
    const bool onSecond = sSecond.window && !PortUi_SingleScreen() && !Port_RA_GetNotifyOnTopScreen();
    if (sw != (onSecond ? &sSecond : &sMain) || !Port_RA_ToastActive()) return;
    if (SDL_GetRendererOutputSize(sw->renderer, &w, &h) != 0 || w <= 0) return;
    scale = w / 320;
    if (scale < 1) scale = 1;
    sOverlayRenderer = sw->renderer;
    SDL_SetRenderDrawBlendMode(sw->renderer, SDL_BLENDMODE_BLEND);
    Port_RA_RenderToastOverlayPc((float)w, (float)scale);
    SDL_SetRenderDrawBlendMode(sw->renderer, SDL_BLENDMODE_NONE);
    sOverlayRenderer = NULL;
}
#else
static void DrawToast(ScreenWindow* sw) { (void)sw; }
#endif

static void PresentWindow(ScreenWindow* sw, bool second, const uint32_t* top, const uint32_t* bottom) {
    if (!sw->window) return;
    PlaceRects(sw, second);
    SDL_SetRenderDrawColor(sw->renderer, 0, 0, 0, 255);
    SDL_RenderClear(sw->renderer);
    if (sw->top && top) {
#ifdef __WIIU__
        {
            float bx, by, fs;
            bool smooth;
            PortGpuWiiu_FrameRect(&bx, &by, &fs, &smooth);
            SDL_SetTextureScaleMode(sw->top, smooth && !second ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        }
#endif
#ifdef PORT_PC_GL
        SDL_SetTextureScaleMode(sw->top, !second && Screens_GameSmooth() ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
#endif
        SDL_UpdateTexture(sw->top, NULL, top, TOP_W * (int)sizeof(uint32_t));
        SDL_RenderCopy(sw->renderer, sw->top, NULL, &sw->topRect);
    }
    DrawBottom(sw, bottom);
    DrawToast(sw);
    if (sReadbackWindow == (second ? 1 : 0)) Readback(sw);
    SDL_RenderPresent(sw->renderer);
}

void Screens_Present(const uint32_t* top, const uint32_t* bottom) {
    PresentWindow(&sMain, false, top, bottom);
    PresentWindow(&sSecond, true, top, bottom);
}

#ifdef __WIIU__
bool Screens_GpuCanvas(void** image, int* width, int* height, int* pitchBytes, unsigned* generation) {
    if (!sMain.canvas || !sMain.canvasImage) return false;
    *image = sMain.canvasImage;
    *width = CANVAS_TEX_W;
    *height = CANVAS_TEX_H;
    *pitchBytes = sMain.canvasPitch;
    *generation = sCanvasGeneration;
    return true;
}

void Screens_PresentCanvas(const float src[4], const float dst[4], const float frame[4], bool smooth,
                           const uint32_t* bottom) {
    ScreenWindow* sw = &sMain;
    if (!sw->window || !sw->canvas) {
        Screens_Present(NULL, bottom);
        return;
    }
    PlaceRects(sw, false);
    SDL_SetRenderDrawColor(sw->renderer, 0, 0, 0, 255);
    SDL_RenderClear(sw->renderer);
    SDL_Rect s;
    SDL_FRect d;
    if (sLayout == SCREENS_TWO_WINDOWS || sLayout == SCREENS_GAME_ONLY) {
        s = (SDL_Rect){ (int)src[0], (int)src[1], (int)src[2], (int)src[3] };
        d = (SDL_FRect){ dst[0], dst[1], dst[2], dst[3] };
    } else {
        s = (SDL_Rect){ (int)frame[0], (int)frame[1], (int)frame[2], (int)frame[3] };
        d = (SDL_FRect){ (float)sw->topRect.x, (float)sw->topRect.y, (float)sw->topRect.w, (float)sw->topRect.h };
        smooth = false;
    }
    SDL_SetTextureScaleMode(sw->canvas, smooth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    SDL_RenderCopyF(sw->renderer, sw->canvas, &s, &d);
    if (sw->bottom && bottom) {
        SDL_UpdateTexture(sw->bottom, NULL, bottom, BOTTOM_W * (int)sizeof(uint32_t));
        SDL_RenderCopy(sw->renderer, sw->bottom, NULL, &sw->bottomRect);
    }
    DrawToast(sw);
    if (sReadbackWindow == 0) Readback(sw);
    SDL_RenderPresent(sw->renderer);
    PresentWindow(&sSecond, true, NULL, bottom);
}
#endif

#ifdef PORT_PC_GL
void Screens_PresentGame(const uint32_t* pixels, int w, int h, int mx, int my, const uint32_t* bottom) {
    ScreenWindow* sw = &sMain;
    if (!sw->window || !sw->top) {
        Screens_Present(NULL, bottom);
        return;
    }
    PlaceRects(sw, false);
    SDL_SetRenderDrawColor(sw->renderer, 0, 0, 0, 255);
    SDL_RenderClear(sw->renderer);
    if (!sw->wide || sw->wideW != w || sw->wideH != h) {
        if (sw->wide) SDL_DestroyTexture(sw->wide);
        sw->wide = SDL_CreateTexture(sw->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        sw->wideW = sw->wide ? w : 0;
        sw->wideH = sw->wide ? h : 0;
        if (sw->wide) SDL_SetTextureBlendMode(sw->wide, SDL_BLENDMODE_NONE);
    }
    if (sw->wide) {
        SDL_Rect area;
        float scale;
        bool smooth;
        GameView(PortWide_DisplayStyle(), &area, &scale, &smooth);
        const float s = (float)sw->topRect.w / (float)TOP_W;
        const SDL_FRect dst = { (float)sw->topRect.x - (float)mx * s, (float)sw->topRect.y - (float)my * s, (float)w * s,
                                (float)h * s };
        SDL_SetTextureScaleMode(sw->wide, smooth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        SDL_UpdateTexture(sw->wide, NULL, pixels, w * (int)sizeof(uint32_t));
        SDL_RenderSetClipRect(sw->renderer, &area);
        SDL_RenderCopyF(sw->renderer, sw->wide, NULL, &dst);
        SDL_RenderSetClipRect(sw->renderer, NULL);
    }
    DrawBottom(sw, bottom);
    DrawToast(sw);
    if (sReadbackWindow == 0) Readback(sw);
    SDL_RenderPresent(sw->renderer);
    PresentWindow(&sSecond, true, NULL, bottom);
}
#endif
