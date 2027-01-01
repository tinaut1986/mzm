#ifndef PORT_PATHS_H
#define PORT_PATHS_H

/* Every file the 3DS port writes lives under one folder, so the SD root and
 * /3ds stay clean:
 *
 *   sdmc:/3ds/Metroid Zero Mission 3DS/
 *     *.gba, mzm3ds.ini, save data   (the game folder itself)
 *     states/                        save states, warp point
 *     debug/                         logs (debug, RetroAchievements), perf/recorder/
 *                                    dump captures, atlas dumps
 *     update/                        CIA downloaded by the self-updater
 *
 * Port_Paths_Ensure() creates the folders; call it as early as possible,
 * before the first Port_DebugLog(). */

#if defined(__vita__)
#define PORT_APP_DIR "ux0:data/mzm"
#elif defined(__WIIU__)
/* The folder of the ROM, mzm.sav and the WUHB on the SD card (WIIU_DATA_DIR, wiiu_support.h). */
#define PORT_APP_DIR "fs:/vol/external01/wiiu/apps/mzm"
#elif defined(PLATFORM_PC) && (defined(_WIN32) || defined(PORT_PC_GL))
/* The PC with a window: next to mzm.sav (the run's directory), where the Steam Deck package keeps
 * its save; save states in states/, RetroAchievements' badges, the updater's download. */
#define PORT_APP_DIR "mzm-pc-data"
#elif defined(PLATFORM_PC)
#define PORT_APP_DIR "/tmp/mzm"
#else
#define PORT_APP_DIR "sdmc:/3ds/Metroid Zero Mission 3DS"
#endif

#define PORT_STATES_DIR PORT_APP_DIR "/states"
#define PORT_DEBUG_DIR  PORT_APP_DIR "/debug"
#define PORT_UPDATE_DIR PORT_APP_DIR "/update"

/* Creates PORT_APP_DIR and its subfolders. Returns false only if the game
 * folder itself could not be created. */
int Port_Paths_Ensure(void);

#endif /* PORT_PATHS_H */
