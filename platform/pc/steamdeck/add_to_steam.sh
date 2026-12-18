#!/bin/bash
# Adds this folder to Steam as a non-Steam game, with its art, from Game Mode or over SSH.
# Steam keeps shortcuts.vdf in memory and writes it back when it exits, and in Game Mode the
# session starts it again at once. So: ask Steam to shut down, wait for that process to end,
# and write the shortcut before the restarted Steam reads it (it needs seconds; this takes
# a tenth of one). Steam comes back by itself in Game Mode; in Desktop Mode start it again.
HERE="$(cd "$(dirname "$0")" && pwd)"
old=$(pgrep -f "steamrt64/steam -srt-logger-opened" | head -1)
if [ -n "$old" ]; then
    steam -shutdown >/dev/null 2>&1 &
    while kill -0 "$old" 2>/dev/null; do sleep 0.05; done
fi
python3 "$HERE/install_steam_shortcut.py" --dir "$HERE/.." --art "$HERE" --even-if-steam-runs
