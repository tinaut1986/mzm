/* frontend_pc.h with SDL2: the window(s) (screens_pc.c), keyboard, the first
 * game controller and frame pacing.
 *
 * Keyboard: arrows, Z = A, X = B, A = L, S = R, Enter = START,
 * Backspace or right Shift = SELECT, hold Tab = fast forward, Esc = quit,
 * F2 = screen layout (screens_pc.h). The mouse on the bottom screen is the
 * stylus.
 *
 * With the GPU renderer (PORT_PC_GL), as on the PS Vita (frontend_vita.c):
 * - The options overlay: in the game-only layout the bottom-screen UI opens over the game (the
 *   game waits, Frontend_HoldsGame) with a tap or click in the window's bottom-right corner, F1,
 *   the right stick pressed in (R3), or SELECT + START together. It works by touch or mouse and
 *   by buttons: the d-pad or the left stick moves the focus, A presses, B goes back (or closes),
 *   L / R change tab, START, F1 or Esc close it; on the map the d-pad scrolls. A tap outside it
 *   closes it too. The other layouts show the UI already.
 * - The buttons go through the player's mapping (OPTIONS > CONTROLS, port/port_input.c) by slot:
 *   A, B, X, Y, L1, R1, L2, R2 (the triggers), START, SELECT; on the keyboard Z, X, C, V, A, S,
 *   Q, W, Enter, Backspace. The right stick is the 3DS's C-stick. L1 + R1 + SELECT switches
 *   between the GPU and the PPU, L1 + R1 + START cycles the aspect (not passed to the game).
 * - A run someone plays keeps the settings in mzm-pc.ini next to the binary (port_services_pc.c;
 *   main_pc.c decides which runs): read when the window opens, written when the overlay closes
 *   and after F3 / F4 / F5 / F11. Runs that replay, trace or write pictures never touch it, and
 *   for them the buttons stay the fixed ones above. */
#include "frontend_pc.h"
#include "screens_pc.h"

#include "types.h"
#include "gba.h"

#define SDL_MAIN_HANDLED /* main() stays ours on Windows too */
#include <SDL.h>

#include <stdio.h>

#ifdef PORT_PC_GL
#include "platform_pc_options.h"
#include "port_bottom_ui.h"
#include "port_gpu_gl.h"
#include "port_gpu_renderer.h"
extern void Port_Config_Cycle3DSAspectRatio(void); /* port_services_pc.c */
extern void Port_Config_Cycle3DSDisplayStyle(void);
extern int Port_Config_Get3DSAspectRatio(void);
extern int Port_Config_Get3DSDisplayStyle(void);
extern bool Port_Config_GetWideAi(void);
extern const char* PortUi_DisplayStyleName(int style);
extern void PlatformPc_TakeRenderMs(double* collectMs, double* ppuMs, unsigned* gpuFrames); /* platform_pc.c */
extern void PortServicesPc_LoadConfig(void); /* port_services_pc.c */
extern void PortServicesPc_ApplyCommandLine(void);
extern bool PortServicesPc_SavedFullscreen(void);
extern bool PortServicesPc_SavedGpu(void);
extern volatile int gPlatformPcInterrupted; /* platform_pc.c */
extern void Port_Config_Save(void);
static bool sGpuStarted, sGpuFailed;
static bool sGpuWanted; /* the player's choice (F5, L1 + R1 + SELECT, mzm-pc.ini) */

/* The GPU renderer, the first time it is wanted (at the start, or F5 after --ppu). */
static bool StartGpu(void) {
    if (sGpuStarted) return true;
    if (sGpuFailed) return false;
    sGpuStarted = PortGpuGl_Start();
    sGpuFailed = !sGpuStarted;
    if (sGpuFailed) fprintf(stderr, "[PC] The GPU renderer did not start; every frame comes from the PPU\n");
    return sGpuStarted;
}

static void SayDisplay(void) {
    const int style = Port_Config_Get3DSDisplayStyle();
    const char* name = PortUi_DisplayStyleName(style);
    static const char* const kStyles[7] = { "PIXEL PERFECT", "SCALED", "BLUR", "PIXEL PERFECT -1", "PIXEL PERFECT -2",
                                            "PIXEL PERFECT -3", "PIXEL PERFECT -4" };
    printf("[PC] %s, %s, %s renderer\n",
           Port_Config_Get3DSAspectRatio() == 3 ? (Port_Config_GetWideAi() ? "WIDE + AI" : "WIDE") : "ORIGINAL",
           name ? name : kStyles[style >= 0 && style < 7 ? style : 0],
           (sGpuStarted && Port_GpuRenderer_IsActive()) ? "GPU" : "PPU");
    fflush(stdout);
}

static void ToggleGpu(void) {
    if (sGpuStarted && Port_GpuRenderer_IsActive()) Port_GpuRenderer_SetActive(false);
    else if (StartGpu()) Port_GpuRenderer_SetActive(true);
    sGpuWanted = sGpuStarted && Port_GpuRenderer_IsActive();
}

