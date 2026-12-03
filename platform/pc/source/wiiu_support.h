#ifndef WIIU_SUPPORT_H
#define WIIU_SUPPORT_H

/* The Wii U build (OS_TARGET=wiiu, wiiu_support.c). */

#include <stdint.h>

/* The SD card folder that holds the ROM (mzm_eu.gba, mzm_us.gba or mzm_jp.gba) and the save (mzm.sav). */
#define WIIU_DATA_DIR "fs:/vol/external01/wiiu/apps/mzm"
/* stdout and stderr of the last run, in that folder, each line timed. */
#define WIIU_LOG_FILE "mzm-log.txt"
/* When this replay (platform/pc/replays format) is in that folder, it drives
 * the game instead of the controls. */
#define WIIU_REPLAY_FILE "mzm-replay.txt"
/* The trace (platform/pc/README.md, "Traces") such a run writes there. */
#define WIIU_TRACE_FILE "mzm-trace.txt"

/* Written when the game crashes: the exception, the registers, the call stack
 * (with symbol names) and where in the game it happened. */
#define WIIU_CRASH_FILE "mzm-crash.txt"

/* Sends stdout/stderr to the system console and WIIU_LOG_FILE, creates
 * WIIU_DATA_DIR and moves into it. Returns the folder, or NULL when there is
 * no SD card. */
const char* WiiU_Init(void);

/* Writes the system version, title, cores and the files in
 * WIIU_DATA_DIR to the log. */
void WiiU_LogSystemInfo(void);

/* From the main thread, once the log is open: a crash handler (DSI, ISI,
 * alignment and program exceptions write WIIU_CRASH_FILE, then the system's
 * error screen says so) and a watchdog that logs where the main thread is when
 * no frame has finished for a few seconds (a freeze, or the HOME menu). */
void WiiU_StartDiagnostics(void);

/* Milliseconds since WiiU_Init. */
uint32_t WiiU_Milliseconds(void);

#endif /* WIIU_SUPPORT_H */
