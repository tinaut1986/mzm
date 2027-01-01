# PC reference build (Linux and Windows)

A build of the port for 32-bit x86 Linux and Windows, used as a **reference**:
it runs the same game code as the 3DS port, renders with the same software PPU
(`port/ppu`), and is deterministic, so two builds fed the same input can be
compared frame by frame. It exists for the Wii U port (issue #39): a big-endian
build is checked against this one long before Cemu or a console are involved.
The window, keyboard and controller go through SDL2, which a Wii U frontend
can use too.

The bottom screen is the 3DS one (`port/ui/port_bottom_ui.c`, shared), drawn
in software (`port/ui/port_draw2d_soft.c`). The sound engine is the C
translation of the assembly (`port/audio`, see below). None of the 3DS-only
features are here: save states, RetroAchievements, FTP
(`source/port_hooks_pc.c` and `source/port_services_pc.c` answer for them as
"off" / "not available"). The updater is only on the Wii U (below).

With a window, the frames are drawn by the **GPU renderer** (OpenGL 3.3, see "GPU renderer"
below), which also brings the WIDE view; the software PPU stays for `--ppu`, the frames the GPU
renderer does not take, and every run that writes a trace or pictures, so the reference stays
the reference.

## Sound

The engine's assembly (`port/asm/audio_internal.s`, `asm/soundcode.s`) is ARM
code; the 3DS assembles it, the PC uses its C translation,
`port/audio/port_audio_engine.c`, written to give the same result bit for bit.
It runs as on the GBA, once per frame from the game loop, so it is part of the
deterministic run and of the trace (`snd`). `port/port_mzm_audio_glue.c` (shared
with the 3DS) adds the PSG channels and turns each mixdown into 16-bit stereo;
`source/audio_pc.c` queues it to SDL at the engine's rate. `--mute` keeps the
engine running without a device; `--wav PATH` records it.

The 3DS can check the C translation against the assembly while it plays:
`make DEBUG_TOOLS=1 AUDIO_LOCKSTEP=1` in `platform/3ds` wraps every routine,
runs both on the same memory and writes any difference to
`debug/audio-lockstep.txt` (`port/audio/port_audio_lockstep.c`).

## Build

Both builds are made from Linux or WSL.

```sh
# once: 32-bit SDL2 and the MinGW cross-compiler
sudo dpkg --add-architecture i386 && sudo apt update
sudo apt install gcc-multilib libsdl2-dev:i386 gcc-mingw-w64-i686

cd platform/pc
./fetch_sdl2_mingw.sh            # once: SDL2 for MinGW, into ~/.cache/mzm
make -j                          # -> mzm-linux
make -j OS_TARGET=windows        # -> mzm-windows.exe + SDL2.dll
```

`fetch_sdl2_mingw.sh` downloads SDL2's MinGW package from SDL's GitHub
releases and checks it against `sdl2_mingw.sha256`.

### Wii U

The same sources with devkitPPC, wut and devkitPro's SDL2 for Wii U, built
from devkitPro's MSYS2 shell (issue #39, `docs/wiiu-big-endian-plan.md`):

```sh
dkp-pacman -S wut wut-tools wiiu-sdl2 wiiu-pkg-config wiiu-curl wiiu-mbedtls   # once
make -j OS_TARGET=wiiu           # -> mzm-wiiu.rpx and mzm-wiiu.wuhb
```

The Wii U updates itself (`source/port_updater_console.c`, the UPDATES tab on the
GamePad): it reads this repository's releases like the 3DS updater, takes the
general `vX.Y.Z` releases and the Wii U only `wiiu-vX.Y.Z` ones
(`docs/release-notes/README.md`), downloads the `.wuhb` to
`wiiu/apps/mzm/mzm-wiiu.wuhb.part` and puts it in the place of
`mzm-wiiu.wuhb` once whole; the new version runs from the next launch. Its
settings are in `updater.ini` in that folder; the game's own settings (the GamePad
Options) in `mzm-wiiu.ini`. The build's version comes from
git as on the 3DS (`make print-version OS_TARGET=wiiu`); the CI passes
`CHANNEL=beta` for betas.