/* For mzm-pc.ini (port_services_pc.c). */
bool FrontendSdl_Fullscreen(void) { return Screens_Fullscreen(); }
bool FrontendSdl_GpuOn(void) { return sGpuWanted; }

/* A display setting changed: the UI's labels, the log, the file. */
static void DisplayChanged(void) {
    Port_BottomUI_MarkDirty();
    SayDisplay();
    Port_Config_Save();
}

#endif
#ifdef __WIIU__
#include "port_gpu_renderer.h"
#include "port_gpu_wiiu.h"
extern void PortServicesPc_LoadConfig(void); /* port_services_pc.c */
extern void Port_Config_Save(void);
extern void PortServicesPc_SaveConfigIfChanged(void);
#endif

/* OPTIONS > CONTROLS (the button mapping, the C-stick, the assists): the builds with settings. */
#if defined(PORT_PC_GL) || defined(__WIIU__)
#define FRONTEND_MAPPING
#include "port_input.h"
extern int Port_Config_GetCstickMode(void);

/* ---- Buttons: one set of bits for the keyboard and the controller --------------------------
 * The first ten are the remappable slots, in port_input.h's order. */
enum {
    PAD_A = 1u << PORT_INPUT_SLOT_A,
    PAD_B = 1u << PORT_INPUT_SLOT_B,
    PAD_X = 1u << PORT_INPUT_SLOT_X,
    PAD_Y = 1u << PORT_INPUT_SLOT_Y,
    PAD_L = 1u << PORT_INPUT_SLOT_L,
    PAD_R = 1u << PORT_INPUT_SLOT_R,
    PAD_ZL = 1u << PORT_INPUT_SLOT_ZL,
    PAD_ZR = 1u << PORT_INPUT_SLOT_ZR,
    PAD_START = 1u << PORT_INPUT_SLOT_START,
    PAD_SELECT = 1u << PORT_INPUT_SLOT_SELECT,
    PAD_SLOTS = (1u << PORT_INPUT_SLOTS) - 1u,
    PAD_UP = 1u << 10,
    PAD_DOWN = 1u << 11,
    PAD_LEFT = 1u << 12,
    PAD_RIGHT = 1u << 13,
    PAD_DIRS = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT,
    PAD_L3 = 1u << 14,
    PAD_R3 = 1u << 15,
};

static unsigned PadForScancode(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_Z:         return PAD_A;
        case SDL_SCANCODE_X:         return PAD_B;
        case SDL_SCANCODE_C:         return PAD_X;
        case SDL_SCANCODE_V:         return PAD_Y;
        case SDL_SCANCODE_A:         return PAD_L;
        case SDL_SCANCODE_S:         return PAD_R;
        case SDL_SCANCODE_Q:         return PAD_ZL;
        case SDL_SCANCODE_W:         return PAD_ZR;
        case SDL_SCANCODE_RETURN:    return PAD_START;
        case SDL_SCANCODE_BACKSPACE:
        case SDL_SCANCODE_RSHIFT:    return PAD_SELECT;
        case SDL_SCANCODE_LEFT:      return PAD_LEFT;
        case SDL_SCANCODE_RIGHT:     return PAD_RIGHT;
        case SDL_SCANCODE_UP:        return PAD_UP;
        case SDL_SCANCODE_DOWN:      return PAD_DOWN;
        default:                     return 0;
    }
}
#endif

static bool sOpen;
#ifdef FRONTEND_MAPPING
static unsigned sKeyboardPad;
#else
static uint16_t sKeyboardKeys;
#endif
static SDL_GameController* sController;
static Uint64 sNextFrameDeadline;
static bool sFastForward;
static bool sLayoutChanged;

bool Frontend_Open(int scale, int layout) {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "[PC] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
#ifdef __WIIU__
    /* mzm-wiiu.ini, before the windows: the display style places the TV frame. */
    PortServicesPc_LoadConfig();
#endif
#ifdef PORT_PC_GL
    /* mzm-pc.ini (a run someone plays), then the command line's choices over it; before the
     * window, whose size and full screen depend on them. */
    if (gPcOptions.settingsPath) {
        Port_BottomUI_SetTab(BOTTOM_TAB_OPTIONS); /* the first time; the file keeps the last one */
        PortServicesPc_LoadConfig();
        PortServicesPc_ApplyCommandLine();
        if (gPcOptions.gpuChoice < 0) gPcOptions.gpu = PortServicesPc_SavedGpu();
        if (!gPcOptions.fullscreenChoice && PortServicesPc_SavedFullscreen()) Screens_SetFullscreen(true);
    }
    if (gPcOptions.fullscreenChoice) Screens_SetFullscreen(true);
#endif
    if (!Screens_Open(scale, (ScreensLayout)layout)) return false;
#ifdef __WIIU__
    /* The GPU renderer (port_gpu_wiiu.c): frames it can draw go through it, the rest through
     * the PPU. */
    if (!PortGpuWiiu_Start()) fprintf(stderr, "[Wii U] The GPU renderer did not start; every frame comes from the PPU\n");
#endif
#ifdef PORT_PC_GL
    if (gPcOptions.gpu) StartGpu();
    /* What the file keeps is the player's choice: not a GPU that failed to start this once, nor a
     * --gpu / --ppu given for this run. */
    sGpuWanted = (gPcOptions.settingsPath && gPcOptions.gpuChoice >= 0) ? PortServicesPc_SavedGpu() : gPcOptions.gpu;
    SayDisplay();
    if (gPcOptions.settingsPath) printf("[PC] Settings: %s\n", gPcOptions.settingsPath);
#endif
    sOpen = true;
    sNextFrameDeadline = SDL_GetPerformanceCounter();
    return true;
}

