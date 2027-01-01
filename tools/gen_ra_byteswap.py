#!/usr/bin/env python3
"""Generate port/generated/byteswap/ra_layout.c: where the 2- and 4-byte
scalars of the GBA memory RetroAchievements reads are, as runs of same-width
scalars.

Achievements are written against the GBA's bytes, little-endian. A big-endian
port (the Wii U) keeps its variables in host order, so the low byte of a u16
is the second one there, and the read callback
(platform/3ds/source/port_retroachievements_3ds.c) turns each byte's place
around inside its scalar with this table.

The IWRAM variables and their addresses come from port_ra_iwram_map.c
(tools/gen_ra_iwram_map.py), the EWRAM ones from platform/pc/ewram_symbols.ld,
and the types from DWARF, as tools/gen_rom_type_map.py does for the ROM.
Memory with no symbol (EWRAM used as scratch) is left as it is.

    python3 tools/gen_ra_byteswap.py [--check]

--check compares with the checked-in file instead of writing it (exit 1 if it
differs). Needs devkitARM (DEVKITARM or C:/devkitPro/devkitARM,
/opt/devkitpro/devkitARM). Run it again after gen_ra_iwram_map.py, or after a
change to the type of one of those variables.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_rom_type_map as romtypes  # noqa: E402
import gen_sram_byteswap as sram  # noqa: E402

ROOT = romtypes.ROOT
OUT = os.path.join(ROOT, "port", "generated", "byteswap", "ra_layout.c")
IWRAM_MAP = os.path.join(ROOT, "platform", "3ds", "source", "port_ra_iwram_map.c")
EWRAM_LD = os.path.join(ROOT, "platform", "pc", "ewram_symbols.ld")
EWRAM_BASE = 0x8000  # RetroAchievements' address of EWRAM
# EWRAM variables that file leaves out: one the headers reach by address, and one that is a variable
# of its own in the platform/pc builds (the read callback looks for it there).
EWRAM_EXTRA = [(0x37C00, "gHatchesOpened"), (0x37E00, "gEventsTriggered")]

# Unions the compiler's layout would get wrong: the game writes the sprite table as halfwords.
HALFWORDS = {"gOamData"}


def iwram_variables():
    """[(RA address, mapped size, name)]"""
    with open(IWRAM_MAP, encoding="utf-8") as f:
        found = re.findall(r"^\s*\{ (0x[0-9a-f]+), (\d+), (\w+) \},", f.read(), re.M)
    return [(int(a, 16), int(s), n) for a, s, n in found]


def ewram_variables():
    with open(EWRAM_LD, encoding="utf-8") as f:
        found = re.findall(r"^(\w+) = gEwram \+ (0x[0-9a-f]+);", f.read(), re.M)
    found = [(int(a, 16), n) for n, a in found]
    found += [v for v in EWRAM_EXTRA if v not in found]
    return [(EWRAM_BASE + a, None, n) for a, n in found]


def layouts(names):
    """{name: (size, ops)} of variables declared by the game's headers."""
    gcc, readelf = romtypes.devkitarm_bin("gcc"), romtypes.devkitarm_bin("readelf")
    # The two files that define the IWRAM variables, whole: their padding is declared nowhere else.
    body = ['#include "%s/src/globals%d.c"' % (ROOT.replace("\\", "/"), i) for i in (1, 2)]
    body += ['#include "event.h"']
    body += ['#include "structs/%s.h"' % h for h in ("bg_clip", "haze", "minimap", "save_file", "text", "connection")]
    body += ["__typeof__(%s) probe_%s;" % (n, n) for n in names]
    with tempfile.TemporaryDirectory() as workdir:
        src, obj = os.path.join(workdir, "probe.c"), os.path.join(workdir, "probe.o")
        with open(src, "w", encoding="utf-8") as f:
            f.write("\n".join(body) + "\n")
        flags = ["-g", "-gdwarf-4", "-O0", "-fno-common", "-w", "-Wno-implicit-function-declaration",
                 "-D__3DS__", "-DMZM_3DS", "-DNON_MATCHING=1", '-DMZM_PORT_VERSION="0"']
        flags += ["-I" + os.path.join(ROOT, d) for d in
                  ("port/generated/shadow", "", "include", "port", "port/generated", "port/ppu/include")]
        run = subprocess.run([gcc] + flags + ["-c", src, "-o", obj], capture_output=True, text=True)
        if run.returncode != 0:
            sys.exit("gcc failed:\n" + run.stderr[-3000:])
        dwarf = subprocess.run([readelf, "-wi", obj], capture_output=True, text=True).stdout
    dies = romtypes.parse_dwarf(dwarf)
    types = romtypes.Types(dies)
    found = romtypes.variables(dies)
    result = {}
    for name in names:
        size, _, ops = types.layout(found["probe_" + name])
        result[name] = (size, ops)
    for warning in sorted(types.warnings):
        print("warning:", warning, file=sys.stderr)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    variables = iwram_variables() + ewram_variables()
    layout = layouts([n for _, _, n in variables])
    ops = {}
    for address, mapped, name in variables:
        size, scalars = layout[name]
        if not size:
            sys.exit("no size for %s" % name)
        end = size if mapped is None else mapped
        if name in HALFWORDS:
            scalars = [(offset, 2) for offset in range(0, size, 2)]
        for offset, width in scalars:
            if offset + width <= end:
                ops[address + offset] = width
    ordered = sorted(ops.items())
    for (a, w), (b, _) in zip(ordered, ordered[1:]):
        if a + w > b:
            sys.exit("scalars overlap at 0x%05x" % b)
    runs = sram.runs_of(ordered)

    lines = ["/* Generated by tools/gen_ra_byteswap.py. Do not edit.",
             " * The 2- and 4-byte scalars of the memory RetroAchievements reads (its addresses:",
             " * IWRAM from 0, EWRAM from 0x8000), sorted, as runs. */",
             '#include "port_ra_byteswap.h"', "",
             "#ifdef PORT_ROM_SWAP", "const PortRaScalarRun gPortRaScalarRuns[] = {"]
    lines += ["    { 0x%05x, %d, %d }," % tuple(r) for r in runs]
    lines += ["};", "",
              "const unsigned gPortRaScalarRunCount = sizeof(gPortRaScalarRuns) / sizeof(gPortRaScalarRuns[0]);",
              "#endif", ""]
    text = "\n".join(lines)
    if args.check:
        try:
            current = open(OUT, encoding="utf-8").read()
        except OSError:
            current = None
        if current != text:
            sys.exit("%s is out of date: run tools/gen_ra_byteswap.py" % OUT)
        return
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote %s: %d variables, %d runs" % (OUT, len(variables), len(runs)))


if __name__ == "__main__":
    main()
