/* frontend_pc.h on the PS Vita (docs/gpu-renderer-common.md, step 6): the
 * screen through SceGxm (vita_gxm.c), the buttons through sceCtrl. SDL is only
 * the sound here (audio_pc.c).
 *
 * A frame comes either from the software PPU (a 240x160 picture, drawn scaled)
 * or from the GPU renderer (top == NULL in Frontend_PresentAndPace: the frame
 * was collected, port_gpu_vita.c draws it). Both put the GBA frame on the same
 * rectangle (PortGpuVita_FrameRect), so switching between them moves nothing.
 *
 * Buttons: the accept button (Circle or Cross, the system's choice until OPTIONS >
 * CONTROLS > CONFIRM changes it) is A, the other B, the rest through the player's
 * mapping (port/port_input.c); the left stick is the d-pad. Two combos (not passed to
 * the game): L+R+SELECT switches between the GPU renderer and the software PPU,
 * L+R+START between ORIGINAL and WIDE.
 *
 * The options: a tap in the bottom-right corner of the touch screen opens the
 * 3DS's bottom-screen UI (port/ui, 320x240) over the game, twice the size, on
 * its OPTIONS tab the first time; the game waits meanwhile (Frontend_HoldsGame).
 * It works by touch or by buttons (Port_BottomUI_Nav*): the d-pad or the stick
 * moves the focus, the accept button presses, L and R change tab, the other one goes back (the
 * screen's CLOSE / BACK, or closes the overlay), START closes it; on the map,
 * which has no controls, the d-pad scrolls. A tap outside it closes it too.
 * The pace is the display's:
 * the display queue waits for the vertical blank (60 Hz; the GBA runs 59.73). */
#include "frontend_pc.h"

#include "types.h" /* before the system headers, as in frontend_sdl.c: it defines the limits */
#include "gba.h"

#include "vita_gxm.h"
#include "port_input.h"
#include "port_gpu_vita.h"
#include "port_gpu_renderer.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "port_bottom_ui.h"
#include "port_updater_3ds.h"
extern void Port_RA_RenderToastOverlayVita(void); /* port_retroachievements_3ds.c */

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/ime_dialog.h>
#include <psp2/common_dialog.h>

#include <stdio.h>
#include <string.h>

static bool sOpen;
static SceCtrlData sPad;
static unsigned sComboHeld; /* the combo buttons already acted on, until released */

extern void Port_Config_Cycle3DSAspectRatio(void);
extern int Port_Config_GetCstickMode(void);
extern void Port_Config_Save(void);
extern void PortServicesPc_LoadConfig(void); /* port_services_pc.c */
extern bool PortServicesPc_ConfirmCross(void);  /* Cross accepts, Circle goes back (OPTIONS > CONTROLS) */
#define VITA_ACCEPT (PortServicesPc_ConfirmCross() ? SCE_CTRL_CROSS : SCE_CTRL_CIRCLE)
#define VITA_BACK (PortServicesPc_ConfirmCross() ? SCE_CTRL_CIRCLE : SCE_CTRL_CROSS)

/* The options overlay: the 320x240 UI at twice its size, centred. */
enum {
    OVERLAY_SCALE = 2,
    OVERLAY_W = 320 * OVERLAY_SCALE,
    OVERLAY_H = 240 * OVERLAY_SCALE,
    OVERLAY_X = (VITA_GXM_DISPLAY_W - OVERLAY_W) / 2,
    OVERLAY_Y = (VITA_GXM_DISPLAY_H - OVERLAY_H) / 2,
    CORNER = 96, /* the corner that opens it, in screen pixels */
};
static bool sOverlayOpen, sLayoutChanged;
static bool sTouchDown;          /* a finger on the front panel */
static bool sTouchIgnored;       /* that press opens or closes the overlay: not the UI's */
static bool sTouchNew, sTouchReleased;
static int sTouchX, sTouchY;     /* in the UI's 320x240 */
static unsigned sSwallowed;      /* buttons held when the overlay closed, kept from the game until released */
static unsigned sNavPrev;        /* the buttons of the last poll, while the overlay is open */
static int sNavRepeat;           /* frames until a held direction moves the focus again */
static bool sVirtDown, sVirtNew, sVirtReleased; /* the touch Circle or the map scroll makes */
static float sVirtX, sVirtY;

