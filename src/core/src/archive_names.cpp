#include "oe/core/archive_names.hpp"
#include "oe/core/text.hpp"

#include <array>
#include <cstdint>

namespace oe::text {
namespace {

// CP850 (DOS Western European) code points for bytes 0x80..0xFF.
constexpr std::array<char32_t, 128> kCp850 = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
    0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4,
    0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
    0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580,
    0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
    0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
    0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8,
    0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};

void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

} // namespace

std::vector<std::string> decode_german_archive_names(std::span<const std::string_view> names) {
    // Some ZIP extractors preserve DOS (CP850) bytes. Others interpret the same bytes as
    // Mac Central European, sometimes with decomposed combining marks.
    struct Letter {
        unsigned char dos;
        std::string_view mac, decomposed, german;
    };
    constexpr std::array letters{
        Letter{0x81, "Ā", "A\u0304", "ü"},
        Letter{0x84, "Ą", "A\u0328", "ä"},
        Letter{0x94, "Ē", "E\u0304", "ö"},
        Letter{0xe1, "Š", "S\u030c", "ß"},
    };
    std::array<bool, letters.size()> seen{};
    bool dos = false, mac = false;
    std::vector<std::string> result;
    result.reserve(names.size());
    for (auto path : names) {
        const bool valid_utf8 = is_valid_utf8(path);
        auto& decoded = result.emplace_back();
        while (!path.empty()) {
            const auto b = static_cast<unsigned char>(path.front());
            if (!valid_utf8) {
                dos = true;
                if (b < 0x80) {
                    decoded += static_cast<char>(b);
                } else {
                    for (std::size_t i = 0; i < letters.size(); ++i) {
                        if (b == letters[i].dos) {
                            seen[i] = true;
                            break;
                        }
                    }
                    append_utf8(decoded, kCp850[b - 0x80]);
                }
                path.remove_prefix(1);
                continue;
            }
            std::size_t i = 0;
            for (; i < letters.size(); ++i) {
                const auto& letter = letters[i];
                if (path.starts_with(letter.decomposed)) {
                    mac = true;
                    path.remove_prefix(letter.decomposed.size());
                } else if (path.starts_with(letter.mac)) {
                    mac = true;
                    path.remove_prefix(letter.mac.size());
                } else {
                    continue;
                }
                seen[i] = true;
                decoded += letter.german;
                break;
            }
            if (i == letters.size()) {
                if (b >= 0x80)
                    return {};
                decoded += path.front();
                path.remove_prefix(1);
            }
        }
    }
    // A standalone Š could be a valid Czech letter. Require the complete
    // pattern and reject mixed trees, including already correct German names.
    if (dos && mac)
        return {};
    for (bool found : seen)
        if (!found)
            return {};
    return result;
}
} // namespace oe::text
