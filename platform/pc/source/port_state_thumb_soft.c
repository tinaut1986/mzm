/* The save states' screenshot where the bottom-screen UI is drawn in software (the PS Vita):
 * the software PPU's picture of the current frame, at the thumbnail's size, kept in memory and
 * drawn by the soft 2D drawer. The 3DS reads its top screen back from the GPU instead
 * (platform/3ds/source/port_state_thumb.c). */
#include "port_state_thumb.h"
#include "port_draw2d.h"

#include <string.h>

extern void PlatformPc_CaptureFrame(uint32_t* out); /* platform_pc.c */

static uint16_t sImage[PORT_THUMB_PIXELS];
static bool sHasImage;

bool PortStateThumb_Capture(uint16_t* out) {
    static uint32_t frame[240 * 160];
    PlatformPc_CaptureFrame(frame);
    for (int y = 0; y < PORT_THUMB_H; ++y) {
        const int sy = (y * 160 + 80) / PORT_THUMB_H;
        for (int x = 0; x < PORT_THUMB_W; ++x) {
            const uint32_t c = frame[sy * 240 + (x * 240 + 120) / PORT_THUMB_W];
            const unsigned r = (c & 0xFFu) >> 3, g = ((c >> 8) & 0xFFu) >> 2, b = ((c >> 16) & 0xFFu) >> 3;
            out[y * PORT_THUMB_W + x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
    return true;
}

void PortStateThumb_Set(const uint16_t* pixels) {
    sHasImage = pixels != NULL;
    if (pixels) memcpy(sImage, pixels, sizeof(sImage));
}

bool PortStateThumb_HasImage(void) { return sHasImage; }

void PortStateThumb_Draw(float x, float y, float w, float h, float depth) {
    (void)depth;
    if (sHasImage) Draw2D_SoftImage565(sImage, PORT_THUMB_W, PORT_THUMB_H, x, y, w, h);
}
