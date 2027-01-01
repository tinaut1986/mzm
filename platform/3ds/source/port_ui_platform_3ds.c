/* port_ui_platform.h on the 3DS: the system clock, ptm:u for the battery and
 * the Wi-Fi strength the HOME menu shows. */
#include "port_ui_platform.h"
#include "port_web_guide_server.h"

#include <3ds.h>
#include <stdlib.h>

uint64_t PortUi_NowMs(void) { return osGetTime(); }

/* The battery is read by a thread of its own: the services take several
 * milliseconds to answer on an Old 3DS, a late frame each time. The percentage
 * is mcu::HWC's; a .3dsx may run without access to it. */
static Thread sBatteryThread;
static LightEvent sBatteryStop;
/* One word, so a reading is never seen half written: bit 31 valid, 17 plugged,
 * 16 charging, 8..15 level, 0..7 percent (255: unknown). */
static volatile u32 sBatteryReading;

static void BatteryThread(void* arg) {
    bool ptm = false;
    const bool hwc = R_SUCCEEDED(mcuHwcInit());
    (void)arg;
    do {
        u8 level = 0, charging = 0, percent = 255;
        bool plugged = false;
        /* ptm:u may not be up yet the first times (service bring-up order). */
        if (!ptm) ptm = R_SUCCEEDED(ptmuInit());
        if (ptm && R_SUCCEEDED(PTMU_GetBatteryLevel(&level)) && R_SUCCEEDED(PTMU_GetBatteryChargeState(&charging)) &&
            R_SUCCEEDED(PTMU_GetAdapterState(&plugged))) {
            if (!hwc || R_FAILED(MCUHWC_GetBatteryLevel(&percent))) percent = 255;
            else if (percent > 100) percent = 100;
            sBatteryReading = 1u << 31 | (plugged ? 1u << 17 : 0) | (charging ? 1u << 16 : 0) |
                              (u32)(level > 5 ? 5 : level) << 8 | percent;
        }
    } while (LightEvent_WaitTimeout(&sBatteryStop, 1000000000LL) != 0);
    if (ptm) ptmuExit();
    if (hwc) mcuHwcExit();
}

static void StopBatteryThread(void) {
    LightEvent_Signal(&sBatteryStop);
    threadJoin(sBatteryThread, U64_MAX);
    threadFree(sBatteryThread);
}

bool PortUi_PollBattery(PortUiBatteryReading* out) {
    static bool sStarted = false;
#ifdef BATTERY_FAKE
    /* To see the icon in an emulator (EXTRA_CFLAGS=-DBATTERY_FAKE): 4 s at 72 %, 3 s at 12 %, 10 s charging,
     * 5 s full, 4 s unplugged. */
    const u32 t = (u32)(osGetTime() % 26000);
    out->level = 4;
    out->percent = t < 4000 ? 72 : t < 7000 ? 12 : t < 17000 ? 72 : 100;
    out->charging = t >= 7000 && t < 17000;
    out->plugged = t >= 7000 && t < 22000;
    (void)sStarted;
    return true;
#endif
    if (!sStarted) {
        s32 prio = 0x30;
        sStarted = true;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        LightEvent_Init(&sBatteryStop, RESET_STICKY);
        /* Under the caller, on its core: it runs while that one waits for the screen. */
        sBatteryThread = threadCreate(BatteryThread, NULL, 4096, prio < 0x3F ? prio + 1 : 0x3F, 0, false);
        if (sBatteryThread) atexit(StopBatteryThread);
    }
    const u32 r = sBatteryReading;
    if (!(r >> 31)) return false;
    out->level = (uint8_t)(r >> 8);
    out->percent = (r & 0xFF) == 255 ? -1 : (int)(r & 0xFF);
    out->charging = r >> 16 & 1;
    out->plugged = r >> 17 & 1;
    return true;
}

int PortUi_WifiStrength(void) { return (int)osGetWifiStrength(); }
bool PortUi_DisplayOptionUsable(int cell) {
    (void)cell;
    return true;
}
const char* PortUi_SystemName(void) { return NULL; }
bool PortUi_DebugToolUsable(int tool) {
    (void)tool;
    return true;
}
void PortUi_DebugMemoryLine(char* out, int cap) {
    if (cap > 0) out[0] = '\0'; /* the 3DS shows its linear heap instead */
}
const char* PortUi_RemapSlotName(int slot) {
    (void)slot;
    return NULL;
}
bool PortUi_SingleScreen(void) { return false; }

bool PortUi_RemapSlotUsable(int slot) {
    (void)slot;
    return true;
}
int PortUi_RemapSlotGlyph(int slot) {
    (void)slot;
    return 0;
}
int PortUi_ConfirmGlyph(void) { return 0; }
const char* PortUi_DisplayStyleName(int style) {
    (void)style;
    return NULL;
}
void PortUi_ToggleConfirm(void) {}

bool PortUi_WebGuideUsable(void) { return true; }
bool PortUi_WebGuideOn(void) {
    extern bool Port_Config_GetWebGuide(void);
    return Port_Config_GetWebGuide();
}
void PortUi_ToggleWebGuide(void) {
    extern void Port_Config_SetWebGuide(bool on);
    Port_Config_SetWebGuide(!PortUi_WebGuideOn());
}
bool PortUi_WebGuideAddress(char* out, unsigned cap) { return WebGuide_Address(out, cap); }

bool PortUi_LocalTime(time_t t, struct tm* out) { return localtime_r(&t, out) != NULL; }
