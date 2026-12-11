#ifndef VITA_SUPPORT_H
#define VITA_SUPPORT_H

/* The PS Vita build (OS_TARGET=vita, vita_support.c). */

/* The folder that holds the ROM (mzm_eu.gba, mzm_us.gba or mzm_jp.gba) and the save (mzm.sav). */
#define VITA_DATA_DIR "ux0:data/mzm"
/* stdout and stderr of the last run, in that folder. */
#define VITA_LOG_FILE "mzm-log.txt"
/* When this replay (platform/pc/replays format) is in that folder, it drives
 * the game instead of the controls, as on the Wii U. */
#define VITA_REPLAY_FILE "mzm-replay.txt"
/* The trace (platform/pc/README.md, "Traces") such a run writes there. */
#define VITA_TRACE_FILE "mzm-trace.txt"

/* Raises the clocks, creates VITA_DATA_DIR, moves into it and sends stdout and
 * stderr to VITA_LOG_FILE. Returns the folder, or NULL when it cannot be made. */
const char* Vita_Init(void);

#endif /* VITA_SUPPORT_H */
