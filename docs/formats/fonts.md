# Fonts — `.xff`, `.vfn`, `.def`

Emergency 4 ships three distinct bitmap font formats across `Data/Fonts/`,
`Data/basedata/`, and `Data/UI/Game/`. None use the `0x1337C0D3` compressed
container.

## File counts

| Extension | Base game (`Data/`) | BFERF v1.0.2 | Královské Hradiště | Embedding |
|---|---|---|---|---|
| `.xff` | 4 (`Fonts/Tahoma 11*.xff`, `Fonts/Lucida Console 11*.xff`) | 0 | 4 (byte-identical to base) | Self-contained (`256×128` 32-bpp atlas) |
| `.vfn` | 1 (`basedata/allyouneed.vfn`) | 0 | 0 | Self-contained (per-glyph 24-bpp bitmaps) |
| `.def` | 22 (21 in `Fonts/`, 1 `UI/Game/chicago.def`) | 0 | 16 (`Fonts/`) | External texture atlas (`<stem>.dds` / `<stem>.tga`) |

---

## 1. `.xff` — self-contained bitmap font

All 8 `.xff` files (4 base + 4 identical copies in Královské Hradiště) are
`134,338` bytes long and share the exact same header parameters.

### Layout (little-endian)

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0` | 4 | `char[4]` | Magic `"XFF\0"` (`58 46 46 00`) | **confirmed** |
| `4` | 4 | `u32` | Format version (`1` in all 8 files) | **confirmed** |
| `8` | 3 | `u8[3]` | Constant `01 00 00` across all 8 files (possibly flags / page count) | **unknown** |
| `11` | 4 | `u32` | Atlas height in pixels (`128` in all 8 files) | **likely** |
| `15` | 4 | `u32` | `glyph_count` (`191` in all 8 files) | **confirmed** |
| `19` | `glyph_count` | `u8[]` | Single-byte character codes (CP1252 subset: `0x20..0x7E`, `0x80`, `0xA1..0xFF`) | **confirmed** |
| `19 + N` | `16 × N` | `u32[4][]` | Per-glyph bounding box `(x, y, width, height)` in pixels, matching the order of the character code table | **confirmed** |
| `19 + 17×N` | `131,072` | `u8[]` | Raw `256 × 128 × 4`-byte bitmap (`0x00000000` background, `0xFFFFFFFF` foreground in all 8 files) | **confirmed** |

- **Quirk:** In `Tahoma 11*.xff`, glyphs are stored in atlas-packing order
  (starting `0xBE, 0x25, 0xBC, ...`) rather than character-code order; in
  `Lucida Console 11*.xff` they appear as `0x80, 0x21..0xFF`.
- **Usage:** No explicit `.xff` references appear in `Data/` XMLs or scripts
  (likely used by engine debug/console/overlay text).

---

## 2. `.vfn` — Vision Engine bitmap font (`VFNT`)

Only `Data/basedata/allyouneed.vfn` (`20,704` bytes) exists across all corpora.

### Layout (little-endian)

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0` | 4 | `char[4]` | Magic `"VFNT"` (`56 46 4E 54`) | **confirmed** |
| `4` | 4 | `u32` | Format version (`3`) | **confirmed** |
| `8` | 8 | `u32[2]` | Constant `0, 0` | **unknown** |
| `16` | `1024` | `u32[256]` | Character-code lookup table (`0` = absent, 104 non-zero entries; **see quirk below**) | **confirmed** |
| `0x410` | variable | `glyph[]` | 104 sequential glyph records to exact EOF (`20,704`) | **confirmed** |

Each glyph record at `pos`:

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `+0` | 2 | `u16` | `width` in pixels | **confirmed** |
| `+2` | 2 | `u16` | `height` in pixels | **confirmed** |
| `+4` | 2 | `u16` | Character code (`0x20..0xFD`), a slot of the 256-entry table; mostly CP1252, see the code-page note below | **confirmed** |
| `+6` | 2 | `u16` | `y_offset` (vertical top bearing in pixels from line top: e.g. `"` = 0, `A` = 2, `g` = 4, `.` = 9, `_` = 12) | **confirmed** |
| `+8` | 4 | `u32` | `src_x`, possibly a position in the generator's `128×128` source sheet (all values fit, but the rectangles placed there overlap by 500 pixels) | **unknown** |
| `+12` | 4 | `u32` | `src_y`, see `src_x` | **unknown** |
| `+16` | `3×W×H` | `u8[]` | Raw 24-bpp glyph pixels, rows top to bottom (`0x000000` or `0xFFFFFF`; channel order therefore unknown) | **confirmed** |

- **Offset-table quirk:** The 256-entry `u32` table at `0x10` points to `0x410`
  for glyph 0 (`0x20`), but each subsequent entry lags behind the true file
  offset by `8 * glyph_index` bytes (matching `8 + 3*W*H` instead of `16 + 3*W*H`).
  A reader that walks records sequentially from `0x410` using `16 + 3*W*H`
  consumes all 104 glyphs cleanly to EOF.
- **Code-page quirk (confirmed by rendering the glyphs):** the German umlauts
  exist twice, at their Windows-1252 positions (`0xC4 Ä`, `0xD6 Ö`, `0xDC Ü`,
  `0xDF ß`, `0xE4 ä`, `0xF6 ö`) and at their DOS code page 437/850 positions
  (`0x81 ü`, `0x84 ä`, `0x8E Ä`, `0x94 ö`, `0x99 Ö`, `0x9A Ü`, `0xE1 ß`).
  `0x80` is `€`, `0xA7` is `§` and `0xB0` is `°`, which are Windows-1252, not
  437. `0xFD` is a blank `10×10` glyph (Windows-1252 would be `ý`).

