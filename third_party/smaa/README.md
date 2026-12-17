# SMAA (Enhanced Subpixel Morphological Antialiasing)

Source: https://github.com/iryoku/smaa (Jimenez, Echevarria, Masia, Navarro, Gutierrez), commit
`71c806a838bdd7d517df19192a20f0c61b3ca29d` (2013-11-06). Licence: MIT, [LICENSE.txt](LICENSE.txt).
Decision: D-122 in docs/decisions.md.

What of it is in OpenEmery:
- `src/drivers/shaders/smaa_*.frag` and `smaa_common.glsl`: our own Vulkan GLSL port of the
  reference's `SMAA.hlsl` (SMAA 1x: luma edge detection, blending weights with diagonal search,
  neighbourhood blending). The algorithm and constants are the reference's; thresholds and search
  steps are uniforms instead of defines. Each of these files carries the licence notice.
- `src/render/src/smaa_tables.cpp`: the reference's area texture (160 x 560, RG8) and search
  texture (64 x 16, R8), written by `tools/gen_smaa_tables.py` from `Textures/AreaTex.h` and
  `Textures/SearchTex.h`. The two reference headers are not stored here; clone the repository to
  regenerate.

Nothing is fetched at build time, so `cmake/Dependencies.cmake` is unchanged.