void Frontend_Close(void) {
    if (sController) SDL_GameControllerClose(sController);
    sController = NULL;
    if (sOpen) {
#ifdef __WIIU__
        Port_Config_Save(); /* anything the UI did not save itself */
        Port_GpuRenderer_Shutdown();
#endif
#ifdef PORT_PC_GL
        Port_Config_Save(); /* anything the UI did not save itself */
        if (sGpuStarted) Port_GpuRenderer_Shutdown();
        sGpuStarted = false;
#endif
        Screens_Close();
        SDL_Quit();
        sOpen = false;
    }
}

#ifdef FRONTEND_MAPPING
/* The controller's buttons and the left stick (as directions), as PAD_* bits. */
static unsigned ControllerPad(void) {
    static const struct { SDL_GameControllerButton button; unsigned pad; } kMap[] = {
        { SDL_CONTROLLER_BUTTON_A, PAD_A },           { SDL_CONTROLLER_BUTTON_B, PAD_B },
        { SDL_CONTROLLER_BUTTON_X, PAD_X },           { SDL_CONTROLLER_BUTTON_Y, PAD_Y },
        { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, PAD_L }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PAD_R },
        { SDL_CONTROLLER_BUTTON_START, PAD_START },   { SDL_CONTROLLER_BUTTON_BACK, PAD_SELECT },
        { SDL_CONTROLLER_BUTTON_DPAD_UP, PAD_UP },    { SDL_CONTROLLER_BUTTON_DPAD_DOWN, PAD_DOWN },
        { SDL_CONTROLLER_BUTTON_DPAD_LEFT, PAD_LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PAD_RIGHT },
        { SDL_CONTROLLER_BUTTON_LEFTSTICK, PAD_L3 },  { SDL_CONTROLLER_BUTTON_RIGHTSTICK, PAD_R3 },
    };
    const int kDeadZone = 16000;
    unsigned pad = 0;
    if (!sController) return 0;
    for (size_t i = 0; i < sizeof(kMap) / sizeof(kMap[0]); ++i)
        if (SDL_GameControllerGetButton(sController, kMap[i].button)) pad |= kMap[i].pad;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > kDeadZone) pad |= PAD_ZL;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > kDeadZone) pad |= PAD_ZR;
    const int x = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX);
    const int y = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY);
    if (x < -kDeadZone) pad |= PAD_LEFT;
    if (x > kDeadZone) pad |= PAD_RIGHT;
    if (y < -kDeadZone) pad |= PAD_UP;
    if (y > kDeadZone) pad |= PAD_DOWN;
    return pad;
}

/* The game's keys: the directions, the right stick as the C-stick, and the slots through the
 * player's mapping (port/port_input.c); for a run with no settings file the fixed buttons
 * (keyboard Z X A S Enter Backspace, the controller's A B L1 R1 START SELECT). */
static uint16_t GameKeys(unsigned pad) {
    static uint32_t sPrevSlots;
    uint16_t keys = 0;
    if (pad & PAD_RIGHT) keys |= KEY_RIGHT;
    if (pad & PAD_LEFT) keys |= KEY_LEFT;
    if (pad & PAD_UP) keys |= KEY_UP;
    if (pad & PAD_DOWN) keys |= KEY_DOWN;
#ifndef __WIIU__ /* always has its settings file */
    if (!gPcOptions.settingsPath) {
        if (pad & PAD_A) keys |= KEY_A;
        if (pad & PAD_B) keys |= KEY_B;
        if (pad & PAD_L) keys |= KEY_L;
        if (pad & PAD_R) keys |= KEY_R;
        if (pad & PAD_START) keys |= KEY_START;
        if (pad & PAD_SELECT) keys |= KEY_SELECT;
        return keys;
    }
#endif
    if (sController) {
        /* The right stick, as the 3DS's C-stick (OPTIONS > CONTROLS): 1 aims (up / down), 2 moves
         * (left / right), 3 does both. */
        const int kDeadZone = 16000;
        const int mode = Port_Config_GetCstickMode();
        const int rx = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_RIGHTX);
        const int ry = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_RIGHTY);
        if (mode & 2) {
            if (rx < -kDeadZone) keys |= KEY_LEFT;
            if (rx > kDeadZone) keys |= KEY_RIGHT;
        }
        if (mode & 1) {
            if (ry < -kDeadZone) keys |= KEY_UP;
            if (ry > kDeadZone) keys |= KEY_DOWN;
        }
    }
    const uint32_t slots = pad & PAD_SLOTS;
    keys = PortInput_ApplyMapping(keys, slots, slots & ~sPrevSlots);
    sPrevSlots = slots;
    return keys;
}

