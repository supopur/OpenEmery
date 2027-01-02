# `.dds` — DirectDraw Surface textures

A standard format (Microsoft DirectX), not specific to the game. Most model
textures, the map minimaps (`Maps/<map>.dds`, 256×256) and UI images are DDS.
Mods also ship PNG, JPEG, TGA and BMP model textures (see [v3o.md](v3o.md#texture-paths)).

## Pixel formats in use

Surveyed by reading the 128-byte header of every `.dds` file (pixel format flags,
FourCC, bit count and channel masks):

| Pixel format | Base game | BFERF v1.0.2 | KH |
|---|---:|---:|---:|
| `DXT3` (BC2) | 2,232 | 2,421 | 1,749 |
| `DXT1` (BC1) | 2,030 | 593 | 610 |
| `DXT5` (BC3) | 14 | 260 | 571 |
| 32-bit `A8R8G8B8` (masks `ff0000/ff00/ff/ff000000`) | 377 | 1,163 | 3,118 |
| 32-bit `X8R8G8B8` (alpha mask `0`) | 0 | 0 | 17 |
| 24-bit `R8G8B8` | 15 | 14 | 9 |
| 16-bit `A4R4G4B4` | 1 | 0 | 0 |
| In the [compressed container](container.md) | 0 | 23 | 22 |
| **Total** | **4,669** | **4,474** | **6,096** |

No cube maps, volume textures or `DX10` headers occur. **Confirmed** for all three corpora.

## Implementation

`src/codec/src/image/dds.cpp` (`oe::codec::image::read_dds`) reads every mip level
into an `oe::model::Texture`. DXT1/3/5 stay block-compressed (`Bc1`/`Bc2`/`Bc3`)
and go to the GPU as they are; uncompressed layouts are converted to RGBA8 through
their channel masks (any 16/24/32-bit mask layout, luminance). A mip chain cut
short keeps its complete levels. `DX10` headers with the BC1–3 and 8-bit RGBA/BGRA
DXGI formats are read too, though no game file uses them.

`tests/image/test_dds_game_data.cpp` reads all 4,669 base-game files and checks the
format counts above.

For models using `AlphaReflection`, a completely opaque image has no shine mask.
The renderer checks actual top-level texels, not the padding in edge blocks of
DXT3 or DXT5. DXT5 can store unused alpha endpoints; only the selected steps count.

The codec returns colours as stored. The renderer treats colour textures as sRGB
(sampled through `*_SRGB` formats, so it lights in linear space, D-014); the original
engine lights the same values in gamma space (**likely**: it predates sRGB-aware
pipelines), so our shading is close to but not identical with the original's.
