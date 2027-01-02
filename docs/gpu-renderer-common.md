# One GPU renderer for every console

The 3DS draws the game with its own GPU renderer (`platform/3ds/source/port_gpu_renderer.c`):
GBA tiles decoded once into an atlas, every BG layer kept in a wrapping layer map, sprites as
quads, BLDCNT and the windows on the GPU, the WIDE view, the BG3 haze. The PC, the Wii U and the
coming PS Vita port draw with the software PPU (`port/ppu`) instead. This plan splits the 3DS
renderer into a part every console shares and a small part per graphics API, so the Wii U and
the Vita draw through their GPUs too and get the WIDE view with it.

Branch: `feat/common-gpu-renderer`. The 3DS must look and perform exactly as before at every
step; it is checked on the console (`tools/mzm-link`) before the branch is merged.

**Keep this file current.** After every step, update "Steps" (what is done, what was found)
and "Next": a compacted or new session starts from here.

## How to resume

- Worktree: `D:\Users\Tinaut1986\Source\Repos\mzm-gpu-common` (branch above, off
  `release/v0.8.8`). Local commits only; pushing follows the owner's rules (CLAUDE.md).
- 3DS build: `python tools/build_3ds.py --mode debug --no-clean -j 12` (and `--mode prod` once
  per step). One object alone, from `platform/3ds` in Git Bash with
  `DEVKITPRO=/c/devkitPro DEVKITARM=/c/devkitPro/devkitARM`:
  `make DEBUG_TOOLS=1 $PWD/build/ui/port/gpu/port_gpu_collect.o` (absolute target path).
- 3DS check: New 3DS `192.168.1.145`, Old 3DS `192.168.1.143`, the game open with
  DEBUG -> HERRAMIENTAS -> FTP SERVER. `--install <ip>` installs and relaunches;
  `tools/mzm-link/mzm-link.py --ip <ip> wait|state|press|keys|frames|shot|run`. Save states do
  not survive a new build. From the title: A (JUGAR), A, A (file B, a new game), then A twice
  through the intro text, about 1500 frames in all, to reach Brinstar's first room. Compare the
  top-screen shot and the overlay (fps, `D` = draw ms) with the previous build's.
- PS Vita: `192.168.1.137`. VSA's web API on `:8080` installs VPKs (`PUT /api/fs/put`, then
  `POST /api/app/install`, see `Repos/VSA/tools/vsa.py`); the `vsa_dev` plugin on `:1340` takes
  screenshots, presses buttons, launches and kills apps (`Repos/VSA/tools/vsadev.py`).
  VitaSDK is in WSL at `~/vitasdk` (SDL2, vitaGL, vita2d); `Repos/RSDKv5-vita` is a working
  Vita port by the same owner to copy the VPK packaging and deploy scripts from.
- PC reference build: `platform/pc`, `make` / `make OS_TARGET=windows` from WSL. With a window
  it draws with OpenGL (step 8); `--ppu` for the software PPU.

## Where the line goes

The renderer already runs in two halves (`Port_GpuRenderer_CollectFrame`, CPU only, may run
while the GPU still draws the previous frame; `Port_GpuRenderer_DrawFrame`, inside the frame).
The cut follows them, with one difference: anything that *decides* what is drawn moves to the
common half, anything that *talks to the GPU* stays per console.

| Common (`port/gpu/`) | Per console (backend) |
|---|---|
| `CanRenderFrame` (which frames the GPU path takes) | Texture and render-target objects |
| VRAM change stamps, palette stamps and hashes | Uploading staged atlas slots (3DS: swizzle + cache flush) |
| Tile cache: keys, hash table, slot decode into a staging buffer | Drawing a list of quads, batching |
| Layer-map bookkeeping: which cells to redraw and from which slot | Redrawing layer-map cells into their target |
| Item collection: BG layers, sprites (affine too), scene pictures and sprites | Blend states: opaque, GBA alpha (EVA/EVB), darken by constant alpha |
| Sort keys, depth tiers, window visibility per item | Fx on BG tiles (brighten, darken, palette fade) if the API can |
| WIDE view geometry (`ComputeWideView`, `ComputeSceneWideView`), room masks as rects | Scissor (window inside/outside passes) |
| Haze: which tiles, per-line shifts | Haze ripple target and blit |
| Power-bomb flash geometry | Stereo eyes (3DS only), the bezel, presentation |
| Depth tiers (`port_stereo_depth`, `port_cutscene_depth`, `port_layer_fixes`, `port_sprite_depth_oam`) | |

The result of the common half is one frame description (`PortGpuFrame`): the sorted item list,
the layer-map cell ops, the haze tiles and shifts, the affine BG2 quad, the WIDE margins and
masks, the backdrop colour and the frame's blend parameters. A backend draws exactly that.

## Neutral types

The common half must not see citro2d. Today a `DrawItem` holds a `C2D_Image` (a `C3D_Tex*` and a
`Tex3DS_SubTexture*`), so:

- **Textures** are named, not pointed at: `PORT_GPU_TEX_ATLAS`, `PORT_GPU_TEX_LAYER(bg)`,
  `PORT_GPU_TEX_AFFINE_BG2`, `PORT_GPU_TEX_SCENE_PIC`, `PORT_GPU_TEX_SCENE_SPRITE`. The backend
  maps a name to its own object.