#else
static uint16_t KeyForScancode(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_Z:         return KEY_A;
        case SDL_SCANCODE_X:         return KEY_B;
        case SDL_SCANCODE_A:         return KEY_L;
        case SDL_SCANCODE_S:         return KEY_R;
        case SDL_SCANCODE_RETURN:    return KEY_START;
        case SDL_SCANCODE_BACKSPACE:
        case SDL_SCANCODE_RSHIFT:    return KEY_SELECT;
        case SDL_SCANCODE_LEFT:      return KEY_LEFT;
        case SDL_SCANCODE_RIGHT:     return KEY_RIGHT;
        case SDL_SCANCODE_UP:        return KEY_UP;
        case SDL_SCANCODE_DOWN:      return KEY_DOWN;
        default:                     return 0;
    }
}

static uint16_t ControllerKeys(void) {
    static const struct { SDL_GameControllerButton button; uint16_t key; } kMap[] = {
#ifdef __vita__
        /* By position, as on the GBA: Circle (right) is A, Cross (below) is B. SDL names
         * Cross A and Circle B. */
        { SDL_CONTROLLER_BUTTON_B, KEY_A },          { SDL_CONTROLLER_BUTTON_A, KEY_B },
#else
        { SDL_CONTROLLER_BUTTON_A, KEY_A },          { SDL_CONTROLLER_BUTTON_B, KEY_B },
#endif
        { SDL_CONTROLLER_BUTTON_BACK, KEY_SELECT },  { SDL_CONTROLLER_BUTTON_START, KEY_START },
        { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, KEY_RIGHT }, { SDL_CONTROLLER_BUTTON_DPAD_LEFT, KEY_LEFT },
        { SDL_CONTROLLER_BUTTON_DPAD_UP, KEY_UP },   { SDL_CONTROLLER_BUTTON_DPAD_DOWN, KEY_DOWN },
        { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, KEY_R }, { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, KEY_L },
    };
    const int kDeadZone = 16000;
    uint16_t keys = 0;
    size_t i;
    if (!sController) return 0;
    for (i = 0; i < sizeof(kMap) / sizeof(kMap[0]); ++i)
        if (SDL_GameControllerGetButton(sController, kMap[i].button)) keys |= kMap[i].key;
    {
        int x = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX);
        int y = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY);
        if (x < -kDeadZone) keys |= KEY_LEFT;
        if (x > kDeadZone) keys |= KEY_RIGHT;
        if (y < -kDeadZone) keys |= KEY_UP;
        if (y > kDeadZone) keys |= KEY_DOWN;
    }
    return keys;
}
#endif

#ifdef __WIIU__
#include <SDL_syswm.h>

static void PaceFrame(void);

/* A line typed by the player (the RetroAchievements login, port_retroachievements_3ds.c) with the
 * console's keyboard, which SDL draws over both screens: SDL_StartTextInput brings it up, OK sends
 * the text between two window manager events, and CANCEL sends one of its own. The game waits
 * meanwhile. */
bool Frontend_WiiU_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap) {
    char text[128] = "";
    size_t len = 0;
    bool done = false, accepted = false, quit = false;
    if (!sOpen || cap < 2) return false;
    SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);
    SDL_WiiUSetSWKBDKeyboardMode(SDL_WIIU_SWKBD_KEYBOARD_MODE_RESTRICTED);
    SDL_WiiUSetSWKBDShowWordSuggestions(SDL_FALSE);
    SDL_WiiUSetSWKBDHintText(title);
    SDL_WiiUSetSWKBDInitialText(initial && *initial ? initial : NULL);
    SDL_WiiUSetSWKBDPasswordMode(password ? SDL_WIIU_SWKBD_PASSWORD_MODE_FADE : SDL_WIIU_SWKBD_PASSWORD_MODE_SHOW);
    SDL_StartTextInput();
    while (!done) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (Screens_HandleEvent(&ev)) quit = done = true;
            if (ev.type == SDL_QUIT) {
                quit = done = true;
            } else if (ev.type == SDL_TEXTINPUT) {
                for (const char* c = ev.text.text; *c; ++c)
                    if (*c >= 0x20 && *c < 0x7F && len + 1 < sizeof(text) && len + 1 < cap) text[len++] = *c;
                text[len] = '\0';
            } else if (ev.type == SDL_SYSWMEVENT && ev.syswm.msg) {
                const unsigned what = ev.syswm.msg->msg.wiiu.event;
                if (what == SDL_WIIU_SYSWM_SWKBD_OK_FINISH_EVENT) accepted = done = true;
                else if (what == SDL_WIIU_SYSWM_SWKBD_CANCEL_EVENT) done = true;
            }
        }
        if (!done) {
            Screens_Present(NULL, NULL);
            PaceFrame();
        }
    }
    SDL_StopTextInput();
    SDL_EventState(SDL_SYSWMEVENT, SDL_DISABLE);
    if (accepted) snprintf(out, cap, "%s", text);
    memset(text, 0, sizeof(text)); /* it may have held the password */
    Port_BottomUI_MarkDirty();
    if (quit) {
        SDL_Event q;
        memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        SDL_PushEvent(&q);
    }
    return accepted;
}
#endif

