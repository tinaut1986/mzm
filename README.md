# Metroid: Zero Mission — Nintendo 3DS Port

<p align="center">
  <img src="screenshots/preview.png" alt="Metroid: Zero Mission 3DS Preview" width="400">
</p>

A native, hardware-accelerated Nintendo 3DS port of **Metroid: Zero Mission**, built from the C decompilation codebase.

One build works with the **EUR, USA or JAP** ROM: the region is detected when the ROM is loaded and the game adapts at runtime.

---

## Screenshots

### Nintendo 3DS

<p align="center">
  <b>Top screen: WIDE, and PIXEL PERFECT with the GBA frame</b><br>
  <img src="screenshots/top_gameplay_wide.png" alt="Top screen, WIDE gameplay" width="380">
  &nbsp;&nbsp;
  <img src="screenshots/top_gameplay_bezel.png" alt="Top screen, GBA frame and LCD filters" width="380">
</p>

<p align="center">
  <b>Title screen: WIDE, and WIDE + AI (the extra width drawn with generative art)</b><br>
  <img src="screenshots/title_wide.png" alt="Title screen, WIDE" width="380">
  &nbsp;&nbsp;
  <img src="screenshots/title_wide_ai.png" alt="Title screen, WIDE + AI" width="380">
</p>

<p align="center">
  <b>Gameplay: ORIGINAL, and WIDE (WIDE + AI looks the same here)</b><br>
  <img src="screenshots/aspect_gameplay_original.png" alt="Gameplay, ORIGINAL" width="380">
  &nbsp;&nbsp;
  <img src="screenshots/aspect_gameplay_wide.png" alt="Gameplay, WIDE" width="380">
</p>

<p align="center">
  <b>Cutscene: WIDE, and WIDE + AI (Chozo ruins)</b><br>
  <img src="screenshots/aspect_cutscene_wide.png" alt="Cutscene, WIDE" width="380">
  &nbsp;&nbsp;
  <img src="screenshots/aspect_cutscene_wide_ai.png" alt="Cutscene, WIDE + AI" width="380">
</p>

<p align="center">
  <b>Bottom screen: touch tabs</b><br>
  <img src="screenshots/bottom_map.png" alt="Bottom screen, MAP tab" width="240">
  &nbsp;
  <img src="screenshots/bottom_status.png" alt="Bottom screen, STATUS tab" width="240">
  &nbsp;
  <img src="screenshots/bottom_states.png" alt="Bottom screen, STATE tab" width="240">
  <br><br>
  <img src="screenshots/bottom_achievements.png" alt="Bottom screen, ACHIEVEMENTS tab" width="240">
  &nbsp;
  <img src="screenshots/bottom_options.png" alt="Bottom screen, OPTIONS tab" width="240">
</p>

### PS Vita

The Vita has one screen, so the 3DS's bottom-screen tabs open over the game: tap the
bottom-right corner of the touch screen. The gameplay shots all show the same spot of Brinstar.

<p align="center">
  <b>Title screen: WIDE + AI, and ORIGINAL</b><br>
  <img src="screenshots/vita_title_wide_ai.png" alt="PS Vita, title screen, WIDE + AI" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_title_original.png" alt="PS Vita, title screen, ORIGINAL" width="400">
</p>

<p align="center">
  <b>WIDE, PIXEL PERFECT X3 and X2</b><br>
  <img src="screenshots/vita_gameplay_x3.png" alt="PS Vita, WIDE, PIXEL PERFECT X3" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_gameplay_x2.png" alt="PS Vita, WIDE, PIXEL PERFECT X2" width="400">
</p>

<p align="center">
  <b>WIDE, PIXEL PERFECT 1:1: the whole room</b><br>
  <img src="screenshots/vita_gameplay_1x.png" alt="PS Vita, WIDE, PIXEL PERFECT 1:1" width="400">
</p>