static void OpenOverlay(void) {
    sOverlayOpen = true;
    sLayoutChanged = true;
}

static void CloseOverlay(unsigned heldButtons) {
    sOverlayOpen = false;
    Port_Config_Save(); /* the tab it was on, and anything the UI did not save itself */
    sSwallowed = heldButtons;
    if (sVirtDown) Port_BottomUI_TouchReleased();
    sVirtDown = sVirtNew = sVirtReleased = false;
}

/* The overlay's buttons (see the top of the file). */
static void NavButtons(unsigned buttons) {
    unsigned dir = buttons & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT);
    if (sPad.lx < 128 - 64) dir |= SCE_CTRL_LEFT;
    if (sPad.lx > 128 + 64) dir |= SCE_CTRL_RIGHT;
    if (sPad.ly < 128 - 64) dir |= SCE_CTRL_UP;
    if (sPad.ly > 128 + 64) dir |= SCE_CTRL_DOWN;
    const unsigned fresh = buttons & ~sNavPrev;
    sNavPrev = buttons;
    int fx, fy;
    const bool haveControls = Port_BottomUI_NavFocus(&fx, &fy);

    if (fresh & SCE_CTRL_START) {
        CloseOverlay(buttons);
        return;
    }
    if (fresh & VITA_BACK) {
        if (!Port_BottomUI_NavBack()) CloseOverlay(buttons);
        return;
    }
    if (fresh & SCE_CTRL_LTRIGGER) Port_BottomUI_NavTab(-1);
    if (fresh & SCE_CTRL_RTRIGGER) Port_BottomUI_NavTab(+1);

    if (!haveControls && Port_BottomUI_GetTab() == BOTTOM_TAB_MAP) {
        /* The map: a held direction drags it, as a finger would the other way. */
        if (dir) {
            if (!sVirtDown) {
                sVirtDown = sVirtNew = true;
                sVirtX = 160.0f;
                sVirtY = 130.0f;
            }
            sVirtX -= (dir & SCE_CTRL_RIGHT) ? 3.0f : (dir & SCE_CTRL_LEFT) ? -3.0f : 0.0f;
            sVirtY -= (dir & SCE_CTRL_DOWN) ? 3.0f : (dir & SCE_CTRL_UP) ? -3.0f : 0.0f;
        } else if (sVirtDown) {
            sVirtDown = false;
            sVirtReleased = true;
        }
        return;
    }

    if (dir) {
        if (sNavRepeat <= 0) {
            Port_BottomUI_NavMove((dir & SCE_CTRL_RIGHT) ? 1 : (dir & SCE_CTRL_LEFT) ? -1 : 0,
                                  (dir & SCE_CTRL_DOWN) ? 1 : (dir & SCE_CTRL_UP) ? -1 : 0);
            sNavRepeat = (sNavRepeat < 0) ? 6 : 18; /* a first step, then a pause, then steady */
        } else {
            --sNavRepeat;
            if (sNavRepeat == 0) sNavRepeat = -1;
        }
    } else {
        sNavRepeat = 0;
    }

    /* The accept button: a finger on the focused control while it is held. */
    if ((buttons & VITA_ACCEPT) && haveControls) {
        if (!sVirtDown) {
            sVirtDown = sVirtNew = true;
            sVirtX = (float)fx;
            sVirtY = (float)fy;
        }
    } else if (sVirtDown) {
        sVirtDown = false;
        sVirtReleased = true;
    }
}

