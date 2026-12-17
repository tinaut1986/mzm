#!/bin/bash
# Metroid: Zero Mission (PC build, GPU renderer) on a Steam Deck. Add this file to Steam as a
# non-Steam game; it runs from its own folder: mzm_eu.gba (or mzm_us.gba / mzm_jp.gba) and
# mzm.sav live here, the 32-bit SDL2 and the libraries SteamOS lacks in lib/.
# Change the options in OPTIONS below (see platform/pc/README.md, "Options").
cd "$(dirname "$(readlink -f "$0")")" || exit 1
# WIDE at PIXEL PERFECT X4 in play (style 3: 320x200 GBA px on the 1280x800 screen).
OPTIONS="--fullscreen --layout game-only --wide --style 3"
export LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec ./mzm-linux $OPTIONS "$@" >mzm-log.txt 2>&1