#ifndef PORT_PC_GL
uint16_t Frontend_Poll(bool* quit) {
    SDL_Event ev;
    if (!sOpen) return 0;
    while (SDL_PollEvent(&ev)) {
        if (Screens_HandleEvent(&ev)) *quit = true;
        switch (ev.type) {
            case SDL_QUIT:
                *quit = true;
                break;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                bool down = ev.type == SDL_KEYDOWN;
                if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE && down) *quit = true;
                if (ev.key.keysym.scancode == SDL_SCANCODE_TAB) sFastForward = down;
                if (ev.key.keysym.scancode == SDL_SCANCODE_F2 && down && !ev.key.repeat) {
                    Screens_CycleLayout();
                    sLayoutChanged = true;
                }
#ifdef FRONTEND_MAPPING
                if (down) sKeyboardPad |= PadForScancode(ev.key.keysym.scancode);
                else sKeyboardPad &= ~PadForScancode(ev.key.keysym.scancode);
#else
                if (down) sKeyboardKeys |= KeyForScancode(ev.key.keysym.scancode);
                else sKeyboardKeys &= (uint16_t)~KeyForScancode(ev.key.keysym.scancode);
#endif
                break;
            }
            case SDL_CONTROLLERDEVICEADDED:
                if (!sController) sController = SDL_GameControllerOpen(ev.cdevice.which);
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (sController &&
                    ev.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(sController))) {
                    SDL_GameControllerClose(sController);
                    sController = NULL;
                }
                break;
            default:
                break;
        }
    }
#ifdef FRONTEND_MAPPING
    return GameKeys(sKeyboardPad | ControllerPad());
#else
    return sKeyboardKeys | ControllerKeys();
#endif
}

#else
/* ---- The options overlay (see the top of the file) ---------------------------------------- */
static bool sOverlayOpen;
static unsigned sPadPrev;    /* the buttons of the last poll */
static unsigned sSwallowed;  /* buttons held when the overlay opened or closed, kept from the game until released */
static unsigned sComboHeld;  /* L1 + R1 combo buttons already acted on, until released */
static int sNavRepeat;       /* frames until a held direction moves the focus again */
static bool sVirtDown, sVirtNew, sVirtReleased; /* the A button or the map scroll as a finger */
static float sVirtX, sVirtY;

static bool OverlayPossible(void) { return sOpen && Screens_Layout() == SCREENS_GAME_ONLY; }

static void OpenOverlay(unsigned held) {
    if (sOverlayOpen || !OverlayPossible()) return;
    sOverlayOpen = true;
    sLayoutChanged = true; /* the UI's picture is redrawn (platform_pc.c) */
    sSwallowed |= held;
    sNavRepeat = 0;
    Screens_SetOverlay(true);
    Port_BottomUI_MarkDirty();
}

static void CloseOverlay(unsigned held) {
    if (!sOverlayOpen) return;
    sOverlayOpen = false;
    Screens_SetOverlay(false);
    if (sVirtDown) Port_BottomUI_TouchReleased();
    sVirtDown = sVirtNew = sVirtReleased = false;
    sSwallowed |= held;
    Port_Config_Save(); /* the tab it was on, and anything the UI did not save itself */
    SayDisplay();
}

