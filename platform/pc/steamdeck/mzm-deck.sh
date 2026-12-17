#!/bin/bash
# Metroid: Zero Mission (PC build, GPU renderer) on a Steam Deck. Add this file to Steam as a
# non-Steam game; it runs from its own folder: mzm_eu.gba (or mzm_us.gba / mzm_jp.gba) and
# mzm.sav live here, the 32-bit SDL2 and the libraries SteamOS lacks in lib/.
# The game's settings (aspect, display style, button mapping...) are in its options: tap the
# bottom-right corner of the screen, or press the right stick in (R3), or SELECT + START. They are
# kept in mzm-pc.ini here. Options in OPTIONS below win over the file (platform/pc/README.md).
cd "$(dirname "$(readlink -f "$0")")" || exit 1
OPTIONS="--fullscreen --layout game-only"
# The first time: WIDE at PIXEL PERFECT X4 in play (style 3: 320x200 GBA px on the 1280x800 screen).
[ -f mzm-pc.ini ] || printf 'aspect_ratio=3\ndisplay_style=3\n' >mzm-pc.ini
export LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec ./mzm-linux $OPTIONS "$@" >mzm-log.txt 2>&1