/* The front panel: 1920x1088 for the 960x544 screen. */
static void PollTouch(unsigned buttons) {
    SceTouchData t;
    const bool down = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) >= 0 && t.reportNum > 0;
    const int x = down ? t.report[0].x / 2 : 0, y = down ? t.report[0].y / 2 : 0;
    const bool inOverlay = x >= OVERLAY_X && x < OVERLAY_X + OVERLAY_W && y >= OVERLAY_Y && y < OVERLAY_Y + OVERLAY_H;
    if (down && !sTouchDown) { /* a new press */
        sTouchIgnored = false;
        if (!sOverlayOpen) {
            sTouchIgnored = true;
            if (x >= VITA_GXM_DISPLAY_W - CORNER && y >= VITA_GXM_DISPLAY_H - CORNER) OpenOverlay();
        } else if (!inOverlay) {
        Port_BottomUI_NavHide();
            sTouchIgnored = true;
            CloseOverlay(buttons);
        } else {
            sTouchNew = true;
            Port_BottomUI_NavHide();
        }
    }
    if (down && !sTouchIgnored && sOverlayOpen) {
        sTouchX = (x - OVERLAY_X) / OVERLAY_SCALE;
        sTouchY = (y - OVERLAY_Y) / OVERLAY_SCALE;
        if (sTouchX < 0) sTouchX = 0;
        if (sTouchX > 319) sTouchX = 319;
        if (sTouchY < 0) sTouchY = 0;
        if (sTouchY > 239) sTouchY = 239;
    }
    if (!down && sTouchDown && !sTouchIgnored) sTouchReleased = true;
    sTouchDown = down;
}

bool Frontend_Open(int scale, int layout) {
    (void)scale;
    (void)layout;
    SDL_SetMainReady();
    if (!VitaGxm_Init()) {
        fprintf(stderr, "[VITA] The GPU did not start\n");
        return false;
    }
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    Port_BottomUI_SetTab(BOTTOM_TAB_OPTIONS); /* the first time; mzm-vita.ini keeps the last one */
    PortServicesPc_LoadConfig();
    {
        /* states/, update/, debug/ under ux0:data/mzm (port/port_paths.h). */
        extern int Port_Paths_Ensure(void);
        Port_Paths_Ensure();
    }
    /* The GPU renderer: frames it can draw go through it, the rest through the PPU. */
    if (Port_GpuRenderer_Init()) Port_GpuRenderer_SetActive(true);
    else fprintf(stderr, "[VITA] The GPU renderer did not start; every frame comes from the PPU\n");
    sOpen = true;
    return true;
}

void Frontend_Close(void) {
    if (!sOpen) return;
    Port_GpuRenderer_Shutdown();
    VitaGxm_Shutdown();
    sOpen = false;
}