Save states are the 3DS's (`docs/3ds-save-states.md`), from the GamePad's SAVE STATES tab, kept in
`wiiu/apps/mzm/states/`. Their files are big endian: they do not load on the other consoles, nor
those consoles' on the Wii U. The link adds the globals' brackets to wut's linker script
(`wiiu/state-brackets.sed`, result in `build/wiiu/`) and then runs `tools/gen_state_vars.py`, so
the build needs `python3` on the PATH.

On the SD card, `wiiu/apps/mzm/` holds the ROM (`mzm_eu.gba`, `mzm_us.gba`,
`mzm_jp.gba` or `mzm.gba`: any region, see "Regions" below), and the game
writes `mzm.sav` and `mzm-log.txt` (stdout and stderr, each line timed)
there. The game is on the TV and the bottom-screen UI on the GamePad, whose
touch screen is the stylus (`source/screens_pc.c`). A `mzm-replay.txt` in that
folder (a replay, with its `save` file next to it) drives the game instead of
the controls, on screen; its saves go to `replay-run/` and it writes
`mzm-trace.txt`, which compares with a PC trace of the same replay run with
`--bottom` (`compare_traces.py --cross-endian`).

RetroAchievements on the Wii U is the code the other platforms use
(`platform/3ds/source/port_retroachievements_3ds.c`), over the same curl as the updater, with the
console's own keyboard for the login. Achievements are written against the GBA's little-endian
bytes, so `port_ra_memory.c` turns each byte's place around inside its variable with
`port/generated/byteswap/ra_layout.c` (`tools/gen_ra_byteswap.py`; run it again after changing the
type of a variable it covers). To check it, `--dump` the same replay on `linux` and `linux-ppc`
and compare the `ra_N.bin` files: only host pointers, code, save checksums and what the game
copies past the end of its tables may differ. `tools/ra-mock-server.py` is a server with made-up
achievements; the debug build uses the address in `debug/ra-host.txt`. Cemu closes if that address
refuses the connection, and its recompiler can lose bytes of a `realloc` the first times it runs
(a garbled header in a request); neither is the game's.

GX2 reads a 16-bit texture's halfwords little-endian, with red in the low bits (no endian swap):
`port_gpu_wiiu.c` converts every texel it writes.

The Wii U debug build (`make OS_TARGET=wiiu DEBUG_TOOLS=1`, never published)
records every run played by hand into `debug/session-NNN/` on the SD card:
`start.sav` (the `mzm.sav` it started from), `input.txt` (the buttons, a
replay that starts from that save) and `trace.txt`, written out every 600
frames (GamePad touches are not recorded). ZL+ZR (or both sticks pressed in)
saves a snapshot into the session:
`snap-NN-frame-F/` with `top.ppm`, `bottom.ppm` and the memory dumps of
`--dump`, a `[Debug] Snapshot` line in the log and a comment in `input.txt`.
It keeps the previous run's log as `mzm-log-previous.txt` and does not check
for updates at launch. A tester's session replays on Cemu by copying
`input.txt` as `mzm-replay.txt` and `start.sav` next to it; its trace then
matches the session's except the GamePad column on the frames after a
snapshot (the notice). It never connects to anything by itself, so a tester's
Wii U can stay off the Internet.

