# `.tex` — Vision Engine raw texture

Legacy Trinigy Vision Engine raw uncompressed texture format, largely superseded
by `.dds`, `.tga`, `.tif`, and `.jpg` in Emergency 4. None of the `.tex` files
use the `0x1337C0D3` compressed container.

## Purpose

Stores raw 2D pixel buffers (lookup tables, procedural noise, plain-white
fallback, and a template height/floor texture) with minimal metadata. Files
ending in `_nos3tc.tex` instruct the engine not to apply S3TC/DXT compression on
upload (**likely**; the same `nos3tc` keyword appears as a texture modifier in
[`shader.vsf`](vsf.md)).

## File counts

| Corpus | Count | Files |
|---|---|---|
| Base game (`Data/`) | 4 | `basedata/PlainWhite.tex` (67 B), `basedata/VColors_nos3tc.tex` (12,307 B), `Textures/perlinnoise.tex` (196,627 B), `Textures/floor_nos3tc.tex` (526,357 B) |
| BFERF v1.0.2 | 0 | — |
| Královské Hradiste | 0 | — |

## Binary layout

Every `.tex` file consists of a 19-byte little-endian header followed immediately
by `width × height × (bpp / 8)` uncompressed pixel bytes (single mip level, no
padding):

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0` | 2 | `u16` | Image width in pixels (`4`, `64`, `256`, `513`) | **confirmed** |
| `2` | 2 | `u16` | Image height in pixels (`4`, `64`, `256`, `513`) | **confirmed** |
| `4` | 2 | `u16` | Texture flags: `1` on `PlainWhite.tex` and `perlinnoise.tex`, `0` on both `*_nos3tc.tex` files (likely S3TC/mipmap generation flag, since no mipmaps are stored in the file) | **likely** |
| `6` | 1 | `u8` | Pixel format / sub-type (`1` for 24-bpp files, `9` for 16-bpp `floor_nos3tc.tex`) | **unknown** |
| `7` | 1 | `u8` | Constant `1` across all 4 files (possibly 2D texture type or version) | **unknown** |
| `8` | 3 | `u8[3]` | Constant `00 00 00` across all 4 files | **unknown** |
| `11` | 1 | `u8` | Bits per pixel: `24` (`0x18`, 3 files) or `16` (`0x10`, `floor_nos3tc.tex`). Alternatively offsets `8..11` may be a `u32` with `bpp` in the top byte (`0x18000000` / `0x10000000`). | **confirmed** (determines exact payload byte count in 4/4 files) |
| `12` | 4 | `u32` | Constant `0` across all 4 files | **unknown** |
| `16` | 1 | `u8` | Constant `0` across all 4 files | **unknown** |
| `17` | 2 | `char[2]` | ASCII `"VT"` (`56 54`, Vision Texture tag) | **confirmed** |
| `19` | `W×H×(bpp/8)` | `u8[]` | Raw pixel data | **confirmed** |

## Pixel data observations

- `basedata/PlainWhite.tex`: `4 × 4`, `24 bpp`, all `0xFF` bytes.
- `Textures/perlinnoise.tex`: `256 × 256`, `24 bpp`, grayscale (`R == G == B` for
  all `65,536` pixels).
- `basedata/VColors_nos3tc.tex`: `64 × 64`, `24 bpp`, 2D color lookup table
  (byte 0 varies across rows `0..255`, byte 2 varies across columns `11..244`,
  byte 1 varies smoothly with both).
- `Textures/floor_nos3tc.tex`: `513 × 513` (`512 + 1`), `16 bpp`, every `u16`
  sample equals `20000` (`0x4E20`).

## Comparison with DDS

| Property | `.tex` | `.dds` (Microsoft DirectDraw Surface) |
|---|---|---|
| Header magic & size | 19 bytes ending with `"VT"` at offset `17` | 128 bytes starting with `"DDS "` (`dwSize = 124`) |
| Compression | Always raw uncompressed pixels | Supports DXT1/DXT3/DXT5 (`S3TC`) FourCC or uncompressed RGBA |
| Mipmaps | Single base level only; mipmaps generated at load if flagged | Optional pre-generated mipmap chain stored in file |
| Usage in Emergency 4 | 4 legacy/engine textures | Primary texture format for models, terrain, UI, and fonts |

## References from other files

- **`.v3o` `SRF` records:** 5 base-game `.v3o` models reference
  `VColors_nos3tc.tex` in field 5 (`Models/Houses/Dummy/m14_dummy.V3O`,
  `Models/Houses/Dummy/hotel_i_sizedummy2.V3O`,
  `Models/Objects/Dummy/200cm_box.V3O`, `Models/Objects/Dummy/2000cm_box.V3O`,
  `Models/Objects/HouseChildren/tutstation03_gangsterdummy.V3O`). No `.tex`
  references appear in BFERF or Královské Hradiště `.v3o` files.
- **`.v3d` maps:** `Maps/empty.v3d` references `Textures\floor_nos3tc.tex` in its
  `HMAP` record.
- **`.vsf` shader libraries:** `shader.vsf` references `plainwhite.tex`,
  `basedata\PlainWhite.tex`, and `Textures\perlinnoise.tex`; `basedata/dynlight.vsf`
  references `plainwhite.tex` and several built-in/generated names
  (`attenuation_lin.tex`, `spotculling.tex`, `mainlens.tex`, `dummytex*.tex`)
  that do not exist as files under `Data/`.

Inspect or survey files with `python3 -I tools/misc_formats.py tex <file.tex | --survey DIR>`.

## Implementation

`src/codec/legacy/tex.cpp` (`read_tex`) reads all 4 files into `oe::model::Texture`:
24-bit pixels become opaque `Rgba8`, read as B, G, R (the order is still unknown, see
below); the 16-bit `floor_nos3tc.tex` becomes `R16`. The flags word at offset 4 is
returned separately (`TexInfo`). Every other header byte must have the value all
four files have, and the size must match exactly, so an unknown variant fails
instead of being misread. No writer: nothing needs to produce `.tex`.

## Open questions

- Exact channel ordering of 24-bpp `.tex` (RGB vs BGR; `PlainWhite` and
  `perlinnoise` have equal channels, so only `VColors_nos3tc.tex` distinguishes
  them) and pixel encoding of 16-bpp (`f6 = 9`: RGB565 vs unsigned 16-bit
  height/elevation value `20000` in `floor_nos3tc.tex`).
- Exact meaning of header bytes `4..10` and `12..16`.