uint16_t Frontend_Poll(bool* quit) {
    /* The remappable buttons by slot (port/port_input.h): the 3DS's, by position, except that A
     * and B are the accept and back buttons the player chose (Circle and Cross either way). */
    const unsigned kSlotButtons[PORT_INPUT_SLOTS] = {
        VITA_ACCEPT, VITA_BACK, SCE_CTRL_TRIANGLE, SCE_CTRL_SQUARE, SCE_CTRL_LTRIGGER,
        SCE_CTRL_RTRIGGER, 0, 0, SCE_CTRL_START, SCE_CTRL_SELECT,
    };
    static uint32_t sPrevSlots;
    const int kDeadZone = 48; /* of 128 */
    uint16_t keys = 0;
    (void)quit;
    if (!sOpen) return 0;
    if (sceCtrlPeekBufferPositive(0, &sPad, 1) < 0) return 0;
    unsigned buttons = sPad.buttons;
    {
        /* The updater's questions (a new version, restart now?) are drawn in the overlay:
         * it opens by itself when one comes up. Once: closing it leaves the question there. */
        static UpdaterPrompt sPrevPrompt = UPDATER_PROMPT_NONE;
        const UpdaterPrompt prompt = Port_Updater_GetPrompt();
        if (prompt != sPrevPrompt && prompt != UPDATER_PROMPT_NONE && !sOverlayOpen) OpenOverlay();
        sPrevPrompt = prompt;
        /* The same for the one-time question about the WIDE view's generated art (WIDE or
         * WIDE + AI), the first time WIDE is on. */
        extern bool Port_Config_WideAiQuestionDue(void);
        static bool sPrevWideAiDue;
        const bool wideAiDue = Port_Config_WideAiQuestionDue();
        if (wideAiDue && !sPrevWideAiDue && !sOverlayOpen) OpenOverlay();
        sPrevWideAiDue = wideAiDue;
    }
    PollTouch(buttons);
    if (Port_BottomUI_TakeCloseRequest() && sOverlayOpen) CloseOverlay(buttons); /* RESTART GAME */
    if (sOverlayOpen) NavButtons(buttons);
    else sNavPrev = buttons;
    sSwallowed &= buttons;
    if (sOverlayOpen) return 0;
    buttons &= ~sSwallowed;
    if ((buttons & SCE_CTRL_LTRIGGER) && (buttons & SCE_CTRL_RTRIGGER)) {
        const unsigned fresh = buttons & ~sComboHeld;
        if (fresh & SCE_CTRL_SELECT) {
            Port_GpuRenderer_SetActive(!Port_GpuRenderer_IsActive());
            fprintf(stderr, "[VITA] GPU renderer %s\n", Port_GpuRenderer_IsActive() ? "on" : "off");
        }
        if (fresh & SCE_CTRL_START) {
            Port_Config_Cycle3DSAspectRatio();
            Port_Config_Save();
            fprintf(stderr, "[VITA] aspect cycled\n");
        }
        sComboHeld |= buttons & (SCE_CTRL_SELECT | SCE_CTRL_START);
        buttons &= ~(unsigned)(SCE_CTRL_SELECT | SCE_CTRL_START);
    }
    sComboHeld &= sPad.buttons;

    /* The directions: the d-pad and the left stick, always movement. */
    if (buttons & SCE_CTRL_RIGHT) keys |= KEY_RIGHT;
    if (buttons & SCE_CTRL_LEFT) keys |= KEY_LEFT;
    if (buttons & SCE_CTRL_UP) keys |= KEY_UP;
    if (buttons & SCE_CTRL_DOWN) keys |= KEY_DOWN;
    if ((int)sPad.lx < 128 - kDeadZone) keys |= KEY_LEFT;
    if ((int)sPad.lx > 128 + kDeadZone) keys |= KEY_RIGHT;
    if ((int)sPad.ly < 128 - kDeadZone) keys |= KEY_UP;
    if ((int)sPad.ly > 128 + kDeadZone) keys |= KEY_DOWN;
    /* The right stick, as the 3DS's C-stick (OPTIONS > CONTROLS): 1 aims (up / down), 2 moves
     * (left / right), 3 does both. */
    {
        const int mode = Port_Config_GetCstickMode();
        if (mode & 2) {
            if ((int)sPad.rx < 128 - kDeadZone) keys |= KEY_LEFT;
            if ((int)sPad.rx > 128 + kDeadZone) keys |= KEY_RIGHT;
        }
        if (mode & 1) {
            if ((int)sPad.ry < 128 - kDeadZone) keys |= KEY_UP;
            if ((int)sPad.ry > 128 + kDeadZone) keys |= KEY_DOWN;
        }
    }
    /* The rest through the player's mapping and the assists (port/port_input.c). */
    uint32_t slots = 0;
    for (int i = 0; i < PORT_INPUT_SLOTS; ++i)
        if (kSlotButtons[i] && (buttons & kSlotButtons[i])) slots |= 1u << i;
    keys = PortInput_ApplyMapping(keys, slots, slots & ~sPrevSlots);
    sPrevSlots = slots;
    return keys;
}