Cemu runs either file (`Cemu.exe -g mzm-wiiu.rpx`; the SD card is Cemu's
`sdcard` folder). What differs from the PC builds: no address-range
reservation (wut puts only the code at 0x02000000, every data address is at
0x10000000 and above), the PPU renders on the three cores (a thread pinned to
cores 0 and 2 beside the main one on core 1, as the 3DS does with its cores)
with its per-thread line buffers as a copy per render thread, picked by the
stack pointer, since an RPX has no thread-local storage, the 64-bit atomics in `source/wiiu_support.c`, `-O2`,
and the TV window skips its buffer swap (`SDL_WINDOW_WIIU_PREVENT_SWAP`) so
that the two windows wait for one screen refresh, not two. The link goes
through a response file (Windows' command-line limit).

On Cemu its traces match x86 (the Kraid area and the Ridley fight replays,
every frame). Speed there: the game logic takes under 1 ms a frame and the
PPU most of the rest (the Ridley fight, the heaviest scene measured, 9-12 ms);
the intro, the title screen, the demos, the Kraid area and the Ridley fight
with its spawn cutscene all run at the GBA's 59.7 fps. Not measured on a
console yet.

### PS Vita

`make OS_TARGET=vita` (from WSL, VitaSDK in `~/vitasdk` with its SDL2) builds
`mzm-vita.vpk`: the ELF, `eboot.bin` (vita-elf-create, vita-make-fself), a
`param.sfo` (title ID `MZMV00001`, `ATTRIBUTE2=12` for the extra memory) and
the icon and LiveArea in `vita/sce_sys`. The ROM and `mzm.sav` live in
`ux0:data/mzm/` (`source/vita_support.h`), with `mzm-log.txt`, the run's
output; `mzm-replay.txt` there plays instead of the controls, as on the Wii U.
The game is alone on the screen, integer-scaled (x3, 720x480), for now; the
bottom-screen UI has no place on it yet. Circle is A and Cross is B (by
position, as on the GBA), L/R the shoulders, START and SELECT themselves. The
clocks go to 444/222/222/166 MHz. Sound runs at 48 kHz, resampled from the
engine's rate (the Vita's audio ports take a few fixed rates).

`python platform/pc/vita_install.py <ip> [--rom mzm_eu.gba] [--launch]`
installs it through VSA (the owner's Vita app; it opens VSA through its
developer plugin when the web server does not answer) and copies a ROM when
the console has none.

On a PCH-1000 (2026-12-11) the title screen keeps 60 fps with the game thread
at 58% of a core, but walking in Brinstar runs at about 38 fps: 83% of the
time is the software PPU on one core (`mode1_composite_line_pass` 57%,
`virtuappu_mode1_render_text_bg_line` 19%, `mode1_alpha_blend` 7%). The GPU
renderer (docs/gpu-renderer-common.md) is meant to take that away; spreading
the PPU over the spare cores, as the Wii U does, would be the stopgap.

## Regions

One binary plays the EU, US and JP ROMs: no `REGION_*` is defined, so the game
picks each region's behaviour from the ROM's header at runtime (`gRomRegion`,
`include/region.h`), as the 3DS's default `REGION=any` build does. A big-endian
host needs the region's type map (`port/generated/byteswap/rom_type_map_<region>.c`,
made by `tools/gen_rom_type_map.py` from `mzm_<region>.map` and
`mzm_<region>_baserom.gba`). With the US and JP ROMs, every replay below gives the
same trace on x86 and PowerPC (`--cross-endian`), as with the EU one; the
replays were recorded on the EU ROM but reach the same rooms on the others.

## Play

```sh
./mzm-linux --rom ../../mzm_eu_baserom.gba          # on WSL the window shows through WSLg
mzm-windows.exe --rom ..\..\mzm_eu_baserom.gba      # SDL2.dll next to the .exe
```

Arrows, Z = A, X = B, A = L, S = R, Enter = START, Backspace or right Shift =
SELECT, hold Tab = fast forward, Esc = quit. A game controller works too.
`mzm.sav` is read and written in the current directory (`--save-dir` changes
it). It is the GBA's save file byte for byte, on any host (a big-endian one
converts it as it reads and writes it, `port/port_sram_swap.c`), so a save
from an emulator, a cartridge or the 3DS port can be copied in as it is.

### The second screen

F2 cycles how the game and the bottom screen are shown (`--layout` picks the
first one):

| Layout | |
|---|---|
| `stacked` | one window, the game above the bottom screen, like a 3DS (default) |
| `side` | one window, side by side |
| `two-windows` | a window each, like a Wii U's TV and GamePad |
| `game-only` | the game alone |