/* The overlay's buttons, as on the Vita (frontend_vita.c NavButtons). */
static void NavButtons(unsigned pad, unsigned fresh) {
    const unsigned dir = pad & PAD_DIRS;
    int fx, fy;
    const bool haveControls = Port_BottomUI_NavFocus(&fx, &fy);

    if (fresh & PAD_START) {
        CloseOverlay(pad);
        return;
    }
    if (fresh & PAD_B) {
        if (!Port_BottomUI_NavBack()) CloseOverlay(pad);
        return;
    }
    if (fresh & PAD_L) Port_BottomUI_NavTab(-1);
    if (fresh & PAD_R) Port_BottomUI_NavTab(+1);

    if (!haveControls && Port_BottomUI_GetTab() == BOTTOM_TAB_MAP) {
        /* The map: a held direction drags it, as a finger would the other way. */
        if (dir) {
            if (!sVirtDown) {
                sVirtDown = sVirtNew = true;
                sVirtX = 160.0f;
                sVirtY = 130.0f;
            }
            sVirtX -= (dir & PAD_RIGHT) ? 3.0f : (dir & PAD_LEFT) ? -3.0f : 0.0f;
            sVirtY -= (dir & PAD_DOWN) ? 3.0f : (dir & PAD_UP) ? -3.0f : 0.0f;
        } else if (sVirtDown) {
            sVirtDown = false;
            sVirtReleased = true;
        }
        return;
    }

    if (dir) {
        if (sNavRepeat <= 0) {
            Port_BottomUI_NavMove((dir & PAD_RIGHT) ? 1 : (dir & PAD_LEFT) ? -1 : 0,
                                  (dir & PAD_DOWN) ? 1 : (dir & PAD_UP) ? -1 : 0);
            sNavRepeat = (sNavRepeat < 0) ? 6 : 18; /* a first step, then a pause, then steady */
        } else {
            --sNavRepeat;
            if (sNavRepeat == 0) sNavRepeat = -1;
        }
    } else {
        sNavRepeat = 0;
    }

    /* A: a finger on the focused control while it is held. */
    if ((pad & PAD_A) && haveControls) {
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

#ifdef PORT_PC_NET
#include "port_draw2d.h"
#include "port_updater_3ds.h"

static const uint32_t* sLastTop; /* the last game picture presented (NULL: the GPU's) */

/* A line typed by the player (the RetroAchievements login, port_retroachievements_3ds.c), in a box
 * that takes the bottom screen's place until it is answered: the keyboard types (on a Steam Deck,
 * Steam + X brings up Steam's keyboard), Enter or START accepts, Esc or B cancels, Ctrl+V pastes.
 * Called from the UI between frames; the game waits meanwhile. */
bool Frontend_Pc_TextInput(const char* title, const char* initial, bool password, char* out, size_t cap) {
    static uint32_t sBox[320 * 240];
    char text[128];
    bool done = false, accepted = false, quit = false;
    if (!sOpen || cap < 2) return false;
    snprintf(text, sizeof(text), "%s", initial ? initial : "");
    SDL_StartTextInput();
    while (!done) {
        SDL_Event ev;
        if (gPlatformPcInterrupted) quit = done = true;
        while (SDL_PollEvent(&ev)) {
            size_t len = strlen(text);
            switch (ev.type) {
                case SDL_QUIT:
                    quit = done = true;
                    break;
                case SDL_WINDOWEVENT:
                    if (Screens_HandleEvent(&ev)) quit = done = true;
                    break;
                case SDL_TEXTINPUT:
                    for (const char* c = ev.text.text; *c; ++c)
                        if (*c >= 0x20 && *c < 0x7F && len + 1 < sizeof(text) && len + 1 < cap) {
                            text[len++] = *c;
                            text[len] = '\0';
                        }
                    break;
                case SDL_KEYDOWN:
                    if (ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE && len > 0) text[len - 1] = '\0';
                    else if (ev.key.keysym.scancode == SDL_SCANCODE_RETURN || ev.key.keysym.scancode == SDL_SCANCODE_KP_ENTER)
                        accepted = done = true;
                    else if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE)
                        done = true;
                    else if (ev.key.keysym.scancode == SDL_SCANCODE_V && (ev.key.keysym.mod & KMOD_CTRL)) {
                        char* clip = SDL_GetClipboardText();
                        for (const char* c = clip; c && *c; ++c)
                            if (*c >= 0x20 && *c < 0x7F && len + 1 < sizeof(text) && len + 1 < cap) {
                                text[len++] = *c;
                                text[len] = '\0';
                            }
                        SDL_free(clip);
                    }
                    break;
                case SDL_CONTROLLERDEVICEADDED:
                    if (!sController) sController = SDL_GameControllerOpen(ev.cdevice.which);
                    break;
                case SDL_CONTROLLERBUTTONDOWN:
                    if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_START) accepted = done = true;
                    else if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_B) done = true;
                    else if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_X && len > 0) text[len - 1] = '\0';
                    break;
                default:
                    break;
            }
        }
        Draw2D_SoftBegin(sBox, 320, 240, 320, Draw2D_Color32(0, 0, 0, 255));
        Port_BottomUI_RenderTextEntry(title, text, password, "ENTER OR START: OK    ESC OR B: CANCEL",
                                      "STEAM DECK: STEAM + X SHOWS THE KEYBOARD");
        Frontend_PresentAndPace(sLastTop, sBox);
    }
    SDL_StopTextInput();
    if (accepted) snprintf(out, cap, "%s", text);
    memset(text, 0, sizeof(text)); /* it may have held the password */
    /* The buttons that answered are not the overlay's: held ones count as already seen. */
    sPadPrev = sKeyboardPad | ControllerPad();
    sComboHeld |= sPadPrev;
    Port_BottomUI_MarkDirty();
    if (quit) {
        SDL_Event q;
        memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        SDL_PushEvent(&q);
    }
    return accepted;
}
#endif

