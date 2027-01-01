/* The tab bar's battery (port_ui_battery.h). It is composed in a small buffer
 * and drawn as runs of one colour: on the 3DS's bottom screen Draw2D_Rect does
 * not blend. */
#include "port_ui_battery.h"

#include <string.h>

#include "port_draw2d.h"

enum {
    X0 = 278, Y0 = 2, BUF_W = 320 - X0, BUF_H = 21, /* the part of the bar it may touch: CLASSIC has a line at y 23 */
    SX = PORT_UI_BATTERY_X - X0, SY = PORT_UI_BATTERY_Y - Y0, SW = PORT_UI_BATTERY_W, SH = PORT_UI_BATTERY_H,
    STEP_MS = 100,                    /* the bottom screen is redrawn ten times a second */
    MOTES = 7, MOTE_LIFE = 8,         /* steps a mote takes to reach the tip */
    FLOW_STEPS = 16,                  /* one gleam through the charge */
    FLASH_STEPS = 6
};

typedef struct { uint8_t r, g, b, set; } Px;

static Px sBuf[BUF_H][BUF_W];
static PortUiBatteryReading sNow;
static bool sKnown;
static bool sFullSeen;    /* the flash of this charge was shown: not again until it is unplugged */
static uint8_t sFullReads; /* readings in a row that say "plugged in, not charging, full" */
static bool sFlash;
static uint64_t sFlashAt;

static int Share(const PortUiBatteryReading* r) { return r->percent >= 0 ? r->percent : r->level * 20; }

void PortUiBattery_Update(bool known, const PortUiBatteryReading* r, uint64_t nowMs) {
    if (!known) {
        sKnown = false;
        return;
    }
    const bool full = r->plugged && !r->charging && Share(r) >= 95;
    if (!sKnown) {
        sFullSeen = full; /* full since before the game was opened: no flash */
    } else if (sNow.plugged && !r->plugged) {
        sFlash = true, sFlashAt = nowMs;
        sFullSeen = false;
    }
    /* Two readings: pulling the plug may stop the charge a moment before the
     * charger reads as gone. After that the charge may come and go around
     * 100 % without another flash. */
    sFullReads = full ? (uint8_t)(sFullReads < 2 ? sFullReads + 1 : 2) : 0;
    if (sFullReads == 2 && !sFullSeen) {
        sFlash = true, sFlashAt = nowMs;
        sFullSeen = true;
    }
    sNow = *r;
    sKnown = true;
}

static uint8_t Mix8(int a, int b, int t) { return (uint8_t)(a + (b - a) * t / 256); }

/* Paints (r, g, b) over what is there, t 0..256; over the bar, taken as near black. */
static void Dot(int x, int y, int r, int g, int b, int t) {
    if (x < 0 || y < 0 || x >= BUF_W || y >= BUF_H || t <= 0) return;
    Px* p = &sBuf[y][x];
    if (!p->set) p->r = 8, p->g = 10, p->b = 16, p->set = 1;
    p->r = Mix8(p->r, r, t), p->g = Mix8(p->g, g, t), p->b = Mix8(p->b, b, t);
}

static void Box(int x, int y, int w, int h, int r, int g, int b) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) Dot(x + i, y + j, r, g, b, 256);
}

static int Noise(uint32_t a, uint32_t b, int n) {
    uint32_t h = 2166136261u;
    h = (h ^ a) * 16777619u, h ^= h >> 13;
    h = (h ^ b) * 16777619u, h ^= h >> 15;
    return (int)(h % (uint32_t)n);
}

/* Motes of energy from around the tip into it. */
static void DrawMotes(uint32_t step) {
    /* Where they come from, seen from the tip: above, right and below. */
    static const int8_t kFrom[10][2] = { { -8, -9 }, { -3, -10 }, { 2, -9 }, { 6, -6 }, { 8, -2 },
                                         { 8, 3 },   { 5, 7 },    { 1, 9 },  { -4, 10 }, { -9, 9 } };
    const int tx = SX + SW + 1, ty = SY + SH / 2;
    for (uint32_t i = 0; i < MOTES; ++i) {
        const uint32_t t = step + i * MOTE_LIFE / MOTES * 3;
        const int age = (int)(t % MOTE_LIFE), left = MOTE_LIFE - 1 - age;
        const int8_t* from = kFrom[Noise(i, t / MOTE_LIFE, 10)];
        const int x = tx + from[0] * left / (MOTE_LIFE - 1), y = ty + from[1] * left / (MOTE_LIFE - 1);
        const int a = 90 + age * 23;
        Dot(x, y, 255, 250, 210, a);
        Dot(x - 1, y, 255, 170, 40, a * 2 / 5);
        Dot(x + 1, y, 255, 170, 40, a * 2 / 5);
        Dot(x, y - 1, 255, 170, 40, a * 2 / 5);
        Dot(x, y + 1, 255, 170, 40, a * 2 / 5);
    }
}

