#!/usr/bin/env python3
"""Add the mzm-deck folder to Steam as a non-Steam game, with its library art.

Run it on the Deck (or any Linux PC with Steam) as the Steam user, with Steam CLOSED: Steam keeps
shortcuts.vdf in memory and writes it back when it exits, so an entry added while it runs is lost.

    python3 install_steam_shortcut.py [--dir ~/mzm-deck] [--name "..."] [--art DIR]

It backs up config/shortcuts.vdf and config/grid of every Steam account it touches (to
config/mzm-backup-<date>/), adds the shortcut (or updates the one with the same Exe), and copies
the art from make_art.py into config/grid under the shortcut's app id. Nothing else is changed.
To undo: restore the backed-up shortcuts.vdf, or remove the game from Steam (Manage > Remove).
"""
import argparse
import binascii
import glob
import os
import shutil
import struct
import time

STEAM_ROOTS = ["~/.local/share/Steam", "~/.steam/steam"]

# Binary VDF value types.
T_MAP, T_STR, T_INT, T_FLOAT, T_PTR, T_WSTR, T_COLOR, T_UINT64, T_END = 0, 1, 2, 3, 4, 5, 6, 7, 8


def read_cstr(data, pos):
    end = data.index(b"\0", pos)
    return data[pos:end].decode("utf-8", "surrogateescape"), end + 1


def parse_map(data, pos):
    """Returns ([(type, key, value)...], pos); keeps order and types so the file round-trips."""
    items = []
    while True:
        t = data[pos]
        pos += 1
        if t == T_END:
            return items, pos
        key, pos = read_cstr(data, pos)
        if t == T_MAP:
            val, pos = parse_map(data, pos)
        elif t == T_STR:
            val, pos = read_cstr(data, pos)
        elif t in (T_INT, T_FLOAT, T_PTR, T_COLOR):
            val = data[pos:pos + 4]
            pos += 4
        elif t == T_UINT64:
            val = data[pos:pos + 8]
            pos += 8
        else:
            raise ValueError(f"unknown binary VDF type {t} at {pos}")
        items.append((t, key, val))


def dump_map(items):
    out = bytearray()
    for t, key, val in items:
        out.append(t)
        out += key.encode("utf-8", "surrogateescape") + b"\0"
        if t == T_MAP:
            out += dump_map(val)
        elif t == T_STR:
            out += val.encode("utf-8", "surrogateescape") + b"\0"
        else:
            out += val
    out.append(T_END)
    return bytes(out)


def get(items, key):
    for t, k, v in items:
        if k.lower() == key.lower():
            return v
    return None


def shortcut_appid(exe, name):
    """The id Steam's own 'Add a Non-Steam Game' gives (and the one grid art is named after)."""
    return (binascii.crc32((exe + name).encode("utf-8")) & 0xFFFFFFFF) | 0x80000000


def make_entry(appid, name, exe, start_dir, icon):
    i32 = lambda n: struct.pack("<i", n)
    u32 = lambda n: struct.pack("<I", n)
    return [
        (T_INT, "appid", u32(appid)),
        (T_STR, "AppName", name),
        (T_STR, "Exe", exe),
        (T_STR, "StartDir", start_dir),
        (T_STR, "icon", icon),
        (T_STR, "ShortcutPath", ""),
        (T_STR, "LaunchOptions", ""),
        (T_INT, "IsHidden", i32(0)),
        (T_INT, "AllowDesktopConfig", i32(1)),
        (T_INT, "AllowOverlay", i32(1)),
        (T_INT, "OpenVR", i32(0)),
        (T_INT, "Devkit", i32(0)),
        (T_STR, "DevkitGameID", ""),
        (T_INT, "DevkitOverrideAppID", i32(0)),
        (T_INT, "LastPlayTime", i32(0)),
        (T_STR, "FlatpakAppID", ""),
        (T_MAP, "tags", []),
    ]


def steam_running():
    for cmdline in glob.glob("/proc/[0-9]*/cmdline"):
        try:
            with open(cmdline, "rb") as f:
                args = f.read().split(b"\0")
        except OSError:
            continue
        if args and os.path.basename(args[0]) in (b"steam", b"steamwebhelper"):
            return True
    return False


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=os.path.expanduser("~/mzm-deck"), help="the mzm-deck folder")
    ap.add_argument("--name", default="Metroid: Zero Mission (PC port)")
    ap.add_argument("--art", default=os.path.join(here, "art"), help="folder with make_art.py's PNGs")
    ap.add_argument("--even-if-steam-runs", action="store_true")
    args = ap.parse_args()

    if steam_running() and not args.even_if_steam_runs:
        raise SystemExit("Steam is running: close it first (it would overwrite shortcuts.vdf).")

    folder = os.path.abspath(os.path.expanduser(args.dir))
    launcher = os.path.join(folder, "mzm-deck.sh")
    if not os.path.isfile(launcher):
        raise SystemExit(f"{launcher} not found")
    exe, start_dir = f'"{launcher}"', f'"{folder}"'
    appid = shortcut_appid(exe, args.name)

    accounts = []
    for root in STEAM_ROOTS:
        accounts += glob.glob(os.path.join(os.path.expanduser(root), "userdata", "[0-9]*", "config"))
    accounts = sorted({os.path.realpath(a) for a in accounts})
    accounts = [a for a in accounts if not a.endswith("/0/config")]
    if not accounts:
        raise SystemExit("no Steam account found under userdata/")

    stamp = time.strftime("%Y%m%d-%H%M%S")
    for config in accounts:
        vdf = os.path.join(config, "shortcuts.vdf")
        grid = os.path.join(config, "grid")
        backup = os.path.join(config, f"mzm-backup-{stamp}")
        os.makedirs(backup)
        if os.path.exists(vdf):
            shutil.copy2(vdf, backup)
        if os.path.isdir(grid):
            shutil.copytree(grid, os.path.join(backup, "grid"))

        if os.path.exists(vdf):
            with open(vdf, "rb") as f:
                data = f.read()
            if data[0] != T_MAP:
                raise SystemExit(f"{vdf}: not a binary VDF")
            key, pos = read_cstr(data, 1)
            entries, _ = parse_map(data, pos)
        else:
            key, entries = "shortcuts", []

        os.makedirs(grid, exist_ok=True)
        icon = os.path.join(grid, f"{appid}_icon.png")
        entry = make_entry(appid, args.name, exe, start_dir, icon)
        for i, (t, k, v) in enumerate(entries):
            if t == T_MAP and (get(v, "Exe") == exe or get(v, "exe") == exe):
                entries[i] = (T_MAP, k, entry)
                action = "updated"
                break
        else:
            entries.append((T_MAP, str(len(entries)), entry))
            action = "added"
        # Steam numbers the entries 0, 1, 2...
        entries = [(t, str(i), v) for i, (t, _, v) in enumerate(entries)]

        with open(vdf + ".new", "wb") as f:
            f.write(bytes([T_MAP]) + key.encode() + b"\0" + dump_map(entries) + bytes([T_END]))
        os.replace(vdf + ".new", vdf)

        for src, dst in (("grid_p.png", f"{appid}p.png"), ("grid.png", f"{appid}.png"),
                         ("hero.png", f"{appid}_hero.png"), ("logo.png", f"{appid}_logo.png"),
                         ("icon.png", f"{appid}_icon.png")):
            shutil.copyfile(os.path.join(args.art, src), os.path.join(grid, dst))
        print(f"{config}: {action} '{args.name}' (app id {appid}), art in grid/, backup in {backup}")


if __name__ == "__main__":
    main()