uint16_t Frontend_Poll(bool* quit) {
    SDL_Event ev;
    bool toggleOverlay = false;
    if (!sOpen) return 0;
    while (SDL_PollEvent(&ev)) {
        if (Screens_HandleEvent(&ev)) *quit = true;
        switch (ev.type) {
            case SDL_QUIT:
                *quit = true;
                break;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                const bool down = ev.type == SDL_KEYDOWN;
                const SDL_Scancode sc = ev.key.keysym.scancode;
                if (sc == SDL_SCANCODE_TAB) sFastForward = down;
                if (down && !ev.key.repeat) {
                    bool changed = true;
                    if (sc == SDL_SCANCODE_ESCAPE) {
                        /* Esc closes the overlay, or quits */
                        if (sOverlayOpen) toggleOverlay = true;
                        else *quit = true;
                        changed = false;
                    } else if (sc == SDL_SCANCODE_F1) {
                        toggleOverlay = true;
                        changed = false;
                    } else if (sc == SDL_SCANCODE_F2) {
                        CloseOverlay(0);
                        Screens_CycleLayout();
                        sLayoutChanged = true;
                        changed = false;
                    }
                    /* F3 aspect (ORIGINAL, WIDE, WIDE + AI), F4 display style, F5 GPU / PPU,
                     * F11 or Alt+Enter full screen. */
                    else if (sc == SDL_SCANCODE_F3) Port_Config_Cycle3DSAspectRatio();
                    else if (sc == SDL_SCANCODE_F4) Port_Config_Cycle3DSDisplayStyle();
                    else if (sc == SDL_SCANCODE_F5) ToggleGpu();
                    else if (sc == SDL_SCANCODE_F11 || (sc == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)))
                        Screens_SetFullscreen(!Screens_Fullscreen());
                    else changed = false;
                    if (changed) DisplayChanged();
                    if (sc == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)) break; /* not START */
                }
                if (down) sKeyboardPad |= PadForScancode(sc);
                else sKeyboardPad &= ~PadForScancode(sc);
                break;
            }
            case SDL_CONTROLLERDEVICEADDED:
                if (!sController) sController = SDL_GameControllerOpen(ev.cdevice.which);
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (sController &&
                    ev.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(sController))) {
                    SDL_GameControllerClose(sController);
                    sController = NULL;
                }
                break;
            default:
                break;
        }
    }

    unsigned pad = sKeyboardPad | ControllerPad();
    const unsigned fresh = pad & ~sPadPrev;
    sPadPrev = pad;

    /* Opening and closing the overlay. */
    if (Screens_TakeCornerTap() && !sOverlayOpen) OpenOverlay(pad);
#ifdef PORT_PC_NET
    {
        /* The updater's questions (a new version, restart now?) are drawn in the overlay: it
         * opens by itself when one comes up, as on the Vita. Once: closing it leaves the question
         * there. */
        static UpdaterPrompt sPrevPrompt = UPDATER_PROMPT_NONE;
        const UpdaterPrompt prompt = Port_Updater_GetPrompt();
        if (prompt != sPrevPrompt && prompt != UPDATER_PROMPT_NONE && !sOverlayOpen) OpenOverlay(pad);
        sPrevPrompt = prompt;
    }
#endif
    if (Screens_TakeOutsideTap() && sOverlayOpen) CloseOverlay(pad);
    if (sOverlayOpen && Port_BottomUI_TakeCloseRequest()) CloseOverlay(pad); /* RESTART GAME */
    if (toggleOverlay) {
        if (sOverlayOpen) CloseOverlay(pad);
        else OpenOverlay(pad);
    } else if (!sOverlayOpen) {
        const bool r3 = (fresh & PAD_R3) && !(pad & PAD_L3); /* L3 + R3 is the debug combo */
        const bool selectStart = (pad & (PAD_SELECT | PAD_START)) == (PAD_SELECT | PAD_START) &&
                                 (fresh & (PAD_SELECT | PAD_START)) && !(pad & (PAD_L | PAD_R));
        if (r3 || selectStart) OpenOverlay(pad);
    } else {
        NavButtons(pad & ~sSwallowed, fresh & ~sSwallowed);
    }
    sSwallowed &= pad;
    if (sOverlayOpen) return 0;
    pad &= ~sSwallowed;

    /* L1 + R1 + SELECT: GPU / PPU; L1 + R1 + START: the aspect. Not passed to the game. */
    if ((pad & PAD_L) && (pad & PAD_R)) {
        const unsigned now = pad & ~sComboHeld;
        if (now & PAD_SELECT) {
            ToggleGpu();
            DisplayChanged();
        }
        if (now & PAD_START) {
            Port_Config_Cycle3DSAspectRatio();
            DisplayChanged();
        }
        sComboHeld |= pad & (PAD_SELECT | PAD_START);
        pad &= ~(PAD_SELECT | PAD_START);
    }
    sComboHeld &= sPadPrev; /* until released, even once L1 or R1 is let go */
    pad &= ~sComboHeld;
    return GameKeys(pad);
}

#endif

bool Frontend_DebugComboHeld(void) {
    const int kPressed = 16000;
    if (!sController) return false;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > kPressed &&
        SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > kPressed)
        return true;
    return SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_LEFTSTICK) &&
           SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
}

bool Frontend_TakeLayoutChanged(void) {
    bool changed = sLayoutChanged;
    sLayoutChanged = false;
    return changed;
}

#ifdef PORT_PC_GL
bool Frontend_HoldsGame(void) { return sOverlayOpen; }