bool Frontend_DebugComboHeld(void) { return false; }
bool Frontend_TakeLayoutChanged(void) {
    const bool changed = sLayoutChanged;
    sLayoutChanged = false;
    return changed;
}

bool Frontend_ShowsBottom(void) { return sOverlayOpen; }
bool Frontend_HoldsGame(void) { return sOverlayOpen; }

void Frontend_PumpTouch(void) {
    if (!sOverlayOpen) {
        sTouchNew = sTouchReleased = false;
        return;
    }
    if (sTouchDown && !sTouchIgnored) {
        Port_BottomUI_HandleTouchDrag(sTouchX, sTouchY, sTouchNew);
        sTouchNew = false;
    } else if (sTouchReleased) {
        Port_BottomUI_TouchReleased();
    } else if (sVirtDown) {
        Port_BottomUI_HandleTouchDrag((int)sVirtX, (int)sVirtY, sVirtNew);
        sVirtNew = false;
    } else if (sVirtReleased) {
        Port_BottomUI_TouchReleased();
    }
    sTouchReleased = sVirtReleased = false;
}

/* Every 300 frames, to the log: how long they took and how many the GPU drew. */
static void LogPace(bool gpu) {
    static unsigned sFrames, sGpuFrames;
    static SceUInt64 sStart;
    const SceUInt64 now = sceKernelGetProcessTimeWide();
    if (sFrames == 0) sStart = now;
    ++sFrames;
    if (gpu) ++sGpuFrames;
    if (sFrames == 301) {
        const double ms = (double)(now - sStart) / 1000.0;
        fprintf(stderr, "[VITA] 300 frames in %.0f ms (%.1f fps), %u by the GPU\n", ms, 300000.0 / ms, sGpuFrames);
        extern void PortGpuVita_PerfReport(unsigned frames);
        PortGpuVita_PerfReport(sGpuFrames);
        sFrames = 0;
        sGpuFrames = 0;
    }
}

/* OPTIONS > DISPLAY > SHOW FPS, as on the 3DS (PlatformGpu3DS_DrawFpsOverlay): a dim box in the
 * chosen corner with the game's rate (green from 59, yellow from 50, red below), L the game
 * logic's ms per frame and D the renderer's CPU ms per frame (collecting and submitting), each
 * averaged over a second. The Vita draws every game frame, so the rate is also the screen's. */
static SceUInt64 sLogicStart, sLogicUs, sDrawUs;
static unsigned sOverlayFrames;
static float sOverlayFps, sOverlayLogicMs, sOverlayDrawMs;
static SceUInt64 sOverlayWindowStart;

void Frontend_Vita_LogicEnd(void) {
    if (sLogicStart) sLogicUs += sceKernelGetProcessTimeWide() - sLogicStart;
}

void Frontend_Vita_AddDrawUs(unsigned long long us) { sDrawUs += us; }

/* The frame rate the FPS overlay shows, for the DEBUG page too. Kept up to date even with the
 * overlay off (Frontend_PresentAndPace calls OverlayAccumulate every frame). */
float Frontend_Vita_Fps(void) { return sOverlayFps; }

static void OverlayAccumulate(void) {
    const SceUInt64 now = sceKernelGetProcessTimeWide();
    ++sOverlayFrames;
    if (sOverlayWindowStart == 0) sOverlayWindowStart = now;
    const SceUInt64 elapsed = now - sOverlayWindowStart;
    if (elapsed < 1000000u) return;
    sOverlayFps = (float)((double)sOverlayFrames * 1000000.0 / (double)elapsed);
    sOverlayLogicMs = (float)((double)sLogicUs / 1000.0 / sOverlayFrames);
    sOverlayDrawMs = (float)((double)sDrawUs / 1000.0 / sOverlayFrames);
    sOverlayFrames = 0;
    sLogicUs = sDrawUs = 0;
    sOverlayWindowStart = now;
}