static void DrawFlash(int step) {
    if (step == 0) {
        for (int j = 1; j < SH - 1; ++j)
            for (int i = 1; i < SW - 1; ++i) Dot(SX + i, SY + j, 255, 250, 220, 170);
        return;
    }
    const int r = step, a = 230 - step * 36;
    for (int i = 0; i < SW; ++i) Dot(SX + i, SY - r, 255, 220, 120, a), Dot(SX + i, SY + SH - 1 + r, 255, 220, 120, a);
    for (int j = 0; j < SH; ++j) Dot(SX - r, SY + j, 255, 220, 120, a), Dot(SX + SW + 1 + r, SY + j, 255, 220, 120, a);
}

static void DrawNumber(int value, const uint8_t* const digits[10], bool edge) {
    int d[3], n = 0;
    do d[n++] = value % 10, value /= 10; while (value && n < 3);
    const int x0 = SX + (SW - (n * 6 - 1)) / 2, y0 = SY + 3;
    for (int pass = edge ? 0 : 1; pass < 2; ++pass) {
        for (int k = 0; k < n; ++k) {
            const uint8_t* glyph = digits[d[n - 1 - k]];
            for (int j = 0; glyph && j < 7; ++j) {
                for (int i = 0; i < 5; ++i) {
                    if (!(glyph[j] >> (4 - i) & 1)) continue;
                    const int x = x0 + k * 6 + i, y = y0 + j;
                    if (pass) {
                        Dot(x, y, 255, 255, 255, 256);
                    } else { /* a dark edge, so what moves behind does not eat the number */
                        Dot(x - 1, y, 70, 35, 0, 256), Dot(x + 1, y, 70, 35, 0, 256);
                        Dot(x, y - 1, 70, 35, 0, 256), Dot(x, y + 1, 70, 35, 0, 256);
                    }
                }
            }
        }
    }
}

void PortUiBattery_Draw(uint64_t nowMs, const uint8_t* const digits[10]) {
    const uint32_t step = (uint32_t)(nowMs / STEP_MS);
    const bool charging = sKnown && sNow.charging;
    int flash = -1;
    if (sFlash) {
        const uint64_t since = (nowMs - sFlashAt) / STEP_MS;
        if (since < FLASH_STEPS && !charging) flash = (int)since;
        else sFlash = false;
    }
    memset(sBuf, 0, sizeof(sBuf));

    int fr = 120, fg = 132, fb = 158;
    if (charging) { /* lit, and it breathes a little */
        const int p = (int)(step % 20), up = (p < 10 ? p : 20 - p) * 256 / 10;
        fr = Mix8(205, 255, up), fg = Mix8(155, 220, up), fb = Mix8(65, 125, up);
    } else if (flash >= 0) {
        fr = 255, fg = 235, fb = 150;
    }
    Box(SX + 1, SY, SW - 2, SH, fr, fg, fb);
    Box(SX, SY + 1, SW, SH - 2, fr, fg, fb);
    Box(SX + SW, SY + 4, 2, 5, fr, fg, fb);
    Box(SX + 1, SY + 1, SW - 2, SH - 2, 20, 22, 34);
    if (!sKnown) {
        Box(SX + 8, SY + 6, 7, 1, 58, 66, 84);
    } else {
        const int share = Share(&sNow), w = (share * (SW - 2) + 50) / 100;
        /* Darker than the bar's other colours, so the white number reads on it. */
        if (charging) Box(SX + 1, SY + 1, w, SH - 2, 132, 84, 20);
        else if (share <= 15) Box(SX + 1, SY + 1, w, SH - 2, 127, 44, 33);
        else if (share <= 35) Box(SX + 1, SY + 1, w, SH - 2, 130, 105, 39);
        else Box(SX + 1, SY + 1, w, SH - 2, 61, 113, 72);
        if (charging) {
            /* A gleam from the tip to the left, faint in the part still empty. */
            const int c = SW + 3 - (int)(step % FLOW_STEPS) * (SW + 6) / (FLOW_STEPS - 1);
            for (int i = 1; i < SW - 1; ++i) {
                const int far = i > c ? i - c : c - i;
                if (far >= 5) continue;
                for (int j = 1; j < SH - 1; ++j) Dot(SX + i, SY + j, 255, 205, 90, (5 - far) * (i <= w ? 34 : 16));
            }
            DrawMotes(step);
        }
        if (flash >= 0) DrawFlash(flash);
        if (sNow.percent >= 0) DrawNumber(sNow.percent, digits, charging || flash >= 0);
    }

    for (int y = 0; y < BUF_H; ++y) {
        for (int x = 0; x < BUF_W;) {
            const Px p = sBuf[y][x];
            int end = x + 1;
            if (!p.set) {
                x = end;
                continue;
            }
            while (end < BUF_W && memcmp(&sBuf[y][end], &p, sizeof(p)) == 0) ++end;
            Draw2D_Rect((float)(X0 + x), (float)(Y0 + y), 0.6f, (float)(end - x), 1.0f, Draw2D_Color32(p.r, p.g, p.b, 255));
            x = end;
        }
    }
}