The mouse on the bottom screen is the stylus (click, drag). The tabs work as on
the 3DS; what needs a 3DS service (save states, achievements, updates) shows as
empty or does nothing.

### The options overlay and the settings file

In the `game-only` layout the bottom screen opens over the game, as on the PS Vita: a click or a
tap in the window's bottom-right corner, F1, the right stick pressed in (R3) or SELECT + START
together. The game waits while it is open. Mouse or finger on it, or the buttons: the d-pad or
the left stick moves the focus, A presses, B goes back (or closes it), L1 / R1 change tab,
START, F1 or Esc close it; on the map the d-pad scrolls. A tap outside it closes it too. Its
OPTIONS > DISPLAY page has what the PC does: language, aspect, display style, hide spoilers.

A run someone plays keeps the settings in `mzm-pc.ini` next to the binary (`SDL_GetBasePath`):
the aspect and style, the button mapping and C-stick (OPTIONS > CONTROLS), the assists, the last
tab, full screen and GPU / PPU. It is read when the window opens and written when the overlay
closes and after F3, F4, F5 or F11. The options on the command line win over it. A run that
replays, traces, writes pictures or taps by itself (`--replay`, `--trace`, `--shot`, `--dump`,
`--bottom-shot`, `--tap`, `--test`, `--shot-pairs`, `--bottom`) neither reads nor writes it,
and keeps the fixed buttons; `--no-settings` does the same for any run.

The buttons go through the mapping by slot (`port/port_input.c`), as on the 3DS and the Vita:

| Slot | Controller | Keyboard |
|---|---|---|
| A, B, X, Y | A, B, X, Y | Z, X, C, V |
| L, R | L1, R1 (LB, RB) | A, S |
| ZL, ZR | L2, R2 (the triggers) | Q, W |
| START, SELECT | START, SELECT (BACK) | Enter, Backspace |

The right stick is the 3DS's C-stick (OPTIONS > CONTROLS > C-STICK). L1 + R1 + SELECT switches
between the GPU and the PPU, L1 + R1 + START cycles the aspect.

### Save states, RetroAchievements and updates (Linux)

The Linux build (the Steam Deck package) has three more things from the consoles, only in a run
someone plays (the same runs that use `mzm-pc.ini`): replays, traces and pictures never see
them, so the traces stay the same. Their files go to `mzm-pc-data/`, in the folder the game is
started from (next to `mzm.sav`). The Windows build has none of them yet.

- **Save states**, as on the PS Vita: the SAVE STATES tab, with slots and a picture of each.
  `mzm-pc-data/states/`. The variables are found by name after the link
  (`tools/gen_state_vars.py`), between the brackets `linux/save-state-brackets.ld` puts around
  the game's data and bss.
- **RetroAchievements** (rcheevos, as on the 3DS and the Vita): OPTIONS > RETROACHIEVEMENTS.
  The login asks for the user and the password in a box drawn over the game (a keyboard, or on
  the Steam Deck STEAM + X for the on-screen one); only the token is kept, in `mzm-pc.ini`.
  Achievement notices are drawn at the top of the window.
- **Updates**, as on the Wii U and the Vita: UPDATES checks the GitHub releases, takes the
  general tags (`vX.Y.Z`) and the Linux ones (`linux-vX.Y.Z`), and downloads the package
  (`.tar.gz`) to `mzm-pc-data/update/` (a `.part` until it is complete). RESTART saves and quits
  with code 42; `steamdeck/mzm-deck.sh` unpacks the update over the folder and starts the game
  again. Only a game started by `mzm-deck.sh` (it sets `MZM_PACKAGE`) downloads.
  `tools/update-mock-server.py --tarball` serves a fake release to try it.

These use libcurl, opened at run time (`libcurl.so.4`, which SteamOS has): without it there are
no achievements or updates, and the rest works. Building needs the curl headers
(`libcurl4-openssl-dev`; `CURL_HEADERS=` to point elsewhere).