/* The 5x7 glyphs the numbers need (the 3DS's StatusGlyph, cut down). */
static const uint8_t* FpsGlyph(char c) {
    static const uint8_t digits[10][7] = {
        { 14, 17, 19, 21, 25, 17, 14 }, { 4, 12, 4, 4, 4, 4, 14 },  { 14, 17, 1, 2, 4, 8, 31 },
        { 30, 1, 1, 14, 1, 1, 30 },     { 2, 6, 10, 18, 31, 2, 2 }, { 31, 16, 16, 30, 1, 1, 30 },
        { 14, 16, 16, 30, 17, 17, 14 }, { 31, 1, 2, 4, 8, 8, 8 },   { 14, 17, 17, 14, 17, 17, 14 },
        { 14, 17, 17, 15, 1, 1, 14 },
    };
    static const uint8_t dot[7] = { 0, 0, 0, 0, 0, 12, 12 };
    static const uint8_t letterL[7] = { 16, 16, 16, 16, 16, 16, 31 };
    static const uint8_t letterD[7] = { 30, 17, 17, 17, 17, 17, 30 };
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c == '.') return dot;
    if (c == 'L') return letterL;
    if (c == 'D') return letterD;
    return NULL;
}

static void DrawFpsOverlay(void) {
    extern int Port_Config_GetFpsPosition(void);
    const int pos = Port_Config_GetFpsPosition();
    if (pos == 0) return;
    enum { SCALE = 2, PITCH = 10 * SCALE, MARGIN = 4, LINES = 3 };
    char line[LINES][12];
    snprintf(line[0], sizeof(line[0]), "%.1f", sOverlayFps);
    snprintf(line[1], sizeof(line[1]), "L%.1f", sOverlayLogicMs);
    snprintf(line[2], sizeof(line[2]), "D%.1f", sOverlayDrawMs);
    int chars = 0;
    for (int i = 0; i < LINES; ++i) {
        const int n = (int)strlen(line[i]);
        if (n > chars) chars = n;
    }
    const float w = (float)((chars * 6 + 3) * SCALE), h = (float)(LINES * PITCH + 2 * SCALE);
    /* 1 = BOTTOM-LEFT, 2 = BOTTOM-RIGHT, 3 = TOP-LEFT, 4 = TOP-RIGHT */
    const bool right = pos == 2 || pos == 4, bottom = pos == 1 || pos == 2;
    const float x0 = right ? (float)VITA_GXM_DISPLAY_W - MARGIN - w : (float)MARGIN;
    const float y0 = bottom ? (float)VITA_GXM_DISPLAY_H - MARGIN - h : (float)MARGIN;
    static const float kBox[4] = { 0.0f, 0.0f, 0.0f, 150.0f / 255.0f };
    static const float kGreen[4] = { 110 / 255.0f, 220 / 255.0f, 130 / 255.0f, 1.0f };
    static const float kYellow[4] = { 240 / 255.0f, 200 / 255.0f, 80 / 255.0f, 1.0f };
    static const float kRed[4] = { 240 / 255.0f, 100 / 255.0f, 100 / 255.0f, 1.0f };
    static const float kWhite[4] = { 230 / 255.0f, 232 / 255.0f, 240 / 255.0f, 1.0f };
    VitaGxm_ClipNone();
    VitaGxm_FillRect(x0, y0, w, h, kBox);
    for (int i = 0; i < LINES; ++i) {
        const float* color = i > 0 ? kWhite : sOverlayFps >= 59.0f ? kGreen : sOverlayFps >= 50.0f ? kYellow : kRed;
        float x = x0 + 2 * SCALE;
        const float y = y0 + 2 * SCALE + (float)(i * PITCH);
        for (const char* t = line[i]; *t; ++t, x += 6 * SCALE) {
            const uint8_t* glyph = FpsGlyph(*t);
            if (!glyph) continue;
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5;) {
                    if (!(glyph[row] & (1u << (4 - col)))) {
                        ++col;
                        continue;
                    }
                    int end = col + 1;
                    while (end < 5 && (glyph[row] & (1u << (4 - end)))) ++end;
                    VitaGxm_FillRect(x + (float)(col * SCALE), y + (float)(row * SCALE), (float)((end - col) * SCALE),
                                     (float)SCALE, color);
                    col = end;
                }
        }
    }
}

