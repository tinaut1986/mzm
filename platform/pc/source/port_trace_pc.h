#ifndef PORT_TRACE_LINUX_H
#define PORT_TRACE_LINUX_H

/* Reproducible runs for the Linux reference build: input replay/recording and
 * a per-frame state trace. Two builds fed the same replay must write the same
 * trace; the first line that differs is the first frame that diverged. See
 * platform/pc/README.md. */

#include <stdbool.h>
#include <stdint.h>

/* Loads a replay file. Returns false (and prints why) on a bad file. */
bool Trace_LoadReplay(const char* path);
bool Trace_HasReplay(void);
/* The save file the loaded replay starts from (its 'save FILE' line), or NULL. */
const char* Trace_ReplaySave(void);
/* Keys (GBA KEY_* mask, 1 = pressed) the replay holds on this frame. */
uint16_t Trace_ReplayKeys(uint32_t frame);
/* Frame after the replay's last line, 0 without a replay. */
uint32_t Trace_ReplayLength(void);

bool Trace_OpenRecord(const char* path);
void Trace_RecordKeys(uint32_t frame, uint16_t keys);
/* A 'save FILE' line in the recording: the replay starts from that save. */
void Trace_RecordSave(const char* file);
/* A '# text' line in the recording (replays skip it). */
void Trace_RecordComment(const char* text);
/* Repeats the held keys on this frame, so a replay of the recording runs
 * until here and not only to the last key change. */
void Trace_RecordEnd(uint32_t frame);
/* Writes out what the recording and the trace hold so far (a crash or a
 * power cut then loses at most what came after). */
void Trace_Flush(void);

bool Trace_OpenLog(const char* path);
bool Trace_LogEnabled(void);
/* Appends this frame's line. framebuffer: 240x160 ABGR8888 pixels, or NULL.
 * bottom: the 320x240 bottom screen when the UI runs (adds a fourth group), or NULL. */
void Trace_LogFrame(uint32_t frame, uint16_t keys, const uint32_t* framebuffer, const uint32_t* bottom);

bool Trace_WritePpm(const char* path, const uint32_t* framebuffer);
/* Any size, e.g. the 320x240 bottom screen. */
bool Trace_WritePpmSized(const char* path, const uint32_t* pixels, int width, int height);

/* Writes the raw GBA memory of this frame (ewram, iwram, io, vram, bgpal,
 * objpal, oam) as <dir>/<region>_<frame>.bin, to find which bytes a
 * diverging trace column covers; also the sprite table (gSpriteData, host
 * layout: it holds host pointers), the sprite set and the events, which live
 * outside the GBA's RAM in the port. */
bool Trace_DumpMemory(const char* dir, uint32_t frame);

void Trace_Close(void);

#endif /* PORT_TRACE_LINUX_H */
