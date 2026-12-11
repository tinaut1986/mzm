# The Vita's shader programs

`vita_gxm.c` draws with two Cg programs (`quad_v.cg`, `quad_f.cg`, written inline in
the source). The Vita can compile them only with `ur0:data/libshacccg.suprx`, which
many players do not have, so the VPK carries them already compiled:
`app0:shaders/<hash>.gxp`, where `<hash>` comes from the program's source
(`SourceHash`). The game loads the shipped program first, then its own cache in
`ux0:data/mzm/shaders/`, and only then tries to compile.

Changing a shader source changes its hash. Then:

1. Install a build with the new source on a Vita that has `libshacccg.suprx`.
2. Delete `ux0:data/mzm/shaders/` and launch the game once. The log says
   `quad_v.cg compiled -> <hash>.gxp` for each program.
3. Copy the new `.gxp` files here, delete the old ones, and commit both.

The Makefile packs every `.gxp` in this folder into the VPK.