/* The options overlay over the frame drawn so far: the screen dimmed, the UI on top. */
static void DrawOptionsOverlay(const uint32_t* bottom) {
    static const float kDim[4] = { 0.0f, 0.0f, 0.0f, 0.6f };
    VitaGxm_ClipNone();
    VitaGxm_FillRect(0.0f, 0.0f, (float)VITA_GXM_DISPLAY_W, (float)VITA_GXM_DISPLAY_H, kDim);
    VitaGxm_DrawSoftFrame(bottom, 320, 240, (float)OVERLAY_X, (float)OVERLAY_Y, (float)OVERLAY_W, (float)OVERLAY_H);
}

/* The RetroAchievements toast's rectangles (port_retroachievements_3ds.c), in screen pixels;
 * colours in citro2d's layout (R in the low byte). */
void PortRaVita_FillRect(float x, float y, float w, float h, uint32_t color) {
    const float rgba[4] = { (float)(color & 0xFF) / 255.0f, (float)((color >> 8) & 0xFF) / 255.0f,
                            (float)((color >> 16) & 0xFF) / 255.0f, (float)(color >> 24) / 255.0f };
    VitaGxm_FillRect(x, y, w, h, rgba);
}

/* ---- The system keyboard (RetroAchievements' login) ---------------------------------------- */

static void Utf8ToUtf16(const char* in, SceWChar16* out, size_t cap) {
    size_t n = 0;
    const unsigned char* s = (const unsigned char*)(in ? in : "");
    while (*s && n + 1 < cap) {
        unsigned code = *s++;
        if (code >= 0xE0 && s[0] && s[1]) {
            code = ((code & 0x0Fu) << 12) | ((s[0] & 0x3Fu) << 6) | (s[1] & 0x3Fu);
            s += 2;
        } else if (code >= 0xC0 && s[0]) {
            code = ((code & 0x1Fu) << 6) | (s[0] & 0x3Fu);
            s += 1;
        }
        out[n++] = (SceWChar16)code;
    }
    out[n] = 0;
}

