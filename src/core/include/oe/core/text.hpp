#pragma once
// Text decoding. The engine works in UTF-8 only; these functions convert the
// legacy encodings found in original files (UTF-16LE, Windows-1252) at the edge.

#include "oe/core/bytes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace oe::text {

enum class Encoding { Utf8, Utf8Bom, Utf16Le, Utf16Be, Windows1252 };

// Converts UTF-16 little-endian code units to UTF-8. Unpaired surrogates and a
// trailing odd byte become U+FFFD.
std::string utf16le_to_utf8(ByteView data);

// Converts UTF-16 big-endian code units to UTF-8.
std::string utf16be_to_utf8(ByteView data);

// Converts Windows-1252 (the ANSI code page of German/English Windows) to UTF-8.
// The five undefined bytes (0x81 0x8D 0x8F 0x90 0x9D) map to the C1 control of the same value.
std::string windows1252_to_utf8(std::string_view data);

// The Unicode code point of one Windows-1252 byte (same mapping as above).
char32_t windows1252_to_unicode(std::uint8_t byte) noexcept;

// UTF-8 to Windows-1252, the inverse of windows1252_to_utf8 (bytes 0x81, 0x8D,
// 0x8F, 0x90 and 0x9D come back from U+0081 etc.). nullopt if a character has no
// Windows-1252 byte or the input is not valid UTF-8.
std::optional<std::string> utf8_to_windows1252(std::string_view utf8);

bool is_valid_utf8(std::string_view data);

// Detects the encoding of a legacy text file: BOM first, then valid UTF-8,
// otherwise Windows-1252.
Encoding detect_encoding(ByteView data);

// Decodes a legacy text file of any of the supported encodings to UTF-8, without BOM.
std::string decode_legacy_text(ByteView data);

// Encodes a UTF-8 string to UTF-16LE code units (no BOM). Invalid UTF-8 becomes U+FFFD.
Bytes utf8_to_utf16le(std::string_view utf8);

} // namespace oe::text
