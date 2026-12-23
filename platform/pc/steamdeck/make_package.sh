#!/bin/bash
# Builds the Steam Deck folder (mzm-deck/) from the Linux build, in WSL: the binary, the
# launcher and Ubuntu's i386 SDL2 with the libraries SteamOS's /usr/lib32 lacks (checked on a
# Deck with SteamOS on 2026-12-17). No ROM: the player copies theirs in.
#   cd platform/pc && make && steamdeck/make_package.sh [OUT_DIR [TARBALL]]
# With TARBALL it also writes the folder as a .tar.gz (one top folder, mzm-deck/): the release
# asset the game's updater downloads (mzm-linux-vX.Y.Z.tar.gz; mzm-deck.sh unpacks it).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/../build/mzm-deck}"
rm -rf "$OUT"
mkdir -p "$OUT/lib"
cp "$HERE/../mzm-linux" "$HERE/mzm-deck.sh" "$HERE/README.txt" "$OUT/"
chmod +x "$OUT/mzm-linux" "$OUT/mzm-deck.sh"
for l in libSDL2-2.0.so.0 libsamplerate.so.0 libXcursor.so.1 libXi.so.6 libXrandr.so.2 libXrender.so.1 \
         libxkbcommon.so.0 libdecor-0.so.0; do
    cp -L "/usr/lib/i386-linux-gnu/$l" "$OUT/lib/"
done
# The Steam shortcut and its art (make_art.py's PNGs): steam-art/add_to_steam.sh adds the game.
mkdir -p "$OUT/steam-art"
cp "$HERE"/art/*.png "$HERE/install_steam_shortcut.py" "$HERE/add_to_steam.sh" "$OUT/steam-art/"
chmod +x "$OUT/steam-art/add_to_steam.sh"
if [ -n "$2" ]; then
    tar -czf "$2" --owner=0 --group=0 -C "$(dirname "$OUT")" "$(basename "$OUT")"
    echo "$2"
fi
echo "$OUT"
