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
| `+4` | 2 | `u16` | Character code (`0x20..0xFD`, CP1252) | **confirmed** |
| `+6` | 2 | `u16` | `y_offset` (vertical top bearing in pixels from line top: e.g. `"` = 0, `A` = 2, `g` = 4, `.` = 9, `_` = 12) | **confirmed** |
| `+8` | 4 | `u32` | `src_x` in the generator's `128×128` source sheet | **likely** |
| `+12` | 4 | `u32` | `src_y` in the generator's `128×128` source sheet | **likely** |
| `+16` | `3×W×H` | `u8[]` | Raw 24-bpp RGB glyph pixels (`0x000000` or `0xFFFFFF`) | **confirmed** |

- **Offset-table quirk:** The 256-entry `u32` table at `0x10` points to `0x410`
  for glyph 0 (`0x20`), but each subsequent entry lags behind the true file
  offset by `8 * glyph_index` bytes (matching `8 + 3*W*H` instead of `16 + 3*W*H`).
  A reader that walks records sequentially from `0x410` using `16 + 3*W*H`
  consumes all 104 glyphs cleanly to EOF.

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
| `+6` | 2 | `u16` | `x2` right pixel coordinate (`x1 <= x2 <= atlas_width`) | **confirmed** |
| `+8` | 2 | `u16` | `y2` bottom pixel coordinate (`y1 <= y2 <= atlas_height`) | **confirmed** |

### Paired textures and references

- Every `Fonts/*.def` pairs with `Fonts/<stem>.dds` (4 files in base game also
  have a matching `<stem>.tga`: `default`, `mainfont`, `mainmenu`, `small`). All
  max `(x2, y2)` bounds fit strictly within the sibling `.dds` dimensions
  (**confirmed** across all 21 base and 16 KH `Fonts/*.def` files).
- UI layouts (`Data/UI/**/*.xml`) select fonts by stem without extension, e.g.
  `font="base:Fonts/arial_8_noshadow"` or `font="base:Fonts/mainfont"`.
- `UI/Game/chicago.def` (`127` records, codes `0` and `2..127`) has no paired
  `.dds`/`.tga` texture anywhere in `Data/`.

Inspect or survey any font format with `python3 -I tools/misc_formats.py font <file | --survey DIR> [--char A]`.

## Open questions

- Meaning of the 3 constant bytes `01 00 00` at offset `8..10` in `.xff`, and
  whether `.xff` atlas width (`256`) is hardcoded in the engine.
- Whether any Vision tool or engine build uses `.vfn` offsets `8..15` (`reserved`)
  or relies on the `8 * k`-skewed offset table at `0x10`.
- Where (if anywhere) `UI/Game/chicago.def` is used without a sibling texture.
