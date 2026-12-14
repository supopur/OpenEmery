#pragma once
// Lenient XML loading for the original game's XML files (Specs, Lang, prototypes).
//
// The original engine parsed XML with TinyXML, which accepts documents a strict
// parser rejects. Observed in game and mod data (docs/formats/specs-xml.md):
// several top-level elements, repeated attributes, a bare '&', "--" inside
// comments, and a stray closing tag after the last element. Text may be
// UTF-16LE with BOM, UTF-8, or Windows-1252.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/property_tree.hpp"

namespace oe::codec::legacy {

// Parses legacy XML into a property tree: elements become nodes, attributes
// become string properties (in document order, duplicates kept). Comments,
// declarations and whitespace are dropped. Element text, which the known files
// do not use, is stored as a property with an empty key.
Result<model::PropertyDocument> read_legacy_xml(ByteView data);

} // namespace oe::codec::legacy
