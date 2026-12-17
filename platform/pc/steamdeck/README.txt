Metroid: Zero Mission, PC build with the GPU renderer, for the Steam Deck

1. Copy your ROM into this folder as mzm_eu.gba (or mzm_us.gba / mzm_jp.gba).
2. Over SSH or in Konsole: steam-art/add_to_steam.sh adds it to Steam with
   its art (it restarts Steam; a backup of your shortcuts goes to
   userdata/<id>/config/mzm-backup-<date>/). Or by hand, in
   Desktop Mode: Steam > Games > Add a Non-Steam Game to My Library > Browse,
   pick mzm-deck.sh in this folder (file type: All Files), Add Selected Programs.
3. Back to Game Mode, start it from the library (Non-Steam). Controls: the
   controller template "Gamepad" (A = A, B = B, L1/R1 = L/R, Start, Select).
   To quit: the Steam button > Exit game.

The save is mzm.sav in this folder, the log mzm-log.txt. To change WIDE / the
display style, edit OPTIONS in mzm-deck.sh (--wide, --wide-ai, --style 0..4,
--ppu for the software renderer).
