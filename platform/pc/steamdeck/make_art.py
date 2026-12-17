#!/usr/bin/env python3
"""Build the Steam library art for the Steam Deck shortcut.

The sources are two frames of the game's own title screen in WIDE + AI, taken with the PC build
(`--shot-pairs`): art/src/title_background.png (the scenery before the logo fades in) and
art/src/title_screen.png (the same scenery with the logo and the menu). Their difference is the
logo, so it comes out clean. Everything is scaled by whole numbers, nearest neighbour, so the
pixels stay sharp. The icon is the Vita bubble icon.

    python3 make_art.py            # writes art/*.png

Output (Steam's names, without the shortcut's app id; install_steam_shortcut.py adds it):
    grid_p.png     600x900   vertical capsule (library grid)
    grid.png       920x430   horizontal capsule (recent games)
    hero.png      1920x620   banner at the top of the game's page
    logo.png       transparent logo drawn over the hero
    icon.png       256x256
"""
import os
from collections import deque

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, "art")
SRC = os.path.join(ART, "src")
VITA_ICON = os.path.join(HERE, "..", "vita", "sce_sys", "icon0.png")

# 5x7 pixel font, just the letters the art needs.
FONT = {
    "P": ["1111.", "1...1", "1...1", "1111.", "1....", "1....", "1...."],
    "C": [".111.", "1...1", "1....", "1....", "1....", "1...1", ".111."],
    "O": [".111.", "1...1", "1...1", "1...1", "1...1", "1...1", ".111."],
    "R": ["1111.", "1...1", "1...1", "1111.", "1.1..", "1..1.", "1...1"],
    "T": ["11111", "..1..", "..1..", "..1..", "..1..", "..1..", "..1.."],
    "B": ["1111.", "1...1", "1...1", "1111.", "1...1", "1...1", "1111."],
    "Y": ["1...1", "1...1", ".1.1.", "..1..", "..1..", "..1..", "..1.."],
    "I": ["111", ".1.", ".1.", ".1.", ".1.", ".1.", "111"],
    "N": ["1...1", "11..1", "1.1.1", "1..11", "1...1", "1...1", "1...1"],
    "A": [".111.", "1...1", "1...1", "11111", "1...1", "1...1", "1...1"],
    "U": ["1...1", "1...1", "1...1", "1...1", "1...1", "1...1", ".111."],
    "1": [".1.", "11.", ".1.", ".1.", ".1.", ".1.", "111"],
    "9": [".111.", "1...1", "1...1", ".1111", "....1", "...1.", ".11.."],
    "8": [".111.", "1...1", "1...1", ".111.", "1...1", "1...1", ".111."],
    "6": ["..11.", ".1...", "1....", "1111.", "1...1", "1...1", ".111."],
    " ": ["...", "...", "...", "...", "...", "...", "..."],
}

TEXT_LIGHT = (168, 224, 255)
TEXT_SHADOW = (8, 16, 48)
PLATE_FILL = (12, 28, 72)
PLATE_EDGE = (72, 136, 232)


def text_image(text, color, shadow=None):
    """The text at 1 pixel per dot, with an optional 1-pixel drop shadow."""
    width = sum(len(FONT[c][0]) + 1 for c in text) - 1
    im = Image.new("RGBA", (width + 1, 8), (0, 0, 0, 0))
    px = im.load()
    for dx, dy, col in ([(1, 1, shadow)] if shadow else []) + [(0, 0, color)]:
        x = 0
        for c in text:
            glyph = FONT[c]
            for gy, row in enumerate(glyph):
                for gx, bit in enumerate(row):
                    if bit == "1":
                        px[x + gx + dx, gy + dy] = col + (255,)
            x += len(glyph[0]) + 1
    return im


def plate(text):
    """A small rounded plate with the text, like the Vita LiveArea's 'PS VITA PORT'."""
    label = text_image(text, TEXT_LIGHT)
    w, h = label.size[0] + 9, 13
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    px = im.load()
    for y in range(h):
        for x in range(w):
            corner = (x in (0, w - 1)) and (y in (0, h - 1))
            if corner:
                continue
            edge = x in (0, w - 1) or y in (0, h - 1)
            inner = x in (1, w - 2) or y in (1, h - 2)
            px[x, y] = (PLATE_EDGE if edge else TEXT_SHADOW if inner else PLATE_FILL) + (255,)
    im.alpha_composite(label, (5, 3))
    return im