- **Sub-rectangles** are texel rects (`x, y, w, h` in the texture's texels). The backend turns
  them into UVs with its own conventions (the 3DS keeps its eighth-of-a-texel tie shift and its
  flipped V; see `ATLAS_UV_TIE_SHIFT`).
- **Atlas texels** are staged as RGBA5551 in plain row order, 8x8 per slot. The 3DS backend
  swizzles each staged slot into the tiled layout as it copies it in (`AtlasApplyStaged`), which
  today the decode does; other backends upload the rows as they are.
- **Fx** that an API cannot do per draw (the 3DS does brighten, darken and the palette fade in
  the texture combiner) are asked for through a capability flag: without it the common half
  decodes BG tiles with the effect applied, as it already does for OBJ tiles.

## Steps

Each step builds the 3DS (debug and production), the PC and the GBA ROM, and keeps the 3DS
picture identical.

1. **Neutral item types** (done): texture handles and `PortGpuSubtex` in `DrawItem`; the 3DS
   backend converts them to citro2d's.
2. **Linear staging** (done): the decode writes plain rows; the swizzle is in the 3DS upload.
3. **Split the file** (done): `port/gpu/port_gpu_collect.c` (common) and
   `platform/3ds/source/port_gpu_renderer.c` (the citro2d backend), with
   `port/gpu/port_gpu_internal.h` between them and `port/gpu/port_gpu_platform.h` for the clock
   and the perf recorder. The state the two halves share is still the old file's statics, made
   global and declared in the internal header (`sDrawItems`, `sLmOps`, `sHazeTiles`...); folding
   them into one frame struct is a cleanup for later. Checked on a New 3DS and an Old 3DS: same
   picture, same frame times.
4. **The PC builds the common half** (done): everything the renderer draws from moved to
   `port/gpu/`: the depth modules (`port_stereo_depth`, `port_cutscene_depth`,
   `port_layer_fixes` and their `.inc` lists, `port_sprite_depth_oam`, `port_sprite_depth.inc`,
   `port_affine_subtile.h`), `port_wide_view`, `port_haze` (was `port_haze_3ds`), the scene
   pictures and sprites, the OAM tags (`port_hud_oam`, `port_overlay_text_oam`), the public
   `port_gpu_renderer.h`, and `port_gpu_game.c`: the game-state queries the renderer makes
   (screen origin, cutscene stage, tanks, door depth and tunnel, WIDE layer divisors, close-up),
   cut out of the 3DS's `port_ppu_mzm.c` with their `PortPpuMzm_` names. Tools, docs and the
   affine probe follow the new paths; the layer workbench's Spanish files only had paths changed.
   - The scene pictures and sprites paint "paint textures" the backend gives them
     (`PortGpu_PaintTexCreate/Update/Delete` in `port_gpu_platform.h`), texels in PICA order.
   - The PC compiles and links all of it, with `platform/pc/source/port_gpu_null.c` as the
     backend (nothing calls the renderer there yet). The real WIDE and overlay hooks replaced
     the PC's stubs in `port_hooks_pc.c`; the replay trace (`eu_new_game_walk`, 2551 frames) is
     identical to the build before the split, so game logic did not move.
   - `make -C platform/3ds test` passes. Not run here: the workbench's wasm parity check
     (needs emscripten) and `tools/guard_port.py check` (needs upstream fetched). The only
     `src/` change is a path inside a guarded comment in `src/sprite.c`.
   - Checked on both consoles: same picture. Old 3DS draw time read 6.2 ms in a different spot
     of the first room than the 5.7 ms before; measure both builds in the same spot if in doubt.
   - Found on the way: the step 3 commit alone does not build the PC (`platform_gpu_3ds.h` began
     including `port_gpu_platform.h`, not on the PC's include path); this step fixes it.
5. **The Vita boots** (done, 2026-12-11): `make OS_TARGET=vita` in `platform/pc` builds
   `mzm-vita.vpk` (title ID `MZMV00001`) with the software PPU; `platform/pc/vita_install.py`
   installs it through VSA. On the console: intro, title, file select and Brinstar, the
   controls (Circle = A, Cross = B), sound at 48 kHz resampled (the thread runs; not heard
   yet). Details in `platform/pc/README.md`, "PS Vita". Speed: the title at 60 fps, Brinstar
   walking at ~38 fps, the software PPU 83% of the game thread (one core). Not there yet: the
   bottom-screen UI (options, WIDE...), an updater, a `vita-vX.Y.Z` tag kind (ask the owner
   first), the LiveArea pictures are placeholders made from the 3DS banner and a screenshot.
6. **A GXM backend for the Vita** (in progress). Decided 2026-12-11: raw SceGxm, not
   `SDL_RenderGeometry`. The GBA alpha blend is `src*EVA + dst*EVB` with EVA and EVB apart;
   the 3DS does it with a constant blend colour, which SDL cannot set and GXM does not have.
   With our own shaders it is free: the fragment program writes `rgb*EVA` and `alpha = EVB`,
   blended `ONE, SRC_ALPHA`. The alpha test becomes `discard`, the 3DS texenv fades
   (`rgb*A + B`) two uniforms, so ONE program (`tex * mul + add`, alpha = `mul.a`) with three
   blend variants (opaque, GBA, alpha) draws everything, the flat rectangles included (they
   sample a white texel with `mul = 0`). SDL stays for the sound only.
   - `platform/pc/source/vita_gxm.c/.h`: the device (memory, display queue, render targets,
     shader patcher, a per-frame arena, Cg compiled on the console by
     `ur0:data/libshacccg.suprx` and cached by source hash in `ux0:data/mzm/shaders/`), a C
     port of `Repos/RSDKv5-vita/RSDKv5/RSDK/Graphics/Vita/VitaGxm.cpp`. Shipping the `.gxp`
     files in the VPK (`app0:shaders/`, as RSDKv5-vita does) is for later.
   - `platform/pc/source/frontend_vita.c`: `frontend_pc.h` on GXM (display) and sceCtrl
     (buttons), in place of `frontend_sdl.c` + `screens_pc.c` on the Vita.
   - `platform/pc/source/port_gpu_vita.c`: the backend, replacing `port_gpu_null.c` there. Linear
     textures (no swizzle): the atlas RGBA5551, layer maps and haze targets RGBA8.
   - `platform_pc.c`: on a frame `CanRenderFrame` takes, `CollectFrame` instead of the PPU, and
     the frontend draws it (`Frontend_PresentAndPace(NULL, ...)`); other frames go through the
     PPU and are drawn as one texture.
   - **First results on the console (2026-12-11)**: intro, title, file select and Brinstar
     drawn by the GPU at 60 fps (300 of 300 frames; the PPU managed ~38 walking), WIDE included.
     The frame is composed at 1:1 in a 512x256 canvas (the GBA frame at 136,48) and scaled
     once onto the screen like the PPU's picture; scaling each tile by 3.4 rounded tile edges
     on their own and differed from the PPU by a pixel along many edges. Against the PPU
     (L+R+SELECT switches, `vsadev screen` both, diff): no pixel off by more than 7/255, all
     of it the 5-to-8-bit expansion (the PPU writes `v<<3`, the GPU `v*255/31`).
   - **Options on the Vita** (`frontend_vita.c`): a tap in the bottom-right corner (96 px) of
     the touch screen opens the 3DS's bottom-screen UI (`port/ui`) over the game at twice its
     size; the game waits meanwhile (`Frontend_HoldsGame`: `platform_pc.c` presents the same
     frame again). By touch, or by buttons (`Port_BottomUI_Nav*` in `port_bottom_ui.c`, not
     built on the 3DS): every box `DrawButtonBox` draws is a control, minus the ones a modal
     covers (their border pixel changed); the d-pad / stick moves a yellow focus frame to the
     nearest control that way, Circle presses it, L / R change tab, Cross taps the screen's
     CLOSE / BACK / CANCEL (or closes the overlay), START closes it; on the map the d-pad
     drags. A new page starts on its top-left control, a confirmation on CANCEL. Settings and
     the last tab go to `ux0:data/mzm/mzm-vita.ini` (`port_services_pc.c`; the Wii U now too, step 7; the PC
     still saves nothing, so replays stay independent of it). OPTIONS > DISPLAY leaves out
     what the Vita does not do (`PortUi_DisplayOptionUsable`): SHOW FPS, GBA COLOR / GRID /
     VIGNETTE, HUD POSITION, AUTO-HIDE HUD (one screen), GBA FRAME, FRAME PACING. Checked on
     the console, buttons only.
     OPTIONS > CONTROLS remaps the Vita's buttons: the mapping, the actions and the assists
     moved from the 3DS to `port/port_input.c` (+ `port_auto_bomb.c`, `port_auto_space_jump.c`,
     `port_charge_pull.c`), which both consoles feed by slot; the Vita's face buttons take the
     3DS's slots by position (Circle A, Cross B, Triangle X, Square Y) and are drawn as their
     symbols, ZL / ZR read N/A, the right stick is the C-stick. Saved at once in
     `mzm-vita.ini` (btn_map_*, cstick_mode). The list scrolls by d-pad, the picker opens on
     the current action, a closed page gives the focus back to its button. Checked on the
     console (remap, save, reset, Circle as A at the title); a remapped button in play was not.
     CONTROLS > CONFIRM chooses which of Circle and Cross accepts (`confirm_cross`; until
     chosen, the system's enter button): that one is slot A, in menus, in play and in the
     overlay, the other one B and back.
     Save states (2026-12-11): the 3DS's format-4 states, by variable name
     (`platform/3ds/source/port_save_state.c` and its three companions, built into the Vita).
     `platform/pc/vita/mzm-vita.ld` is VitaSDK's linker script plus the brackets around the
     decomp's globals; the link runs `tools/gen_state_vars.py` on the ELF. Thumbnails from the
     PPU frame (`port_state_thumb_soft.c`, 200x120 RGB565, drawn by `Draw2D_SoftImage565`).
     `ux0:data/mzm/{states,update,debug}` are made at boot (`Port_Paths_Ensure`, which now
     accepts an existing folder: the Vita's mkdir does not say EEXIST). The state list is
     d-pad navigable (`NavStateListMove`), its details open on LOAD. Checked on the console:
     save in play with a thumbnail, load from the title, the player's mzm.sav untouched.
     UPDATES (2026-12-11): `platform/pc/source/port_updater_console.c` (was
     `port_updater_wiiu.c`) serves both consoles: `vita-vX.Y.Z` and `vX.Y.Z` tags, the `.vpk`
     asset, libcurl + OpenSSL over SceNet. 2026-12-15: the running app cannot replace its own
     eboot.bin (0x8001000D, Sonic Mania's v0.5.0/v0.5.1 failure), so the VPK is unpacked into
     `ux0:data/mzm/update/pkg`, the game installs its helper (Metroid Zero Mission Updater,
     MZMU00001, `platform/pc/vita/helper/main.c`, in the VPK as `app0:helper/`; the system
     installer code is VSA's, `platform/pc/vita/pkg/`), opens it and closes; the helper installs
     the package over the game with the promoter and opens it; the game removes the helper at the
     start after that one (2027-01-02: in the run the helper opened, it sent the system to the home screen). Not an uninstall plus a fresh install as Sonic Mania's helper does: when the game
     opened the helper, `scePromoterUtilityDeletePkg` on the game kills the helper too (seen on the
     owner's 3.60; launched by hand, the same helper did it fine), so the LiveArea is NOT refreshed
     by an update (VitaShell's "Refresh LiveArea" does it). If the helper cannot be installed, the
     message says to install `ux0:data/mzm/update/mzm-vita.vpk` with VitaShell. Checked on the
     console against `tools/update-mock-server.py --vpk` (use a Python the firewall lets in: the
     owner's `Python310`, not `C:\Python314`): v0.9.0-dev -> v9.9.9, prompt, download, helper,
     install, game back with the new version, helper uninstalled, `ux0:data/mzm` intact. Logs:
     `mzm-log.txt` and the helper's `update-log.txt` in `ux0:data/mzm`. The version: the tag or `<release>-dev+<hash>`, as the Wii U; WSL's git
     cannot read this worktree, so a local build says `PC-unknown` unless given
     `PORT_VERSION=...`. Not done: a Vita job in `build-release.yml` and the `vita-` tag kind
     in `docs/release-notes/README.md`, so no release carries a VPK yet.
     Samus's close-up drawn behind the room (fixed 2026-12-11, `port_gpu_vita.c`): with the
     close-up's forced window, the outside pass used `SCE_GXM_REGION_CLIP_INSIDE`, and the GXM
     region clip works in 32-pixel tiles while the frame sits at (136, 48): the pass drew
     BG1/BG2 over the face. Now the outside is four strips, and every pass also cuts its tile
     quads exactly to its rect (`sQuadClip`); without a scissor there is one pass, not two.
     Shot pairs at f1170 / f1260: 0 pixels more than one level off.
     Left: the CONTROLS button still says C-STICK.
   - Display styles on the Vita: PIXEL PERFECT X3 (style 0), X2 (3) and 1:1 (4), then SCALED
     (1) and BLUR (2). Styles 3 and 4 exist only on the Vita: the clamp and the cycle are in
     `port_services_pc.c`, the names come from `PortUi_DisplayStyleName` (NULL elsewhere:
     the 3DS stub in `port_ui_platform_3ds.c`), the scale from `StyleScale()` in
     `port_gpu_vita.c`. WIDE margins (`port_wide_view.c`, `__vita__`): 22/0 SCALED (3.4x
     fills 960), 40/10 X3, 120/56 X2, 360/192 1:1 (the whole 960x544 in GBA pixels). Sprites
     stay alive out to twice the margin (`Port_WideMarginSubPixelX/Y`), so enemies show
     across the room at 1:1 (checked). Bigger margins needed, Vita only:
     - layer maps of 1024x1024 (`LM_W/LM_H`, `port_gpu_internal.h`) and a 2-word coverage
       mask (`COV_WORDS`) in `CollectBgLayer`; 512x256 repeated the room in a 2x2 mosaic;
     - a full layer-map pass when the 9-bit scroll register wraps (`regWrapped`): with more
       than 64 columns/rows every cell moves then, which the incremental steps miss;
     - HUD sprites keep the GBA's own OAM wrap (the minimap sits at y -6, which a 192-px
       bottom margin read as y 250).
     The Vita draws the HUD in the view's corners: energy/ammo (GBA x < 176) shifted left by
     the margin, the minimap right (`port_gpu_vita.c`, `hudOverMasks`); `src/hud.c` now
     publishes the HUD's OAM count on every port, not only the 3DS. Checked on the console
     in WIDE and ORIGINAL for all three; shot pairs (X3 WIDE, 27) identical inside the frame.
     `vsadev screen` grabs the live framebuffer and shears scrolling frames (two Samuses, a
     slanted pillar): not a rendering bug; use the shot pairs to judge.
   - Sprites in the WIDE view outside the 3DS (fixed 2026-12-11, seen at 1:1: the ship's
     wing 512 px off, enemies drawn away from their floors): the game code's WIDE hooks
     were `__3DS__`/`MZM_3DS` only -- the position tags (`Port_Wide_NoteSlots` in
     sprite.c, particle.c, projectile_util.c, pause_screen.c), the frame reset and the
     keep-alive in the margins. They now build on every port (`PORT_NATIVE`); the keep-alive
     does nothing where no GPU frame is drawn (`Port_WideMarginSubPixelX/Y` are 0), so the
     PC replays stay identical. Ridley in space's WIDE ship is `__3DS__ || __vita__ || __WIIU__ ||
     PORT_PC_GL` (it moves how the ship is drawn; it starts only when `PortWide_MarginX/Y` are
     not 0, and on the PC they are 0 while the PPU draws, so the traces stay identical). And the tags only
     reach the renderer through `Port_Wide_MergeTags`, which the 3DS calls from its OAM
     merge (port_bios.c); `platform_pc.c` now passes the live tags before each GPU frame.
     Debugging aid: with WIDE the shot pairs also write `fNNNNNN-gpu-wide.ppm` (the whole
     view), and `mzm-shots.txt` takes `N FIRST LAST` for a frame range, or `door N`: every Nth
     frame of each door transition met in play (after a second of play, for 90 frames), to
     catch one after loading a save state; a frame the GPU refused writes `-ppuonly.ppm`.
   - Samus's close-up at 1:1 (fixed 2026-12-11): the close-up decompresses its graphics over
     VRAM 0x9000-0xDFFF, and BG1/BG2 (char base 0x4000) take ~360 margin tiles from
     0x9000-0xAFFF, which only 1:1 reaches: rocks and ceiling came out scrambled. The game
     keeps those tiles in EWRAM 0x1E000 until stage 12 puts them back, so while
     `PortPpuMzm_CloseUpRoomTilesSaved()` holds, `BgTileOffset` in port_gpu_collect.c sends
     BG1/BG2 tiles there (offsets past VRAM, with chunks of their own in the VRAM diff), and
     tiles from 0xB000 (not kept) read as transparent. BG3 in the margins stays black, as
     designed for the close-up (its tiles are not kept anywhere). The test is the cutscene's
     own state (GM_INGAME, close-up number, stage <= 12), not the room's bg0Prop:
     BG_PROP_CLOSE_UP is LZ77 | 1, which any room with an LZ77 BG0 has, so keying on it sent
     BG1/BG2 to EWRAM in the attract demos and the title too.
   - Attract demos and the title after them at 1:1 (fixed 2026-12-12): rooms with the BG3 haze
     (the demos' lava and water rooms) write one `sHazeRowDelta` entry per row of the view,
     544 at 1:1, but the array (HAZE_RT_H) held 256. The rows past it landed on the atlas's
     `sStageIndex` (next in memory), so slots looked already staged and their decoded tiles
     never reached the atlas: other rooms' tiles everywhere, until the next reset. The Vita's
     haze target is now 1024x576 (HAZE_MAX_TILES 124x71) and `sHazeRows` is clamped to
     HAZE_RT_H. The Vita's atlas is 1024x1024 (16384 slots) and MAX_DRAW_ITEMS 24576, as
     headroom for the 1:1 view. Note: the PC Makefile has no header dependencies; after
     editing a header (`port_gpu_internal.h`), `rm -rf build/vita` or objects disagree on sizes.
     To check a layer map against VRAM, `sLmTarget[l].mem.cpu` is readable from the CPU.
   - Scene pans when the picture fits (fixed 2026-12-11, seen at 1:1 in the intro and title):
     ComputeSceneWideView used to hold the view's shift once a fitting picture was centred, so
     the whole view followed the game's pans (the intro's 16 px and 96 px pans, the title's
     ~100 px one), though at 1:1 the picture is all on screen already. A fitting axis now stays
     on the picture and only adds back up to SCENE_SHAKE_PX (3) of the game's scroll, so shakes
     still show. Applies to every console (the 3DS's fitting pans stop too).
   - WIDE + AI on the Vita: ASPECT cycles ORIGINAL -> WIDE -> WIDE + AI as on the 3DS
     (`Port_Config_Cycle3DSAspectRatio`, `port_services_pc.c`). The 3DS's one-time question
     (WIDE or WIDE + AI) is asked the first time WIDE is on: `sWideAiAsked` starts false on
     the Vita (true on the PC), `frontend_vita.c` opens the overlay for it, the answer is
     saved at once, and the focus starts again at the top of the page. Checked on the
     console with the buttons. The generated pictures are compiled in.
     Checked on the console: the title fills the screen with its generated art, plain WIDE
     shows black sides. The Wii U gets it with step 7 (before it, the software PPU drew it,
     which has no WIDE at all).
   - Shaders compile on the console (`ur0:data/libshacccg.suprx`, present on the owner's
     Vita), but the VPK ships them compiled (`platform/pc/vita/shaders/`, loaded from
     `app0:shaders/` first), so a player needs no compiler.
   - **How the backend is checked**: the PC's replays (`platform/pc/replays/`, each with its
     save) run on the Vita as `ux0:data/mzm/mzm-replay.txt` (the save at the same relative
     path, `ux0:data/mzm/saves/...`). With a number N in `ux0:data/mzm/mzm-shots.txt`, every
     N-th frame the GPU draws is ALSO drawn by the PPU, and both GBA frames are written to
     `ux0:data/mzm/shots/fNNNNNN-gpu.ppm` / `-ppu.ppm` (`platform_pc.c`, `port_gpu_vita.c`):
     the same frame on the same console, so nothing depends on two builds staying in step.
     Upload with `vsadev put`, fetch with `vsadev ls/get`, compare in 5-bit levels (the PPU
     writes `v<<3`). `eu_new_game_walk`: 20 pairs, 17 identical, 3 off by exactly one level
     (fades and blends: the GPU rounds, the GBA truncates; expected). Title demos, Norfair,
     Tourian, the Mother Brain fight and the Samus close-up: 166 pairs, 158 within one level.
     The other 8 come from the common half, not the backend (the 3DS blends the same way):
     the intro ship over the planet's fire, a few lava pixels in Tourian, the white arc of
     the close-up. The GPU blends with whatever is below; the GBA only with the layer right
     below and only when it is a second target. See "Open questions".
   - The escape-ship cutscene (45 pairs) found a common-half bug, now fixed in
     `port_gpu_collect.c`: bit 5 of WININ/WINOUT (colour effects on) was ignored, so a
     brighten left in BLDCNT with an empty WIN0 and WINOUT's bit clear whitened the whole
     frame on the GPU (the 3DS too) while the GBA shows it plain. Now, with one window on,
     a window covering the screen takes WININ's bit and an empty one WINOUT's; a partial
     window keeps the effect everywhere, as before. Left: two small sprite differences in
     that cutscene (Samus's hand in the cockpit, f000900; a small object, f001800), likely
     the blend limitation below.
   - Speed: 60 fps in all of those, with the shots off (capturing drops it to 30-45: the
     PPU draws the frame too and two PPMs go to the card).
   - Not checked yet (no replay reaches them): the Tourian-escape affine BG2, the power bomb
     flash, scene pictures (WIDE + AI). The shots only cover the 240x160 GBA frame, so WIDE's
     margins are checked by eye. Haze (Norfair, Tourian), file select, the close-up, fades:
     checked by the shot pairs.
   - Logs go to stderr: stdout does not reach `ux0:data/mzm/mzm-log.txt` on the Vita
     (`freopen` of stdout seems not to take; stderr does).
   - Door tunnels at 1:1: the tunnel (BG3) tilemap repeats every 512x256, so the Vita's
     960x544 view drew several copies of it during the transition. `CollectBgLayer` now
     limits BG3 to the map's own size around the GBA frame while `PortPpuMzm_DoorTunnel`
     reports a tunnel; checked against X3 with the Kraid replay (frames 588-606).
   - SHOW FPS (OPTIONS > DISPLAY) on the Vita: `frontend_vita.c` draws the 3DS's box (fps,
     L logic ms, D draw ms; same corners 1-4 and colours) with `VitaGxm_FillRect`. The
     3DS's G and S lines have no Vita counterpart. `Frontend_Vita_Fps` also feeds the
     DEBUG page's FPS.
   - DEBUG tab on the Vita (`DEBUG_TOOLS=1` builds only, as on the 3DS): the game cheats
     moved from the 3DS's `port_ppu_mzm.c` to `port/port_debug_cheats.c`, built by both.
     DEBUG TOOLS leaves out what the Vita lacks (`PortUi_DebugToolUsable`: scene and perf
     recorders, FTP server) and the rest move up; the status line shows free RAM/CDRAM
     (`PortUi_DebugMemoryLine`); SYS says VITA (`PortUi_SystemName`). The Vita stubs for
     the 3DS-only tools are in `port_services_pc.c`. Warp checked (Crateria door 1); door 0
     of any area looks like a new game to the game and replays the opening, on every console.
   - Door tunnels at 1:1, the rest (seen leaving Brinstar room 3, a tall shaft, from its
     bottom): the frame between LOADING_ROOM and DOOR_TRANSITION has sub mode 0, and
     `PortPpuMzm_DoorTunnel` called it no tunnel, so BG3 came out whole with its repeats for
     one frame; it is the tunnel's now. The period drawn follows the tunnel's unwrapped
     scroll from its first frame instead of staying on the frame. And a view shift with no
     vertical slide (the old view 160 px up, the new room centred) is spread over the
     horizontal slide instead of the 3-frame pause, where it moved the hatch 160 px at once.
   - Sound on the Vita no longer follows the frame rate: the engine ticks on its own thread
     (`audio_pc.c`, as the 3DS's `port_mzm_audio_3ds.c`) whenever SDL's queue falls under
     ~50 ms. The game thread holds the engine's lock except from the end of its frame to the
     overlay's hold (`Audio_PC_GameUnlock` in `Platform_PC_AfterVBlank`); `agbmain` and
     `CallbackCallVblank` skip `UpdateAudio` on the Vita as on the 3DS. The log has
     `[AUDIO] 10 s: N engine ticks, queue ran dry M times`: ~600 and 0 at 4 fps (shots on).
     The PC keeps the per-frame engine (deterministic traces). Save states made before this
     do not load (the code moved).
   - 1:1 speed in narrow rooms (Brinstar's shaft at 50-53 fps, D 18 ms, now 60, D 6.6): two
     costs in CollectBgLayer, both from a view far larger than the GBA's. (1) `WideBgEntry`
     gave entry 0 past the room's edges, and tile 0 is where the animated graphics start
     (`ANIMATED_GFX_VRAM_BASE`); Brinstar's steps every 10 frames, so all the masked cells past
     the edges (~5700 a layer) were redrawn each step. Now `WIDE_ENTRY_NONE`, a cell that is
     transparent and never stale. (2) The corrections grid was 40x24 blocks, smaller than the
     Vita's 1:1 view, so every tile asked the three correction lists itself
     (`BlockGroupNeedsPerTile`, 10 ms); it is sized from `COV_ROWS`/`COV_WORDS` now.
     What is left at 1:1 there: ~2.3 ms re-checking the visible cells when an animated tile
     changes (the step-3 walk), 1.3 ms of draw calls.
   - The Vita log has `[PERF]` lines with each `[VITA] 300 frames` line: the collector's phases
     and counters (`PortGpu_PerfPhaseAdd`, no-ops before), the draw, and GXM's waits (`queue`
     is the wait for the display: idle time).
   - The Vita linker script reserves 16 KiB after the code for `vita-elf-create`'s tables:
     the debug build's code ended just short of a 64 KiB boundary and failed with
     "segment 1 overlaps".
   What a backend must provide is whatever `port_gpu_null.c` stubs, for real:
   `Port_GpuRenderer_Init/Shutdown/DrawFrame`, the depth tint pair, `DumpAtlas`, the
   `PortGpu_*` clock/perf/paint-texture functions, the textures named in
   `port_gpu_internal.h` (`gPortGpuAtlasTex`, `gPortGpuLayerTex`, `gPortGpuAffineBg2Tex`) and
   the readiness flags (`sLmReady`, `sHazeRtReady`, `sAffineBg2TexReady`, `sHazeRippleReady`).
   The 3DS backend (`platform/3ds/source/port_gpu_renderer.c`) is the reference:
   `AtlasApplyStaged`, the layer-map ops (`sLmOps`), the haze pass, the affine BG2 compose,
   the WIDE room masks and the BLDCNT/window handling in `DrawFrame`. No stereo on the Vita
   or the Wii U: one eye, depth ignored. The software PPU stays as the fallback for the
   frames `CanRenderFrame` refuses, and as the PC's deterministic reference.
7. **The Wii U on the GPU**: the same split with GX2. Built (`make OS_TARGET=wiiu`), **not
   yet run on a console** (no Cemu here either). `platform/pc/source/port_gpu_wiiu.c` is
   `port_gpu_vita.c` ported; `wiiu_gx2.c` is the thin GX2 layer under it (the Vita's
   `vita_gxm.c`). How it fits with SDL, which keeps the windows and the GamePad UI:
   - The GPU draws into an SDL streaming texture (RGBA8888, 1024x576, the Vita's canvas):
     SDL's Wii U textures are linear GX2 surfaces that can also be color buffers, so the
     canvas is wrapped as our render target, and `Screens_PresentCanvas` draws its GBA frame
     onto the TV with SDL. Our own `GX2ContextState`: SDL sets its own context before every
     command batch, so neither disturbs the other.
   - One shader, SDL's own texture shader (`wiiu_quad_shader.inc`, zlib, credited): texture
     times vertex colour, a projection matrix. A fade's multiply uses the blend constant
     colour; its add term is a second additive pass that samples the texture's alpha only
     (a view with an AAAA swizzle). Alpha test drops the transparent texels.
   - Big-endian: the GBA memory buffers hold halfwords by value, so byte `i` of VRAM is host
     byte `i ^ 1`. `port/gpu/port_gpu_vram.h` (`PortGpu_GbaByte/GbaHalf/GbaTileRow4`) reads
     them the same on every console; the collect half and the scene/sprite pictures use it.
   - The Vita's large sizes (atlas, draw items, haze target, layer maps) are now
     `PORT_GPU_LARGE_VIEW`, set for the Vita and the Wii U.
   - Display styles (`PortWide_DisplayStyle`, shared with the Vita), as the owner chose:
     PIXEL PERFECT X4 (TV 960x640, WIDE 320x180 GBA px), X3 (720x480, WIDE 426x240) and X2
     (480x320, WIDE 640x360), no 1:1; X3 and X2 only in play (menus and scenes stay X4);
     SCALED and BLUR fill the 720 rows (4.5x). Cycle X4 -> X3 -> X2 -> SCALED -> BLUR.
   - Settings persist in `wiiu/apps/mzm/mzm-wiiu.ini`, the Vita's code and keys
     (`port_services_pc.c`, without `confirm_cross`): read before the windows open, and
     written within a second of a change (the GamePad UI never closes, so the frontend
     compares the values once a second) and at exit.
   - Left for the console: does it boot, the WIDE room masks, fades and windows, the haze, a
     power bomb, the GamePad UI over the TV frame; `--shot` and the debug snapshot still read
     the software framebuffer (stale on GPU frames); no GPU/PPU toggle combo; no shot pairs.
8. **The PC on the GPU** (2026-12-17, branch `feat/pc-gl-renderer`, worktree
   `Repos/mzm-pc-gl`): Linux and Windows draw with OpenGL 3.3 core when there is a window.
   `platform/pc/source/port_gpu_gl.c` is `port_gpu_wiiu.c` ported; `gl_support.c` the thin GL
   layer under it (the Wii U's `wiiu_gx2.c`). How it fits with SDL:
   - Our own GL context on a hidden SDL window; the GL entry points are loaded through
     `SDL_GL_GetProcAddress`, so no GL header or library is needed (MinGW included). SDL's
     renderer (Direct3D on Windows, OpenGL on Linux, which re-binds its own context before it
     draws) keeps the windows, the layouts and the bottom-screen UI.
   - The frame is composed at 1:1 in a 1024x576 render target (the GBA frame at 392,208, as the
     Wii U); the GBA frame and this frame's margins are read back (`glReadPixels`, at most
     960x544) and handed to `Screens_PresentGame`, which scales them like the software frame.
     The read-back costs little (draw + read-back 1.1 ms on an RTX 3060) and makes the shots
     exact.
   - One program: `rgb = texel * mul + add`, `alpha = texel.a * mul.a + add.a`, with mul and add
     per vertex, so fades and blend factors do not break batches; the GBA blend is
     `ONE, SRC_ALPHA` with EVB in the alpha, as on the Vita. Rows are not flipped anywhere
     (target row y is texture row y and comes back first from `glReadPixels`).
   - WIDE margins follow the window (`PortPc_WideMargins` in `screens_pc.c`,
     `PORT_WIDE_DYNAMIC` in `port_wide_view.c`): the display style's scale (PIXEL PERFECT = the
     largest whole scale that fits, styles 3 and 4 one and two less in play, SCALED/BLUR fill)
     and whatever the window holds past the frame, capped at 360x192 a side (the canvas). Stacked
     layout: the game row is 320 GBA px wide, 40 a side. `PORT_GPU_LARGE_VIEW` is on for the PC.
   - The PC stays the deterministic reference: the GPU only runs with a window, and a run with
     `--trace`, `--shot` or `--dump` uses the PPU unless `--gpu`; `--ppu` and F5 force it. Checked:
     the three replays' traces headless and windowed `--ppu` identical to main; with `--gpu` the
     game state columns are identical too (only the picture checksum is 0). F3/F4/F11 cycle the
     aspect, the style and full screen; `--wide`, `--wide-ai`, `--style`, `--fullscreen`,
     `--window-size` set them at the start (the PC keeps no settings file).
   - Shot pairs (`--shot-pairs N DIR`, `platform/pc/compare_shot_pairs.py`), Mesa llvmpipe in WSL
     and the RTX 3060 on Windows give the same results: `eu_new_game_walk` 43/43 within one
     level (36 identical); title demos 38/40, the Mother Brain close-up 26/28, the escape ship
     148/150. The pairs left are the ones the Vita found, the same frames (the intro ship over
     the fire, the close-up's white arc, f000900 / f001800 of the escape): the common half's
     blending, "Open questions".
   - Steam Deck (2026-12-17, SSH `deck@192.168.1.141` with this PC's key, Game Mode running):
     SteamOS has 32-bit Mesa (radeonsi) and glibc in `/usr/lib32` but no 32-bit SDL2, so the
     test folder `~/mzm-pc-gl-test` carries Ubuntu 24.04's i386 `libSDL2-2.0.so.0` and the seven
     libraries it needs that `/usr/lib32` lacks (libsamplerate, libXcursor, libXi, libXrandr,
     libXrender, libxkbcommon, libdecor), run with `LD_LIBRARY_PATH=lib DISPLAY=:0`; nothing
     installed on the system. Headless trace identical to the PC's; GL 4.6 radeonsi; full screen
     1280x800: walk ORIGINAL X5 at 59.7 fps, draw + read-back 2.3 ms, 43/43 pairs within one
     level; Kraid in WIDE X4 (320x200 GBA px) 59.7 fps, draw 2.6 ms, collect 0.2 ms (the PPU
     takes 1.6 ms a frame there). Not seen on the screen itself: gamescope shows Steam's focused
     app, the frames were checked through the pairs.
   - Deck package (`platform/pc/steamdeck/`): `make_package.sh` builds the folder (binary,
     `mzm-deck.sh` launcher, the i386 libraries), deployed as `/home/deck/mzm-deck`; sound
     works through pulseaudio, 59.9 fps. `steam-art/add_to_steam.sh` adds it to Steam as a
     non-Steam game with library art (`make_art.py`: logo cut out of the title screen as the
     difference of two WIDE + AI frames, the scenery at whole scales, "PC PORT" plate and the
     Tinaut1986 credit; icon = the Vita bubble). Steam is shut down and the shortcut written
     before the session's restarted Steam reads it; shortcuts.vdf and grid/ are backed up
     first. Done on the Deck 2026-12-17 (app id 2456964533): it shows in Game Mode with its art.
   - Ridley in space's WIDE ship ghost is on for the PC too (WIDE + AI pairs of
     `eu_cutscene_ridley_in_space`: the ship leaves through the margins, the ship seen from the
     front no longer waits in plain view); its replay trace identical to before.
   - From the branch, the 3DS (prod CIA), the Vita (VPK) and the Wii U (WUHB) still build.
   - The options overlay on the PC (`frontend_sdl.c`, as the Vita's): in the game-only layout the
     bottom screen opens over the game with a tap or click in the bottom-right corner, F1, R3 or
     SELECT + START, and works by touch, mouse or buttons. The buttons go through the player's
     mapping (`port/port_input.c`, the ZL / ZR slots are the triggers), the right stick is the
     C-stick, L1 + R1 + SELECT / START switch GPU / PPU and the aspect. A played run keeps the
     settings in `mzm-pc.ini` next to the binary; replay, trace and picture runs never touch it
     and keep the fixed buttons (traces identical, headless and windowed). Checked in a window
     with scripted buttons (open, move, DISPLAY, language, back, close, file written); on the
     Deck, the touch corner is still to be tried by the owner.

## Next

Step 6 on the Vita, what is left: 1:1 demos run at 36-44 fps (60 at X3), not looked into
yet. Also replays that reach the Tourian escape, a power bomb and
a WIDE + AI scene picture (record them on the PC with `--record`, or warp a save with
`tools/mzm_save.py`), then run them through the shot pairs. Then try a remapped button in play.

Step 7: run the Wii U build on the console (see its "Left for the console" list).

Step 8, what is left: play it on the Deck in Game Mode (the controller template, the feel of
the WIDE styles at 1280x800); a Steam Input template shipped with the shortcut if "Gamepad"
is not right.

Releases for the Vita (done, not yet run on GitHub): `build-release.yml` has a `build-vita`
job (image `vitasdk/vitasdk:2026.08`, as the owner's RSDKv5-vita) and the `vita-vX.Y.Z`
tag kind; `vX.Y.Z` now builds all three. The VPK carries the shader programs compiled on
the owner's Vita (`platform/pc/vita/shaders/`, see its README: a changed shader source
needs its `.gxp` refreshed). The job only exists once this branch reaches a release branch;
its first run is the first real test of the image (python3 is installed if missing).

## Open questions

- GBA blending in the common half: the GPU blends a semi-transparent item with whatever
  was drawn below it; the GBA blends only with the top layer below, and only if BLDCNT
  marks that layer a second target (otherwise the pixel is opaque). The Vita's shot pairs
  show it in the intro (the ship over the planet's fire), a few lava pixels in Tourian and
  the close-up's white arc. Same on the 3DS. A fix needs the second-target bit per pixel
  (destination alpha is free on both backends).

- A stray column of BG tiles in WIDE at the top right, next to the minimap (GBA x 238-246,
  y -6..26): four atlas tiles, not screen-fixed, not HUD, `sortKey` 34 (outside the BG
  priority formula, so a per-tile correction or special path). Seen on the 3DS too; the GBA
  never shows x >= 240 there. Common half, fix once for both.

- The OBJ mosaic still falls back to the CPU on every console (Kraid's head as it rises); once
  the renderer is common, doing it on the GPU fixes it everywhere at once.