static void Utf16ToUtf8(const SceWChar16* in, char* out, size_t cap) {
    size_t n = 0;
    for (; *in; ++in) {
        const unsigned code = *in;
        if (code < 0x80) {
            if (n + 1 >= cap) break;
            out[n++] = (char)code;
        } else if (code < 0x800) {
            if (n + 2 >= cap) break;
            out[n++] = (char)(0xC0 | (code >> 6));
            out[n++] = (char)(0x80 | (code & 0x3F));
        } else {
            if (n + 3 >= cap) break;
            out[n++] = (char)(0xE0 | (code >> 12));
            out[n++] = (char)(0x80 | ((code >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (code & 0x3F));
        }
    }
    out[n] = '\0';
}

static const uint32_t* sLastBottom; /* the options overlay of the last frame shown, if it was up */

/* Asks for a line of text with the system's keyboard (the IME dialog), modal: the dialog runs
 * over the options overlay until the player confirms or closes it. True with the text in `out`
 * when confirmed. Called from the UI (Port_RA_PromptLogin), between frames. */
bool Frontend_Vita_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap) {
    static SceWChar16 title16[SCE_IME_DIALOG_MAX_TITLE_LENGTH];
    static SceWChar16 initial16[128], text16[128];
    SceImeDialogParam param;
    SceImeDialogResult result;
    bool confirmed = false;

    if (!sOpen || cap < 2) return false;
    Utf8ToUtf16(title, title16, sizeof(title16) / sizeof(title16[0]));
    Utf8ToUtf16(initial, initial16, sizeof(initial16) / sizeof(initial16[0]));
    memset(text16, 0, sizeof(text16));

    {
        /* The dialog's language and accept button: the system's. */
        SceCommonDialogConfigParam config;
        sceCommonDialogConfigParamInit(&config);
        sceCommonDialogSetConfigParam(&config);
    }
    sceImeDialogParamInit(&param);
    param.supportedLanguages = SCE_IME_LANGUAGE_ENGLISH;
    param.languagesForced = SCE_TRUE;
    param.type = SCE_IME_TYPE_BASIC_LATIN;
    param.option = SCE_IME_OPTION_NO_AUTO_CAPITALIZATION | SCE_IME_OPTION_NO_ASSISTANCE;
    param.dialogMode = SCE_IME_DIALOG_DIALOG_MODE_WITH_CANCEL;
    param.textBoxMode = password ? SCE_IME_DIALOG_TEXTBOX_MODE_PASSWORD : SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    param.title = title16;
    param.maxTextLength = (SceUInt32)((cap - 1 < 127) ? cap - 1 : 127);
    param.initialText = initial16;
    param.inputTextBuffer = text16;
    const int rc = sceImeDialogInit(&param);
    if (rc < 0) {
        fprintf(stderr, "[VITA] sceImeDialogInit failed (0x%08x)\n", (unsigned)rc);
        return false;
    }

    VitaGxm_SetCommonDialog(true);
    for (;;) {
        static const float kBlack[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        const SceCommonDialogStatus status = sceImeDialogGetStatus();
        if (status == SCE_COMMON_DIALOG_STATUS_FINISHED || status == SCE_COMMON_DIALOG_STATUS_NONE) break;
        VitaGxm_BeginDisplayScene();
        VitaGxm_ClipNone();
        VitaGxm_FillRect(0.0f, 0.0f, (float)VITA_GXM_DISPLAY_W, (float)VITA_GXM_DISPLAY_H, kBlack);
        if (sLastBottom) DrawOptionsOverlay(sLastBottom);
        VitaGxm_EndDisplay();
    }
    VitaGxm_SetCommonDialog(false);

    memset(&result, 0, sizeof(result));
    sceImeDialogGetResult(&result);
    if (result.button == SCE_IME_DIALOG_BUTTON_ENTER) {
        Utf16ToUtf8(text16, out, cap);
        confirmed = true;
    }
    sceImeDialogTerm();
    memset(text16, 0, sizeof(text16)); /* it held the password */

    {
        /* The buttons and the finger that closed the dialog are not the overlay's: held ones
         * count as already seen, and a touch still down is ignored until it lifts. */
        SceCtrlData pad;
        SceTouchData t;
        if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) sNavPrev = pad.buttons;
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) >= 0 && t.reportNum > 0) {
            sTouchDown = true;
            sTouchIgnored = true;
        }
    }
    return confirmed;
}

void Frontend_PresentAndPace(const uint32_t* top, const uint32_t* bottom) {
    if (!sOpen) return;
    LogPace(top == NULL);
    const SceUInt64 drawStart = sceKernelGetProcessTimeWide();
    if (top) {
        PortGpuVita_DrawSoftFrame(top);
    } else {
        Port_GpuRenderer_DrawFrame(); /* opens the display scene itself */
        if (!VitaGxm_InDisplayScene()) PortGpuVita_DrawSoftFrame(NULL);
    }
    sDrawUs += sceKernelGetProcessTimeWide() - drawStart;
    OverlayAccumulate();
    DrawFpsOverlay();
    if (bottom) DrawOptionsOverlay(bottom);
    VitaGxm_ClipNone();
    Port_RA_RenderToastOverlayVita(); /* an unlock, over everything, the options too */
    VitaGxm_EndDisplay();
    sLastBottom = bottom;
    PortGpuVita_TakeShot();
    sLogicStart = sceKernelGetProcessTimeWide(); /* the next frame's logic runs from here */
}