<p align="center">
  <b>WIDE, SCALED (SHARP) and BLUR (SMOOTH): the screen's full height</b><br>
  <img src="screenshots/vita_gameplay_scaled.png" alt="PS Vita, WIDE, SCALED (SHARP)" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_gameplay_smooth.png" alt="PS Vita, WIDE, BLUR (SMOOTH)" width="400">
</p>

<p align="center">
  <b>ORIGINAL (the GBA's 240x160): PIXEL PERFECT X3, X2 and SCALED (SHARP)</b><br>
  <img src="screenshots/vita_original_x3.png" alt="PS Vita, ORIGINAL, PIXEL PERFECT X3" width="266">
  &nbsp;
  <img src="screenshots/vita_original_x2.png" alt="PS Vita, ORIGINAL, PIXEL PERFECT X2" width="266">
  &nbsp;
  <img src="screenshots/vita_original_scaled.png" alt="PS Vita, ORIGINAL, SCALED (SHARP)" width="266">
</p>

<p align="center">
  <b>Options: the menu, and DISPLAY (aspect and style)</b><br>
  <img src="screenshots/vita_ui_options.png" alt="PS Vita, OPTIONS tab" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_ui_display.png" alt="PS Vita, DISPLAY settings" width="400">
</p>

<p align="center">
  <b>MAP and STATUS</b><br>
  <img src="screenshots/vita_ui_map.png" alt="PS Vita, MAP tab" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_ui_status.png" alt="PS Vita, STATUS tab" width="400">
</p>

<p align="center">
  <b>Save states: the list, and a state's details</b><br>
  <img src="screenshots/vita_ui_states.png" alt="PS Vita, STATE tab" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_ui_state_details.png" alt="PS Vita, a save state's details" width="400">
</p>

<p align="center">
  <b>RetroAchievements: the list, and an unlock over the game</b><br>
  <img src="screenshots/vita_ui_achievements.png" alt="PS Vita, ACHIEVEMENTS tab" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_ra_notification.png" alt="PS Vita, an achievement unlock notice" width="400">
</p>

<p align="center">
  <b>The updater, and WHAT'S NEW (the notes of the releases newer than the installed one)</b><br>
  <img src="screenshots/vita_ui_updates.png" alt="PS Vita, UPDATES" width="400">
  &nbsp;&nbsp;
  <img src="screenshots/vita_ui_whats_new.png" alt="PS Vita, WHAT'S NEW" width="400">
</p>

---

## Features

### Top screen

- **60 FPS gameplay**, rendered by a custom PICA200 GPU renderer (`citro3d`/`citro2d`) for background tiles and sprites, with an automatic per-frame CPU fallback when the scene uses GBA PPU effects the GPU path does not cover (affine backgrounds, windows, mosaic).
- **Stereoscopic 3D** driven by the console's 3D slider, with multi-layer depth (HUD, platforms, Samus, background scenery).
- **Aspect ratio**: `WIDE`, `WIDE + AI` or `ORIGINAL`. `WIDE` shows more of what the game
  itself has around the GBA's frame. `WIDE + AI` also fills, in some scenes (the title screen, the
  intro), the parts the game never had with art made with a generative image AI; it is off unless
  chosen. The first time WIDE is on, the bottom screen explains this and asks which of the two to use.
- **Display style**: `PIXEL PERFECT` (1:1 pixel mapping) or `SCALED` (sharp scaling).
- **GBA LCD filters**: optional post-processing, each from `OFF` to `HIGH`:
  - **GBA COLOR**: colour correction that tones down the brightness boost of the original GBA picture.
  - **GBA GRID**: 1-pixel dark scanlines and a vertical LCD grille.
  - **VIGNETTE**: smooth darkening of the outer edges.
- **GBA FRAME**: a Game Boy Advance border around the picture, in `PIXEL PERFECT` and in `SCALED` + `ORIGINAL`. Not available in `WIDE`, which fills that border with the room.
- **HUD position**: `TOP BORDER` moves the HUD into the border outside the 240x160 picture (`PIXEL PERFECT`, not in `WIDE`), or `DEFAULT`.
- **Frame pacing**: `ADAPTIVE` (30 to 60 FPS as the console allows) or `LOCK 30`.
- Optional FPS counter and an auto-hide HUD option.

