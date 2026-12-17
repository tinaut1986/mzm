/* frontend_pc.h with SDL2: the window(s) (screens_pc.c), keyboard, the first
 * game controller and frame pacing.
 *
 * Keyboard: arrows, Z = A, X = B, A = L, S = R, Enter = START,
 * Backspace or right Shift = SELECT, hold Tab = fast forward, Esc = quit,
 * F2 = screen layout (screens_pc.h). The mouse on the bottom screen is the
 * stylus. */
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
static bool sGpuStarted, sGpuFailed;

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
    static const char* const kStyles[5] = { "PIXEL PERFECT", "SCALED", "BLUR", "PIXEL PERFECT -1", "PIXEL PERFECT -2" };
    printf("[PC] %s, %s, %s renderer\n",
           Port_Config_Get3DSAspectRatio() == 3 ? (Port_Config_GetWideAi() ? "WIDE + AI" : "WIDE") : "ORIGINAL",
           name ? name : kStyles[style >= 0 && style < 5 ? style : 0],
           (sGpuStarted && Port_GpuRenderer_IsActive()) ? "GPU" : "PPU");
    fflush(stdout);
}
#endif
#ifdef __WIIU__
#include "port_gpu_renderer.h"
#include "port_gpu_wiiu.h"
extern void PortServicesPc_LoadConfig(void); /* port_services_pc.c */
extern void Port_Config_Save(void);
extern void PortServicesPc_SaveConfigIfChanged(void);
#endif

static bool sOpen;
static uint16_t sKeyboardKeys;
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
    if (!Screens_Open(scale, (ScreensLayout)layout)) return false;
#ifdef __WIIU__
    /* The GPU renderer (port_gpu_wiiu.c): frames it can draw go through it, the rest through
     * the PPU. */
    if (!PortGpuWiiu_Start()) fprintf(stderr, "[Wii U] The GPU renderer did not start; every frame comes from the PPU\n");
#endif
#ifdef PORT_PC_GL
    if (gPcOptions.gpu) StartGpu();
    SayDisplay();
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
        if (sGpuStarted) Port_GpuRenderer_Shutdown();
        sGpuStarted = false;
#endif
        Screens_Close();
        SDL_Quit();
        sOpen = false;
    }
}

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
#ifdef PORT_PC_GL
                /* F3 aspect (ORIGINAL, WIDE, WIDE + AI), F4 display style, F5 GPU / PPU,
                 * F11 or Alt+Enter full screen. */
                if (down && !ev.key.repeat) {
                    const SDL_Scancode sc = ev.key.keysym.scancode;
                    bool changed = true;
                    if (sc == SDL_SCANCODE_F3) Port_Config_Cycle3DSAspectRatio();
                    else if (sc == SDL_SCANCODE_F4) Port_Config_Cycle3DSDisplayStyle();
                    else if (sc == SDL_SCANCODE_F5) {
                        if (sGpuStarted && Port_GpuRenderer_IsActive()) Port_GpuRenderer_SetActive(false);
                        else if (StartGpu()) Port_GpuRenderer_SetActive(true);
                    } else if (sc == SDL_SCANCODE_F11 ||
                               (sc == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)))
                        Screens_SetFullscreen(!Screens_Fullscreen());
                    else changed = false;
                    if (changed) {
                        Port_BottomUI_MarkDirty();
                        SayDisplay();
                    }
                    if (sc == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)) break; /* not START */
                }
#endif
                if (down) sKeyboardKeys |= KeyForScancode(ev.key.keysym.scancode);
                else sKeyboardKeys &= (uint16_t)~KeyForScancode(ev.key.keysym.scancode);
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
    return sKeyboardKeys | ControllerKeys();
}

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

bool Frontend_HoldsGame(void) { return false; }

bool Frontend_ShowsBottom(void) { return sOpen && Screens_ShowsBottom(); }

void Frontend_PumpTouch(void) {
    if (Frontend_ShowsBottom()) Screens_PumpTouch();
}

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