bool Frontend_ShowsBottom(void) { return sOpen && (Screens_ShowsBottom() || sOverlayOpen); }

void Frontend_PumpTouch(void) {
    if (Frontend_ShowsBottom()) Screens_PumpTouch();
    if (!sOverlayOpen) return;
    /* The overlay's buttons as a finger (NavButtons). */
    if (sVirtDown) {
        Port_BottomUI_HandleTouchDrag((int)sVirtX, (int)sVirtY, sVirtNew);
        sVirtNew = false;
    } else if (sVirtReleased) {
        Port_BottomUI_TouchReleased();
    }
    sVirtReleased = false;
}
#else
bool Frontend_HoldsGame(void) { return false; }

bool Frontend_ShowsBottom(void) { return sOpen && Screens_ShowsBottom(); }

void Frontend_PumpTouch(void) {
    if (Frontend_ShowsBottom()) Screens_PumpTouch();
}
#endif

/* GBA refresh: 16.78 MHz / 280896 cycles per frame = 59.73 Hz. */
static void PaceFrame(void) {
    const Uint64 freq = SDL_GetPerformanceFrequency();
    const Uint64 frameTicks = freq * 280896ull / 16777216ull;
    Uint64 now = SDL_GetPerformanceCounter();

    if (sFastForward) {
        sNextFrameDeadline = now;
        return;
    }
    sNextFrameDeadline += frameTicks;
    if (sNextFrameDeadline + frameTicks * 4 < now) sNextFrameDeadline = now; /* fell behind: don't catch up */
    while (now < sNextFrameDeadline) {
        Uint64 remainingMs = (sNextFrameDeadline - now) * 1000ull / freq;
        if (remainingMs > 1) SDL_Delay((Uint32)(remainingMs - 1));
        now = SDL_GetPerformanceCounter();
    }
}

#ifdef PORT_PC_GL
/* Where the time goes, every 10 s: the game's logic (from one present to the next, the frame's
 * collect and PPU included), the GPU's draw (read-back included) and the present. */
static Uint64 sStatStart, sLastPaced;
static double sLogicMs, sPresentMs;
static unsigned sStatFrames;

static void LogStats(Uint64 presentStart) {
    const double freq = (double)SDL_GetPerformanceFrequency();
    const Uint64 now = SDL_GetPerformanceCounter();
    if (sLastPaced) sLogicMs += (double)(presentStart - sLastPaced) * 1000.0 / freq;
    sPresentMs += (double)(now - presentStart) * 1000.0 / freq;
    ++sStatFrames;
    if (!sStatStart) sStatStart = now;
    const double seconds = (double)(now - sStatStart) / freq;
    if (seconds < 10.0) return;
    double collectMs, ppuMs, drawMs = 0.0;
    unsigned gpuFrames, drawn = 0;
    PlatformPc_TakeRenderMs(&collectMs, &ppuMs, &gpuFrames);
    if (sGpuStarted) drawMs = PortGpuGl_TakeDrawMs(&drawn);
    if (!gPcOptions.quiet) {
        const double f = (double)sStatFrames;
        printf("[PC] %.1f fps | logic %.2f ms (collect %.2f, PPU %.2f) | GPU draw %.2f ms | present %.2f ms | "
               "%u of %u frames on the GPU\n",
               f / seconds, sLogicMs / f, collectMs, ppuMs, drawMs, sPresentMs / f, gpuFrames, sStatFrames);
        fflush(stdout);
    }
    sStatStart = now;
    sLogicMs = sPresentMs = 0.0;
    sStatFrames = 0;
}
#endif

void Frontend_PresentAndPace(const uint32_t* top, const uint32_t* bottom) {
    if (!sOpen) return;
#ifdef PORT_PC_GL
    const Uint64 presentStart = SDL_GetPerformanceCounter();
#ifdef PORT_PC_NET
    sLastTop = top;
#endif
    if (!top) {
        /* No picture: the GPU renderer collected this frame (platform_pc.c) and draws it now. */
        Port_GpuRenderer_DrawFrame();
        if (!PortGpuGl_Present(bottom)) Screens_Present(NULL, bottom);
    } else {
        Screens_Present(top, bottom);
    }
    LogStats(presentStart);
    PaceFrame();
    sLastPaced = SDL_GetPerformanceCounter();
    return;
#endif
#ifdef __WIIU__
    {
        /* A changed setting reaches mzm-wiiu.ini within a second. */
        static unsigned sFramesToConfigCheck;
        if (++sFramesToConfigCheck >= 60) {
            sFramesToConfigCheck = 0;
            PortServicesPc_SaveConfigIfChanged();
        }
    }
    /* No picture: the GPU renderer collected this frame (platform_pc.c) and draws it now. */
    if (!top) {
        Port_GpuRenderer_DrawFrame();
        if (!PortGpuWiiu_Present(bottom)) Screens_Present(NULL, bottom);
        PortGpuWiiu_TakeShot();
        PaceFrame();
        return;
    }
#endif
    Screens_Present(top, bottom);
    PaceFrame();
}
