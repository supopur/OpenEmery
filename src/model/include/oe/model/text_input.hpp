#pragma once
// What typing into a text field is made of (OEUI::TextInput): the events the window system
// reports, and which lines of text a field takes.

#include "oe/core/text.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace oe::model {

struct TextInputEvent {
    enum class Kind : std::uint8_t { Text, Backspace, Delete, Left, Right, Home, End, Commit, Cancel };
    Kind kind = Kind::Text;
    std::string text{}; // Kind::Text: the typed characters, UTF-8
};

// One line of text a field takes: valid UTF-8, no control characters (C0, DEL, C1), at most
// `max_chars` code points and `max_bytes` bytes.
inline bool is_line_text(std::string_view s, std::size_t max_chars, std::size_t max_bytes) {
    if (s.size() > max_bytes || !text::is_valid_utf8(s)) {
        return false;
    }
    std::size_t chars = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto b = static_cast<unsigned char>(s[i]);
        if (b < 0x20 || b == 0x7F) {
            return false;
        }
        if (b == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) < 0xA0) {
            return false; // U+0080..U+009F
        }
        if ((b & 0xC0) != 0x80 && ++chars > max_chars) {
            return false;
        }
    }
    return true;
}

} // namespace oe::model