def scaled(im, k):
    return im.resize((im.size[0] * k, im.size[1] * k), Image.NEAREST)


def extract_logo(background, screen):
    """The logo: the pixels of the title screen that differ from the bare scenery, cropped to the
    logo's rows (the menu text below is left out). Pixels that match the scenery but sit inside
    the logo stay, so only scenery reachable from the edge goes transparent."""
    box = (36, 44, 284, 114)
    a = background.crop(box)
    b = screen.crop(box)
    w, h = b.size
    pa, pb = a.load(), b.load()
    outside = [[False] * w for _ in range(h)]
    todo = deque([(x, y) for x in range(w) for y in (0, h - 1)] +
                 [(x, y) for y in range(h) for x in (0, w - 1)])
    while todo:
        x, y = todo.popleft()
        if not (0 <= x < w and 0 <= y < h) or outside[y][x] or pa[x, y] != pb[x, y]:
            continue
        outside[y][x] = True
        todo.extend(((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)))
    logo = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    pl = logo.load()
    for y in range(h):
        for x in range(w):
            if not outside[y][x]:
                pl[x, y] = pb[x, y] + (255,)
    return logo.crop(logo.getbbox())


def logo_with_plate(logo, text="PC PORT"):
    """The logo with the plate centred under it, 1 game pixel per pixel."""
    p = plate(text)
    w = max(logo.size[0], p.size[0])
    im = Image.new("RGBA", (w, logo.size[1] + 3 + p.size[1]), (0, 0, 0, 0))
    im.alpha_composite(logo, ((w - logo.size[0]) // 2, 0))
    im.alpha_composite(p, ((w - p.size[0]) // 2, logo.size[1] + 3))
    return im


def credit():
    return text_image("PORT BY TINAUT1986", TEXT_LIGHT, TEXT_SHADOW)


def fit_crop(bg, k, size, anchor_y):
    """Scale the scenery by k and cut size out of it, centred across, at anchor_y (0 top, 1 bottom)."""
    big = scaled(bg, k)
    w, h = size
    x = (big.size[0] - w) // 2
    y = int((big.size[1] - h) * anchor_y)
    return big.crop((x, y, x + w, y + h)).convert("RGBA")


def main():
    bg = Image.open(os.path.join(SRC, "title_background.png")).convert("RGB")
    screen = Image.open(os.path.join(SRC, "title_screen.png")).convert("RGB")
    logo = extract_logo(bg, screen)
    branded = logo_with_plate(logo)
    cred = credit()

    # Vertical capsule, 600x900: scenery at 5x (180 rows -> 900), logo at 2x.
    p = fit_crop(bg, 5, (600, 900), 0)
    big = scaled(branded, 2)
    p.alpha_composite(big, ((600 - big.size[0]) // 2, 220))
    c = scaled(cred, 2)
    p.alpha_composite(c, ((600 - c.size[0]) // 2, 900 - c.size[1] - 18))
    p.convert("RGB").save(os.path.join(ART, "grid_p.png"))

    # Horizontal capsule, 920x430: scenery at 3x, logo at 3x.
    g = fit_crop(bg, 3, (920, 430), 0.55)
    big = scaled(branded, 3)
    g.alpha_composite(big, ((920 - big.size[0]) // 2, 40))
    c = scaled(cred, 2)
    g.alpha_composite(c, (920 - c.size[0] - 14, 430 - c.size[1] - 10))
    g.convert("RGB").save(os.path.join(ART, "grid.png"))

    # Hero, 1920x620: scenery at 6x, bottom part (sky and the planet's surface), no logo
    # (Steam draws logo.png over it). The credit goes bottom right, above the strip the Deck hides.
    hero = fit_crop(bg, 6, (1920, 620), 0.8)
    c = scaled(cred, 3)
    hero.alpha_composite(c, (1920 - c.size[0] - 24, 620 - c.size[1] - 90))
    hero.convert("RGB").save(os.path.join(ART, "hero.png"))

    # Logo over the hero, 4x, transparent.
    scaled(branded, 4).save(os.path.join(ART, "logo.png"))

    # Icon, 256x256: the Vita bubble icon at 2x.
    scaled(Image.open(VITA_ICON).convert("RGBA"), 2).save(os.path.join(ART, "icon.png"))

    for name in ("grid_p", "grid", "hero", "logo", "icon"):
        im = Image.open(os.path.join(ART, name + ".png"))
        print(f"{name}.png {im.size[0]}x{im.size[1]}")


if __name__ == "__main__":
    main()