### Bottom screen

Five touch tabs (a sixth, `DEBUG`, only exists in debug builds):

- **MAP** — The area map in real time with zoom levels, browsing other areas with `<` / `>`, a follow-Samus toggle, and collectibles counts for the area being viewed.
- **STATUS** — Beams, bombs, suits and abilities, total item collection percentage, and downloaded map stations, localized into the game's seven languages. Tapping the item line opens a collectibles breakdown per area (Energy Tanks, Missiles, Super Missiles, Power Bombs), which can be spoiler-hidden. Holding an ability for half a second switches it on or off (or press SELECT on it in the pause status screen); it stays collected.
- **STATE** — Full-state save management (save states) with an open-ended slot list, room name, in-game stats, timestamp, and visual screenshot thumbnails. Supports instant save, load, overwrite, and delete.
- **ACHIEVEMENTS** — Dedicated RetroAchievements interface with unlock progress, timestamps, and on-demand badge art cached to the SD card. Account login through the *SETTINGS* modal.
- **OPTIONS** — Display settings modal (aspect, filters, frame, pacing), button remapping modal, in-app updater (*UPDATES*) with release notes viewer, and soft/hard reset buttons.
  - **THEME** — `MODERN` (default) or `CLASSIC`, which dresses the bottom screen as Zero Mission's own pause screens: the status screen's panels with Samus's wireframe, the green map grid and its frame. Its art is read from your ROM.

### Other

