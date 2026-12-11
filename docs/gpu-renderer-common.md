# One GPU renderer for every console

The 3DS draws the game with its own GPU renderer (`platform/3ds/source/port_gpu_renderer.c`):
GBA tiles decoded once into an atlas, every BG layer kept in a wrapping layer map, sprites as
quads, BLDCNT and the windows on the GPU, the WIDE view, the BG3 haze. The PC, the Wii U and the
coming PS Vita port draw with the software PPU (`port/ppu`) instead. This plan splits the 3DS
renderer into a part every console shares and a small part per graphics API, so the Wii U and
the Vita draw through their GPUs too and get the WIDE view with it.

Branch: `feat/common-gpu-renderer`. The 3DS must look and perform exactly as before at every
step; it is checked on the console (`tools/mzm-link`) before the branch is merged.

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
4. **The PC builds the common half** (no backend yet): proof that it is free of the 3DS. The
   depth modules (`port_stereo_depth`, `port_cutscene_depth`, `port_layer_fixes`,
   `port_sprite_depth_oam`), `port_wide_view`, `port_haze_3ds` and the scene pictures and sprites
   are still in `platform/3ds/source`; they move to `port/gpu/` here. The layer workbench
   (`tools/layer-workbench`) writes the depth lists by path, so its paths follow.
5. **SDL backend** (`SDL_RenderGeometry`, GXM on the Vita, GX2 on the Wii U), then the Vita
   port on top of it, then the Wii U switched over. The software PPU stays as the fallback for
   the frames `CanRenderFrame` refuses, and as the PC's deterministic reference.

## Open questions

- Whether `SDL_Renderer` is enough for the GBA alpha blend (EVA/EVB constant colour blend) and
  the haze, or the Vita wants vitaGL / GXM directly. Step 6 decides it on the console.
- The OBJ mosaic still falls back to the CPU on every console (Kraid's head as it rises); once
  the renderer is common, doing it on the GPU fixes it everywhere at once.
