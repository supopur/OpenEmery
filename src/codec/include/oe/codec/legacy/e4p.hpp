#pragma once
// Prototype files (.e4p, and the XML-only .e3p). See docs/formats/e4p.md.
//
// Two encodings exist: a binary property tree (almost all files) and UTF-16 XML.
// Both read into a PropertyDocument. The binary writer reproduces original files
// byte for byte.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/property_tree.hpp"

#include <optional>

namespace oe::codec::legacy {

enum class E4pEncoding { Binary, Xml };

// Detects the encoding from the first bytes; nullopt if it is neither.
std::optional<E4pEncoding> detect_e4p(ByteView data) noexcept;

// Reads either encoding.
Result<model::PropertyDocument> read_e4p(ByteView data, E4pEncoding* encoding = nullptr);

Result<model::PropertyDocument> read_e4p_binary(ByteView data);

// Writes the binary encoding. Integer properties are written as type 1, floats
// as type 2, strings as type 4. Fails if a group layout does not match the children.
Result<Bytes> write_e4p_binary(const model::PropertyDocument& doc);

} // namespace oe::codec::legacy
