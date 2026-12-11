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
- PC reference build: `platform/pc`, `make` / `make OS_TARGET=windows` from WSL.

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
6. **A GPU backend for SDL** (`platform/pc/source/port_gpu_sdl.c` replacing the null one):
   `SDL_RenderGeometry` (GXM on the Vita, GX2 on the Wii U). What a backend must provide is
   whatever `port_gpu_null.c` stubs, for real: `Port_GpuRenderer_Init/Shutdown/DrawFrame`,
   the depth tint pair, `DumpAtlas`, the `PortGpu_*` clock/perf/paint-texture functions, the
   textures named in `port_gpu_internal.h` (`gPortGpuAtlasTex`, `gPortGpuLayerTex`,
   `gPortGpuAffineBg2Tex`) and the readiness flags (`sLmReady`, `sHazeRtReady`,
   `sAffineBg2TexReady`, `sHazeRippleReady`). The 3DS backend
   (`platform/3ds/source/port_gpu_renderer.c`) is the reference: `AtlasApplyStaged` (upload
   the staged slots, PICA swizzle there only), the layer-map ops (`sLmOps`), the haze pass,
   the affine BG2 compose, the WIDE room masks and the BLDCNT/window handling in `DrawFrame`.
   No stereo on the Vita or the Wii U: one eye, depth ignored. Then the Vita draws through it
   with the WIDE view, then the Wii U is switched over. The software PPU stays as the fallback
   for the frames `CanRenderFrame` refuses, and as the PC's deterministic reference.

## Next

Step 6, on the Vita first: a backend in `platform/pc` that draws the collected frame with the
GPU, the WIDE view at 960x544 included, and `Platform_PC` calling `CollectFrame` /
`DrawFrame` in place of the PPU whenever `CanRenderFrame` says yes. Decide first between
`SDL_RenderGeometry` (shared with the Wii U, but no custom blend for the GBA's EVA/EVB nor
render-to-texture control) and raw SceGxm as `Repos/RSDKv5-vita` did (its notes in
`docs/vita.md` there explain why it left vitaGL and SDL's renderer). A stopgap if the Vita
must play before that: the Wii U's multi-core PPU path (`mode1_render_lines_wiiu`) for the
Vita, with pthreads.

## Open questions

- Whether `SDL_Renderer` is enough for the GBA alpha blend (EVA/EVB constant colour blend) and
  the haze, or the Vita wants vitaGL / GXM directly. Step 6 decides it on the console.
- The OBJ mosaic still falls back to the CPU on every console (Kraid's head as it rises); once
  the renderer is common, doing it on the GPU fixes it everywhere at once.