### GPU renderer and WIDE

In a window the game is drawn by the common GPU renderer (`port/gpu`, the half every console
shares) and its OpenGL backend (`source/port_gpu_gl.c`, `source/gl_support.c`;
`docs/gpu-renderer-common.md`, step 8). It needs an OpenGL 3.3 core context (any GPU of the last
ten years, Mesa's llvmpipe included); without one every frame comes from the PPU, as before.
The GL functions are loaded through SDL, so nothing more is linked or shipped.

| Key | |
|---|---|
| F3 | aspect: ORIGINAL, WIDE, WIDE + AI (the generated scene art) |
| F4 | display style: PIXEL PERFECT (the largest whole scale that fits), the same one to four steps smaller, down to X1 (in play only), SCALED, BLUR |
| F5 | GPU / PPU |
| F11, Alt+Enter | full screen |
| F1 | the options overlay (game-only layout) |

WIDE shows the world past the GBA frame, as much as the window holds at the style's scale
(`PortPc_WideMargins` in `source/screens_pc.c`), up to 520 GBA px a side and 320 above and
below. With the game alone in a window: a Steam Deck's 1280x800 shows 8 GBA px more a side at
PIXEL PERFECT X5, 40 and 20 at X4, 93 and 53 at X3, 200 and 120 at X2, and at X1 the whole
screen (520 and 320: most rooms whole); a 1920x1080 screen 40 at X6. At X1 the HUD and the
banners are drawn at X2, as on the PS Vita's 1:1. A step the window has no room for (the same
scale as the one before) is skipped. Stacked, the
game's row is the bottom screen's width: 40 more a side. `mzm-pc.ini` keeps them (above);
`--original`, `--wide`, `--wide-ai` and `--style N` set them for one run.

To check the renderer against the PPU, `--shot-pairs N DIR` writes, every Nth frame the GPU
draws, its picture and the PPU's of the same frame (`fNNNNNN-gpu.ppm`, `-ppu.ppm`, and with
WIDE `-gpu-wide.ppm`); `compare_shot_pairs.py DIR` compares them in the GBA's 5-bit levels:

```sh
./mzm-linux --rom ROM --replay replays/eu_new_game_walk.txt --window --layout game-only \
    --shot-pairs 60 /tmp/pairs && python3 compare_shot_pairs.py /tmp/pairs --tolerance 1
```

On a Steam Deck the Linux build runs at 60 fps with the GPU (2.3-2.6 ms a frame, WIDE X4
included). SteamOS has the 32-bit Mesa and glibc in `/usr/lib32` but no 32-bit SDL2: put
Ubuntu's i386 `libSDL2-2.0.so.0` and the libraries `ldd` reports missing (libsamplerate,
libXcursor, libXi, libXrandr, libXrender, libxkbcommon, libdecor) in a `lib` folder next to
`mzm-linux` and start it with `LD_LIBRARY_PATH=lib ./mzm-linux --fullscreen --layout game-only`.
`steamdeck/make_package.sh` builds that folder with a launcher (`mzm-deck.sh`), and its
`steam-art/add_to_steam.sh`, run on the Deck, adds it to Steam as a non-Steam game with library
art (`steamdeck/make_art.py` makes the PNGs; `install_steam_shortcut.py` backs up
`shortcuts.vdf` and `grid/` first).

Every 10 seconds the log has the frame rate and where the time goes (`logic`, the game and
collecting the GPU frame; `GPU draw`, read-back included; `present`). The GPU's frames leave the
trace's picture checksum at 0 (`--gpu --trace`); the game's state is the same either way.

## Options