---

## 3. `.def` — UI bitmap font atlas table

Headerless table of 10-byte glyph rectangles pairing with a same-stem texture
atlas.

### Layout (little-endian)

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0` | `10 × N` | `record[N]` | `N = filesize / 10` glyph entries (`191`, `192`, `127`, or `256`) | **confirmed** |

Each 10-byte record:

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `+0` | 2 | `u16` | Character codepoint (UTF-16/UCS-2 code unit: up to `255` in base game, up to `8482` / `0x2122` in Královské Hradiště Czech CP1250 fonts) | **confirmed** |
| `+2` | 2 | `u16` | `x1` left pixel coordinate in paired atlas | **confirmed** |
| `+4` | 2 | `u16` | `y1` top pixel coordinate in paired atlas | **confirmed** |
| `+6` | 2 | `u16` | `x2` right pixel coordinate, exclusive (`x1 <= x2 <= atlas_width`) | **confirmed** |
| `+8` | 2 | `u16` | `y2` bottom pixel coordinate, exclusive (`y1 <= y2 <= atlas_height`) | **confirmed** |

- **Exclusive edges (confirmed):** in 16 of the 22 base-game files every
  glyph's `x1` equals the previous glyph's `x2` in the same row (the other 6
  leave exactly 2 pixels), and some `x2` equal the texture width (`256` in
  `arial_10.def`).
- **Uniform height (confirmed):** within every file, all records have the same
  `y2 - y1` (the line cell height, e.g. `13` in `default.def`).
- **Two table layouts (confirmed):** base-game files list only the defined
  characters in ascending order (`0`, `0x20..0x7E`, `0xA0..0xFF`; `default.def`
  lacks `0x7C`). The Královské Hradiště files have exactly 256 records, record
  `i` being Windows-1250 byte `i`, with its Unicode code point as the code; the
  five bytes undefined in Windows-1250 (`0x81 0x83 0x88 0x90 0x98`) hold code
  `0`, so code `0` appears 6 times in each of those files.

### Paired textures and references

- Every `Fonts/*.def` pairs with `Fonts/<stem>.dds` (4 files in base game also
  have a matching `<stem>.tga`: `default`, `mainfont`, `mainmenu`, `small`). All
  max `(x2, y2)` bounds fit strictly within the sibling `.dds` dimensions
  (**confirmed** across all 21 base and 16 KH `Fonts/*.def` files).
- UI layouts (`Data/UI/**/*.xml`) select fonts by stem without extension, e.g.
  `font="base:Fonts/arial_8_noshadow"` or `font="base:Fonts/mainfont"`.
- `UI/Game/chicago.def` (`127` records, codes `0` and `2..127`) has no paired
  `.dds`/`.tga` texture anywhere in `Data/`.

## Implementation

`src/codec/legacy/fonts.cpp` (`read_xff`, `read_vfn`, `read_def`) reads all
three formats into `oe::model::BitmapFont` (`src/model/include/oe/model/font.hpp`):
glyphs with a Unicode code point, a rectangle in one atlas and a `y_offset`,
plus either an embedded RGBA atlas or, for `.def`, nothing (the caller resolves
the paired texture and records it in `atlas_reference`).

- Codes: `.xff` and `.vfn` bytes are converted from Windows-1252; `.def` code
  units are taken as UCS-2 (surrogates are rejected). For the `.vfn`
  code-page quirk this reproduces what the original engine shows for
  Windows-1252 text, but the 437/850 duplicates end up under code points whose
  meaning differs from their shape (e.g. `U+201E „` shows `ä`).
- Unknown fields are validated, not stored: `.xff` version `1` and bytes `8..10`
  = `01 00 00`; `.vfn` version `3` and bytes `8..15` zero. The `.vfn` offset
  table must have a non-zero entry exactly for the codes of the records; its
  values are ignored. `src_x`/`src_y` are ignored.
- `.xff` pixels are read as B, G, R, A and `.vfn` pixels as B, G, R (Direct3D
  convention; not verifiable from the corpus, which only has black and white).
  `.vfn` has no alpha: the reader uses the brightest channel, so the black
  background becomes transparent like in `.xff`. How the original engine keys
  it is unknown.
- `.vfn` glyph bitmaps are packed into one atlas (shelf packing, tallest first,
  256 pixels wide, 1 pixel of padding); `allyouneed.vfn` packs into `256×34`.

`oe-tool corpus` reads every `.xff`, `.vfn` and `.def` (no other kind of `.def`
exists in the corpora, so no folder filter is needed):

| Corpus | Read | `.xff` | `.vfn` | `.def` |
|---|---|---|---|---|
| Base | 27/27 | 4 | 1 | 22 |
| BFERF | — | 0 | 0 | 0 |
| KH | 20/20 | 4 | 0 | 16 |

Inspect or survey any font format with `python3 -I tools/misc_formats.py font <file | --survey DIR> [--char A]`.

## Open questions

- Meaning of the 3 constant bytes `01 00 00` at offset `8..10` in `.xff`, and
  whether `.xff` atlas width (`256`) is hardcoded in the engine.
- Whether any Vision tool or engine build uses `.vfn` offsets `8..15` (`reserved`)
  or relies on the `8 * k`-skewed offset table at `0x10`.
- Where (if anywhere) `UI/Game/chicago.def` is used without a sibling texture.
- Whether the original engine looks `.def` glyphs up by stored code or by record
  index (the Královské Hradiště 256-record layout would work either way).
- What `.vfn` record fields `+8`/`+12` mean, given that the rectangles they
  would place overlap.
- The pixel channel order of `.xff` and `.vfn` (only black and white occur).
