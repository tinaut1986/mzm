#!/usr/bin/env python3
"""Builds the PS Vita's LiveArea pictures (platform/pc/vita/sce_sys/livearea/contents).

  python3 platform/pc/vita/make-livearea.py

bg0.png (840x500): the game's own title screen (screenshots/title_wide_ai.png, the port's wide
title) at 2x, nearest, moved left so the logo sits on the left half (template style a5: the gate
is on the right), the menu text taken off the ground, a "PS VITA PORT" plate under the logo and a
small credit in a corner. startup.png (280x158, the gate): the 3DS banner's art with its
"3DS PORT" plate saying "VITA PORT". The text is the bottom-screen UI's 5x7 font
(port/ui/port_bottom_ui.c). The system only loads 8-bit palette PNGs: both are saved that way.
Needs Pillow. The Makefile packs the folder into the VPK.
"""
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
OUT = os.path.join(HERE, "sce_sys", "livearea", "contents")

# The 5x7 font of port/ui/port_bottom_ui.c (GetGlyph): rows of 5 bits, MSB on the left.
FONT = {
    "A": (0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11), "B": (0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E),
    "I": (0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E), "N": (0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11),
    "O": (0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E), "P": (0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10),
    "R": (0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11), "S": (0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E),
    "T": (0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04), "U": (0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
    "V": (0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04), "Y": (0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04),
    "1": (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E), "6": (0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E),
    "8": (0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E), "9": (0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E),
    " ": (0,) * 7,
}

NAVY = (10, 22, 52)
EDGE = (88, 170, 236)
TEXT = (150, 214, 255)


def text_width(text, scale):
    return (len(text) * 6 - 1) * scale


def draw_text(img, x, y, text, scale, color, shadow=None):
    d = ImageDraw.Draw(img)
    for layer, (ox, oy, c) in enumerate(((scale, scale, shadow), (0, 0, color))):
        if c is None:
            continue
        cx = x + ox
        for ch in text:
            for row, bits in enumerate(FONT[ch]):
                for col in range(5):
                    if bits & (0x10 >> col):
                        px, py = cx + col * scale, y + oy + row * scale
                        d.rectangle((px, py, px + scale - 1, py + scale - 1), fill=c)
            cx += 6 * scale


def plate(img, box, step):
    """A navy plate with a light edge and cut corners, as the 3DS banner's."""
    x0, y0, x1, y1 = box
    poly = [(x0 + step, y0), (x1 - step, y0), (x1, y0 + step), (x1, y1 - step), (x1 - step, y1),
            (x0 + step, y1), (x0, y1 - step), (x0, y0 + step)]
    d = ImageDraw.Draw(img)
    d.polygon(poly, fill=NAVY, outline=EDGE)
    inner = [(px + (step // 2 if px < (x0 + x1) / 2 else -(step // 2)),
              py + (step // 2 if py < (y0 + y1) / 2 else -(step // 2))) for px, py in poly]
    d.polygon(inner, outline=(40, 86, 150))


def clean_title(title):
    """The title screen without its menu (START GAME, Language, the copyright line): each row of
    those boxes is taken from the same row further right, where the ground (horizontal stripes)
    and the sky above it look the same."""
    img = title.copy()
    for x0, y0, x1, y1 in ((140, 143, 250, 198),):
        shift = x1 - x0
        for y in range(y0, y1):
            for x in range(x0, x1):
                img.putpixel((x, y), title.getpixel((x + shift, y)))
    return img


def bg0():
    title = Image.open(os.path.join(ROOT, "screenshots", "title_wide_ai.png")).convert("RGB")
    title = clean_title(title.crop((0, 0, 396, title.height)))  # its last 4 columns are black
    big = title.resize((title.width * 2, title.height * 2), Image.NEAREST)  # 800x480
    shift = 136  # the logo's centre from x=396 to x=260
    canvas = Image.new("RGB", (840, 500))
    canvas.paste(big, (-shift, 10))
    # the right edge: the sky and ground right of the logo's "TM", reflected back and forth
    right, lo = big.width - shift, 644
    span = big.width - lo
    for x in range(right, 840):
        k = (x - right) % (2 * span)
        src = big.width - 1 - k if k < span else lo + (k - span)
        canvas.paste(big.crop((src, 0, src + 1, big.height)), (x, 10))
    # 10 rows above and below, mirrored
    canvas.paste(canvas.crop((0, 10, 840, 20)).transpose(Image.FLIP_TOP_BOTTOM), (0, 0))
    canvas.paste(canvas.crop((0, 480, 840, 490)).transpose(Image.FLIP_TOP_BOTTOM), (0, 490))

    # "PS VITA PORT" under the logo
    label, scale = "PS VITA PORT", 3
    w = text_width(label, scale)
    cx, top = 260, 290
    plate(canvas, (cx - w // 2 - 18, top, cx + w // 2 + 18, top + 7 * scale + 18), 8)
    draw_text(canvas, cx - w // 2, top + 9, label, scale, TEXT, shadow=(0, 0, 0))

    # the credit, small, bottom left
    draw_text(canvas, 14, 500 - 14 - 14, "PORT BY TINAUT1986", 2, (190, 170, 150), shadow=(40, 26, 18))
    return canvas


def startup():
    """The gate: the 3DS banner's art; its plate says VITA PORT."""
    img = Image.open(os.path.join(OUT, "startup.png")).convert("RGB")
    d = ImageDraw.Draw(img)
    dark = img.getpixel((63, 83))
    d.rectangle((62, 79, 118, 87), fill=dark)
    label = "VITA PORT"
    draw_text(img, 90 - text_width(label, 1) // 2, 80, label, 1, (104, 176, 232))
    return img


def save8(img, path):
    img.convert("RGB").quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(path, optimize=True)
    check = Image.open(path)
    print(f"{os.path.relpath(path, ROOT)}: {check.size[0]}x{check.size[1]} {check.mode}")


if __name__ == "__main__":
    save8(bg0(), os.path.join(OUT, "bg0.png"))
    save8(startup(), os.path.join(OUT, "startup.png"))