| Option | |
|---|---|
| `--rom PATH` | ROM to load (EU, US or JP; default: the first of `mzm_eu.gba`, `mzm_us.gba`, `mzm_jp.gba`, `mzm.gba`, `baserom.gba`) |
| `--scale N` | window scale (default 3) |
| `--headless` | no window |
| `--window` | show the window even with `--replay` or `--frames` |
| `--frames N` | run N frames, then exit; implies `--headless` |
| `--test [N]` | `--frames N` (default 300), tapping A every 40 frames to get through the menus |
| `--replay FILE` | feed the input from FILE; runs to its last line unless `--frames` is given |
| `--record FILE` | write the input of this run as a replay |
| `--trace FILE` | one state line per frame (`-` = stdout) |
| `--shot N PATH` | write frame N as a PPM image (repeatable) |
| `--dump N DIR` | write frame N's raw GBA memory (`ewram_N.bin`, `io_N.bin`, ...), the sprites, sprite set and events, and that memory as RetroAchievements reads it (`ra_N.bin`, the GBA's byte order on any host), into DIR |
| `--layout NAME` | first screen layout: `stacked`, `side`, `two-windows`, `game-only` |
| `--bottom` | run the bottom-screen UI even without a window |
| `--bottom-shot N PATH` | write frame N's bottom screen (320x240) as a PPM image (repeatable) |
| `--tap N X Y` | touch the bottom screen at (X, Y) on frame N, for three frames (repeatable) |
| `--save-dir DIR` | where `mzm.sav` lives; replay and trace runs default to a new empty directory, so they always start from a blank save |
| `--load-save FILE` | start from a copy of FILE as `mzm.sav` (in the run's save directory) |
| `--mute` | no sound device (the engine still runs) |
| `--wav PATH` | also write the sound to a WAV file |
| `--quiet` | no progress lines |
| `--ppu` | draw every frame with the software PPU (F5 switches) |
| `--gpu` | draw with the GPU even with `--trace`, `--shot` or `--dump`, which otherwise use the PPU |
| `--original`, `--wide`, `--wide-ai` | start in ORIGINAL, WIDE or WIDE + AI |
| `--style N` | display style: 0 PIXEL PERFECT, 3 to 6 one to four steps smaller, 1 SCALED, 2 BLUR |
| `--fullscreen` | full screen |
| `--window-size WxH` | the main window's size in pixels (`1280x800`: a Steam Deck's screen) |
| `--no-settings` | neither read nor write `mzm-pc.ini` |
| `--shot-pairs N DIR [FIRST LAST]` | every Nth GPU frame (FIRST..LAST), also the PPU's picture (above) |

A frame is one VBlank. Without a display, the VCOUNT/DISPSTAT registers
advance one scanline per read instead of following a clock, so a run never
depends on timing. On a crash the program prints the return addresses; resolve
them with `addr2line -f -e mzm-linux <addresses>` (or the `.exe`).

## Replays

Plain text, one change per line; the keys hold until the next line:

```
# comment
0     -           no keys
120   START
124   -
1450  RIGHT+A     names joined by '+' (A B SELECT START RIGHT LEFT UP DOWN R L)
1500  0x011       or a hex GBA key mask
```

A line `save FILE` makes the replay start from that save (a path relative to
the replay; the same as `--load-save`).

`replays/eu_new_game_walk.txt` starts a new game on the EU ROM and walks around
the first room; `replays/eu_title_demos.txt` leaves the title screen alone, so
the attract demos play; `replays/eu_pause_map.txt` adds the map and status
screens to the walk. `replays/eu_area_<area>.txt` resume a save in Kraid,
Norfair, Ridley, Tourian, Crateria and Chozodia and move around for a while;
`replays/eu_boss_<boss>.txt` fight Kraid, Ridley, Mother Brain and Mecha
Ridley; `replays/eu_cutscene_<name>.txt` go through a door or ride an elevator
that plays a cutscene (Kraid rising, before the Ruins Test, Mecha Ridley sees
Samus, the Mother Brain close-up, entering Tourian, Ridley landing, Ridley in
space); `eu_cutscene_escape_ship.txt` takes the escape ship to the credits and
the final screen, `eu_cutscene_gunship.txt` the gunship off Zebes. `--record`
writes the same format, so a recorded run replays as is.

### Saves for replays

