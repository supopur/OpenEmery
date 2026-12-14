#pragma once
// Vision shader libraries (.vsf). See docs/formats/vsf.md.
//
// We do not run these shaders; the library is read so that tools and the renderer
// can see which effects exist and what render state each shader pass asks for.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/property_tree.hpp"

namespace oe::codec::legacy {

// Reads the library into a property tree:
// - top-level `KEY = value;` lines become properties of the root;
// - `CONSTANTS { ... }`, `SHADER <name> { ... }` and `EFFECT <name> { ... }` become
//   child nodes named CONSTANTS, SHADER and EFFECT; a name is a "name" property;
// - `STAGE <n> = { ... }` inside a shader becomes a child node STAGE with "name" n;
// - `key = value;` becomes a property with the value as written (trimmed);
// - brace values (`FALLBACK(GLSL)={a,b};`, `vertexprogram={...}`) keep the text
//   between the braces, as do `$SOURCECODETAG{...}$SOURCECODETAG` code blocks.
// Comments are dropped. Values stay strings, in file order.
Result<model::PropertyDocument> read_vsf(ByteView data);

} // namespace oe::codec::legacy
