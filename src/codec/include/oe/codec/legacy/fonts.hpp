#pragma once
// Bitmap fonts: .xff, .vfn and .def. See docs/formats/fonts.md.
//
// All three read into a BitmapFont. Character codes become Unicode code points:
// .xff and .vfn store Windows-1252 bytes, .def stores UCS-2 code units.
// Header fields whose meaning is unknown are checked against the values seen in
// every known file; anything else is rejected rather than silently dropped.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/font.hpp"

namespace oe::codec::legacy {

// Self-contained font with a 256-pixel-wide 32-bit atlas.
Result<model::BitmapFont> read_xff(ByteView data);

// Self-contained font with one 24-bit bitmap per glyph. The glyph bitmaps are
// packed into one atlas (see fonts.cpp for the layout); alpha is derived from
// brightness because the format has none.
Result<model::BitmapFont> read_vfn(ByteView data);

// Glyph rectangles only. The pixels are in a texture with the same path and the
// extension .dds (a few base-game fonts also have a .tga). This reader cannot
// see that texture: `atlas` and `atlas_reference` stay empty and the caller,
// which knows the .def path, resolves the texture and sets `atlas_reference`.
Result<model::BitmapFont> read_def(ByteView data);

} // namespace oe::codec::legacy
