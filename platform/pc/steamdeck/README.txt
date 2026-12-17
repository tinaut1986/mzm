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

The options (aspect, display style, button mapping, assists): tap the
bottom-right corner of the screen, or press the right stick in (R3), or
SELECT + START. D-pad / stick to move, A to press, B back, L1/R1 change tab,
START closes. L1 + R1 + SELECT switches GPU / software renderer.

The save is mzm.sav in this folder, the settings mzm-pc.ini (WIDE at PIXEL
PERFECT X4 the first time), the log mzm-log.txt. Options in OPTIONS in
mzm-deck.sh win over mzm-pc.ini.

Save states: the SAVE STATES tab in the options (mzm-pc-data/states/).
RetroAchievements: OPTIONS > RETROACHIEVEMENTS > LOG IN; type the user and
the password (STEAM + X shows the keyboard). Only a token is kept.
Updates: UPDATES in the options; the game downloads the new package and,
after RESTART, mzm-deck.sh puts it in place and starts it again. Start the
game through mzm-deck.sh (as Steam does) for this to work.
