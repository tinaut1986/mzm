#!/usr/bin/env python3
"""Compares the shot pairs a GPU build writes (--shot-pairs on the PC, mzm-shots.txt on the Vita):
fNNNNNN-gpu.ppm against fNNNNNN-ppu.ppm, in the GBA's 5-bit levels (the PPU writes v << 3, the
GPU v * 255 / 31). Prints one line per pair that differs and a summary; with --diff DIR, writes
a picture per differing pair (the GPU's frame, the differing pixels in magenta).

    python3 compare_shot_pairs.py SHOTS_DIR [--diff DIR] [--tolerance LEVELS]
"""
import argparse
import os
import re
import sys


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # P6, width, height, maxval, one whitespace, then the pixels.
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+(\d+)\s", data)
    if not m:
        raise ValueError(f"{path}: not a binary PPM")
    w, h = int(m.group(1)), int(m.group(2))
    return w, h, data[m.end():m.end() + w * h * 3]


def write_ppm(path, w, h, rgb):
    with open(path, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (w, h))
        f.write(bytes(rgb))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("shots")
    ap.add_argument("--diff", help="write a picture of each differing pair here")
    ap.add_argument("--tolerance", type=int, default=0, help="levels a channel may differ by (default 0)")
    args = ap.parse_args()

    names = sorted(n for n in os.listdir(args.shots) if re.fullmatch(r"f\d+-gpu\.ppm", n))
    if not names:
        print(f"No fNNNNNN-gpu.ppm in {args.shots}")
        return 2
    if args.diff:
        os.makedirs(args.diff, exist_ok=True)
    same = within = 0
    worst = []
    for name in names:
        ppu = os.path.join(args.shots, name.replace("-gpu.ppm", "-ppu.ppm"))
        if not os.path.exists(ppu):
            continue
        gw, gh, g = read_ppm(os.path.join(args.shots, name))
        pw, ph, p = read_ppm(ppu)
        if (gw, gh) != (pw, ph):
            print(f"{name}: sizes differ ({gw}x{gh} vs {pw}x{ph})")
            continue
        off = []
        maxd = 0
        for i in range(0, len(g), 3):
            d = max(abs((g[i + c] >> 3) - (p[i + c] >> 3)) for c in range(3))
            if d > args.tolerance:
                off.append(i // 3)
            maxd = max(maxd, d)
        if maxd == 0:
            same += 1
        elif not off:
            within += 1
        if off:
            xs = [i % gw for i in off]
            ys = [i // gw for i in off]
            print(f"{name[:-8]}: {len(off)} pixels off (max {maxd} levels), x {min(xs)}..{max(xs)} y {min(ys)}..{max(ys)}")
            worst.append((len(off), name))
            if args.diff:
                rgb = bytearray(g)
                for i in off:
                    rgb[i * 3:i * 3 + 3] = b"\xff\x00\xff"
                write_ppm(os.path.join(args.diff, name.replace("-gpu.ppm", "-diff.ppm")), gw, gh, rgb)
    total = same + within + len(worst)
    print(f"{total} pairs: {same} identical, {within} within {args.tolerance} levels, {len(worst)} more off")
    return 0 if not worst else 1


if __name__ == "__main__":
    sys.exit(main())