- **In-App Updater**: Check for updates and download/install new CIA releases directly on the console over Wi-Fi. Features a **WHAT'S NEW** release notes viewer to inspect changes before upgrading.
- **RetroAchievements**: Optional login, achievement list with badges, built on [rcheevos](https://github.com/RetroAchievements/rcheevos). The game is identified by the ROM's hash, so each region resolves to its own achievement set. Talks to `retroachievements.org` directly over the console's HTTP service, so it needs a network connection and an account.
- **Native audio** through the decompiled MZM sound engine, output on the 3DS DSP (NDSP).
- **Console optimization**: New 3DS 804 MHz CPU boost and L2 cache when available, plus frame pacing for Old 3DS and 2DS.
- **Settings and save data**: All saves, states, cached badges, and configuration files live next to the ROM on the SD card, not inside the app.

---

## Controls

Default mapping:

| Button | Action |
|---|---|
| A | Jump |
| B | Fire |
| X | Rapid fire (auto-fire while held) |
| Y | Quick morph (toggle Morph Ball in one press) |
| L / ZL | Aim |
| R / ZR | Arm missiles |
| Start | Pause |
| Select | Missiles |
| D-Pad / Circle Pad | Movement and aiming |

All ten buttons are remappable from **OPTIONS → CONTROLS**, to any of: `RAPID FIRE`, `QUICK MORPH`, `FIRE (B)`, `JUMP (A)`, `MISSILES (SELECT)`, `AIM (L)`, `ARM WEAPON (R)`, `PAUSE (START)` or `NONE`.

The C-Stick / New 3DS right analog can be set to `OFF`, aiming only (up/down), movement only (left/right), or all four directions.

Two extras beyond the original game:

- **Aiming with the mapped Aim button also enables diagonal aim**, which the GBA game cannot do.
- **On-screen numbers** (OPTIONS → DISPLAY → `SHOW FPS`, a corner of the top screen): five small lines in a dim box. The first is the game's own rate (green from 59, yellow from 50, red below); `L` is the logic's cost per tick in ms, `D` the renderer's CPU time and `G` the GPU's time per frame, and `S` the rate frames actually reach the screen.
- **Automatic bomb jump** (OPTIONS → CONTROLS → `AUTO BOMB JUMP`, on by default): in the Morph Ball, hold the bomb button and the port chains the bombs for you, timed so each one throws Samus higher than the last, to climb a shaft one finger at a time.
- **Automatic Space Jump** (OPTIONS → CONTROLS → `AUTO SPACE JUMP`, on by default): with Space Jump, hold the jump button in a spin and the port lifts and presses it on the frames the game accepts the next jump, so Samus climbs without tapping in rhythm.
- **Soft reset** works with the retail combo `A + B + Start + Select` and also with `L + R + Start + Select`.

---

## Installation

1. **Install the app**

   Download `mzm-3ds.cia` from the [Releases page](https://github.com/tinaut1986/mzm/releases)
   and install it with FBI or your preferred installer. Releases named **Beta**
   are pre-releases cut from a branch still being worked on; pick a plain
   **Release** for a stable build.

   Only a CIA is published. A `.3dsx` cannot declare its own memory budget, so
   it inherits whatever the Homebrew Launcher's host title has left — not enough
   for the 8&nbsp;MB ROM buffer plus the GPU buffers this port reserves. The CIA
   requests 64&nbsp;MB of its own.

2. **ROM placement**

   Create this directory and copy a clean, legally obtained GBA ROM into it. Any `.gba` filename works:

   ```text
   sdmc:/3ds/Metroid Zero Mission 3DS/
   ```

   | Region | Game code | SHA-1 |
   |---|---|---|
   | Europe | `BMXP` | `0fd107445a42e6f3a3e5ce8c865f412583179903` |
   | USA | `BMXE` | `5de8536afe1f0078ee6fe1089f890e8c7aa0a6e8` |
   | Japan | `BMXJ` | `096f07685a3dc9286e71aa0b761f233b5efa2fcd` |

   > **Note:** While all three region ROMs are verified to work and supported, the port was primarily developed and playtested from start to finish on real hardware using the **European (EUR)** version.

   If several region ROMs are present, the port picks one deterministically — **EUR first, then USA, then JAP**, and the alphabetically first filename within a region. Keep only the ROM you want to play, or rename the others.

   The ROM is read from the SD card at run time and is never packaged inside the executable.

3. **Audio setup**

   The sound needs your console's DSP firmware (`sdmc:/3ds/dspfirm.cdc`). If it is missing or damaged, the game says so on the bottom screen and offers to extract it from the console itself (A / EXTRACT); without it the game runs, silent. It is Nintendo's, so it is never part of a download. You can also dump it yourself: on Luma3DS, `L + Down + Select` → Rosalina menu → *Miscellaneous options* → *Dump DSP firmware*.

### Files the port creates

Everything lives inside the game folder (`sdmc:/3ds/Metroid Zero Mission 3DS/`); nothing is written to the SD root or elsewhere in `/3ds`:

- `mzm.sav` — the save file. It is shared by every region: if you switch ROMs, a language that the new ROM does not have is clamped to that region's default on load.
- `mzm3ds.ini` — settings (display, button mapping, C-Stick mode, bottom-screen state, RetroAchievements).
- `states/` — save states and visual thumbnails.
- `badges/` — cached achievement badge icons downloaded on-demand from RetroAchievements.
- `debug/` — logs (debug, RetroAchievements) and debug-menu captures (perf, scene recorder, dumps). Only appears in use with the logging/debug tools.
- `update/` — the CIA downloaded by the in-app updater (removed after a successful install).

---

## Building

### Requirements

- [devkitPro](https://devkitpro.org/) with `devkitARM`, `libctru`, `citro2d` and `citro3d`.
- 3DS portlibs used by the self-updater: `3ds-curl`, `3ds-mbedtls`, `3ds-zlib` (`dkp-pacman -S 3ds-curl 3ds-mbedtls 3ds-zlib`).
- `makerom` and `bannertool` for `.cia` packaging.

### Build commands & Helper Scripts

We provide interactive and automated scripts for Linux and Windows:

- **Linux / macOS**:
  ```sh
  ./build_3ds.sh              # Launches the interactive arrow-key build assistant
  ./build_3ds.sh --mode prod  # Builds production CIA package
  ./build_3ds.sh --ftp 192.168.1.50 # Builds and uploads via FTP (defaults to debug mode)
  ```
- **Windows**:
  ```cmd
  build_3ds.bat               # Launches the interactive build assistant
  build_3ds.bat --mode prod   # Builds production CIA package
  build_3ds.bat --ftp 192.168.1.50
  ```

Alternatively, you can invoke `make` directly:

```sh
cd platform/3ds
make clean && make -j$(nproc)
```

Outputs land in `platform/3ds/`: `mzm-3ds.cia` and `mzm-3ds.elf`. The `cia` and
`elf` targets build just one of them. There is also a `3dsx` target, but it is
not built by default and not distributed — see the installation note above.

### Tools: Layer Workbench

An in-browser visual inspection and tuning tool for the port's stereoscopic 3D layers:

- **Linux / macOS**: `./run_workbench.sh`
- **Windows**: `run_workbench.bat`

Runs a local web server at `http://127.0.0.1:8731/` and opens your browser. It includes three modes:
- **MAP**: Inspect any of the game's 315 rooms layer-by-layer (BG0–BG3) and adjust block depths, syncing automatically to `port/gpu/port_layer_fixes.inc`.
- **SPRITES**: Visual catalogue of all primary and secondary sprites with thumbnails to configure forced 3D depth tiers (`port/gpu/port_sprite_depth.inc`).
- **REC**: Inspect on-device scene recording dumps (`mzm-rec.bin`) frame-by-frame.

See [tools/layer-workbench/README.md](tools/layer-workbench/README.md) for full usage instructions and shortcuts.

### Tools: Screenshot Processing

Helper script to convert raw console dumps or Luma3DS screenshots to web-ready PNGs for the repository:

```sh
python3 tools/process_screenshots.py --import-dir /path/to/dumps_or_screenshots/
```

See [screenshots/README.md](screenshots/README.md) for full import instructions and expected dimensions.

### Region

`REGION=any` is the default and produces the single binary described above. The other values pin the decomp's compile-time region choices, which also restricts that build to one region's ROM — useful for bisecting a region-specific problem:

```sh
make REGION=any        # one binary for EUR/USA/JAP (default)
make REGION=eu         # or us, jp
```

### Debug tools

```sh
make clean && make DEBUG_TOOLS=1
```

Adds the bottom-screen `DEBUG` tab and its touch-activated diagnostic tools menu (screen/state dump, scene recorder, atlas dump, log mark, instant kill, warp, equipment editor). Production builds have no source-level path to them.

For renderer selection, diagnostics flags and the rest of the build options, see [platform/3ds/README.md](platform/3ds/README.md).

---

## Known issues

- Sound is silent until the DSP firmware is on the SD card; the game offers to extract it (see Installation).
- Behavioural differences against the original game are collected in [KNOWN_DIFFERENCES.md](KNOWN_DIFFERENCES.md).

---

## Credits & Acknowledgments

This port is made possible thanks to the work of multiple open-source projects:

- **[metroidret/mzm](https://github.com/metroidret/mzm)** — The decompilation project of *Metroid: Zero Mission*, providing the reverse-engineered C source code.
- **[EstebanPdN / zelda-tmc-3ds](https://github.com/EstebanPdN/zelda-tmc-3ds)** — The Nintendo 3DS port of *The Minish Cap*, whose platform architecture, 3DS frontend implementation, and Citro2D/Citro3D presentation pipeline served as the initial foundation for this port.
- **[devkitPro](https://devkitpro.org/)** — For providing the homebrew toolchain, `libctru`, `citro2d`, and `citro3d`.
- **VirtuaPPU** by Mathéo Vignaud — Upstream base for the software GBA Picture Processing Unit.
- **[RetroAchievements](https://retroachievements.org/)** — For the achievement set and the API this port talks to.

---

## License

This project is licensed under the terms of the GNU General Public License v3.0 (GPL-3.0-or-later). See [LICENSE](LICENSE) for the full license text and [THIRD-PARTY-LICENSES.md](THIRD-PARTY-LICENSES.md) for upstream and third-party notices and attributions.