`replays/saves/eu_new_game.sav` is what the walk leaves (file A, a new game).
The others were made from it with `tools/mzm_save.py`, which edits a save:

```sh
python3 tools/mzm_save.py show replays/saves/eu_kraid.sav
python3 tools/mzm_save.py doors --area ridley          # the area's doors and their rooms
python3 tools/mzm_save.py warp IN.sav OUT.sav --area ridley --door 29 --items all     --event GRAVITY_SUIT_OBTAINED
python3 tools/mzm_save.py warp IN.sav OUT.sav --area brinstar --door 57 --items all --y 639
```

`warp` makes file A resume in the room of a door, Samus where that door lets
her out (or at `--x`/`--y`: an elevator's door is the shaft under its pad), with
every item and the events asked for, and writes the checksums back. The rest
of the game state is a new game's (no events, nothing collected): bosses are
there, Ridley only with `GRAVITY_SUIT_OBTAINED`. It needs devkitARM (it reads
the save's layout from its gcc) and runs on the Windows side here.

## Traces

```
frame keys mode sub area room x y energy fc16 | fb vram bgpal objpal oam snd | ewram iwram io [| bottom]
```

- **values**: game variables read as numbers.
- **neutral hashes**: the rendered frame, VRAM, palettes, OAM and the sound
  (`snd`: the 8-bit PCM buffers the engine mixed into, `gMusicInfo.soundRawData`).
  VRAM, palettes and OAM are hashed as `u16` values (what they hold on any
  host, see `port/port_gba_mem.h`), the frame as pixel values, the sound as
  bytes, so these mean the same on a big-endian host.
- **host hashes**: raw EWRAM, IWRAM and I/O bytes (without the DMA address
  registers, which hold host pointers in the port). Their layout follows the
  host byte order, so they only compare builds of the same byte order.
- **bottom**: the 320x240 bottom screen, as pixel values, only on runs where
  the bottom-screen UI runs (see below).

```sh
make replay-check          # the same replay twice: the build is deterministic
python3 compare_traces.py expected.txt actual.txt [--cross-endian]
```

The bottom-screen UI only runs when something shows it (a layout with it,
`--bottom`, `--bottom-shot`): drawing the map reads game data, so a trace with
it on is not comparable to one with it off. For example, the five tabs, by
tapping the tab bar (icons centred at x = 19, 53, 87, 121, 155, y = 13):

```sh
./mzm-linux --replay replays/eu_new_game_walk.txt --frames 1700 --trace t.txt \
  --tap 1600 53 13 --bottom-shot 1610 status.ppm --tap 1620 87 13 --bottom-shot 1630 states.ppm
```

A run fed by a replay or writing a trace takes the UI's clock (12:00 at the
first frame), timer and battery from the frame count, so its bottom screen is
the same at any hour and on any host. The Options footer prints the commit
(`PC-<hash>`), so traces of two different commits differ from the frame that
tab opens.

`compare_traces.py` prints the first frame and column that differ; with
`--cross-endian` it ignores the host hashes. `--dump` on that frame, in both
builds, shows which bytes.

**Linux vs Windows.** Both are little-endian x86, so the same replay gives
byte-identical traces, host hashes included. A difference means the platform
layer or the compiler changed what the game does. Finding the first ones fixed:
the BG and OBJ palettes not being one block (`port/port_gba_mem.c`), the
Windows heap sitting inside the GBA address ranges, and MinGW's Microsoft
bitfield layout.

## Memory layout notes

`port_resolve_addr()` reads any value in 0x02000000-0x0A000000 (and the SRAM
window) as a GBA address. So:

- the program image is linked at 0x20000000 (the i386 default, 0x08048000, is
  inside the ROM range);
- `main_pc.c` reserves the free parts of those ranges at startup, allocates the
  ROM buffer itself (`Platform_PC_AllocRom`; on Windows the C heap can sit at
  0x02000000), and refuses to run if a GBA-memory buffer, the ROM or the stack
  ended up inside them.
