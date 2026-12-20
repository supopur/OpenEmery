#pragma once
// Virtual paths. The original game is a Windows program: paths in its data use
// '\' or '/', any letter case, and an optional device prefix such as "mod:".

#include <string>
#include <string_view>

namespace oe::vfs {

// Normalizes a relative path: '\' becomes '/', "." and empty segments are dropped,
// ".." removes the previous segment (never escaping the root), leading '/' removed.
// Valid UTF-8 is composed to NFC before ASCII case folding. Undecoded archive bytes survive.
std::string normalize(std::string_view path);

// Case-folded lookup key of a normalized path. ASCII letters are lowered, as on
// Windows file systems for the names the original data uses. Non-ASCII bytes are kept.
std::string fold_case(std::string_view normalized);

struct ParsedPath {
    std::string device; // "" or lower-case device name such as "mod"
    std::string path;   // normalized path without the device
};

// Splits an optional "device:" prefix ("mod:Prototypes/x.e4p", "MOD:/Maps/a.e4m").
// A single-letter prefix is treated as a Windows drive, not a device.
ParsedPath parse(std::string_view virtual_path);

} // namespace oe::vfs
