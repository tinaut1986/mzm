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
# The game's updater (UPDATES) downloads the new package to mzm-pc-data/update/ and, to install it,
# closes with code 42: this script unpacks it over this folder (never the ROM, the save or the
# settings: the package has none) and starts the new version. Files are moved into place, not
# written over, so this running script is not changed under its own feet.
export MZM_PACKAGE=1
UPDATE=mzm-pc-data/update/mzm-linux.tar.gz
apply_update() {
    [ -f "$UPDATE" ] || return 1
    rm -rf mzm-pc-data/update/new
    mkdir -p mzm-pc-data/update/new
    if ! tar -xzf "$UPDATE" -C mzm-pc-data/update/new --strip-components=1 ||
       [ ! -x mzm-pc-data/update/new/mzm-linux ]; then
        echo "The update could not be unpacked; the old version stays." >>mzm-log.txt
        rm -rf mzm-pc-data/update/new "$UPDATE"
        return 1
    fi
    (cd mzm-pc-data/update/new && find . -type f) | while read -r f; do
        mkdir -p "$(dirname "$f")"
        mv -f "mzm-pc-data/update/new/$f" "$f"
    done
    rm -rf mzm-pc-data/update/new "$UPDATE"
    return 0
}
while :; do
    # A new version: started with its own launcher.
    if apply_update; then exec ./mzm-deck.sh "$@"; fi
    ./mzm-linux $OPTIONS "$@" >mzm-log.txt 2>&1
    rc=$?
    [ "$rc" -eq 42 ] || exit "$rc"
done
