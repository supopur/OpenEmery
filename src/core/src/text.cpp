#include "oe/core/text.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace oe::text {
namespace {

constexpr char32_t kReplacement = 0xFFFD;

void append_utf8(std::string& out, char32_t cp) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        cp = kReplacement;
    }
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

template <bool BigEndian> std::string utf16_to_utf8(ByteView data) {
    std::string out;
    out.reserve(data.size());
    const std::size_t units = data.size() / 2;
    auto unit = [&](std::size_t i) -> char16_t {
        const auto a = data[2 * i];
        const auto b = data[2 * i + 1];
        return BigEndian ? static_cast<char16_t>((a << 8) | b) : static_cast<char16_t>((b << 8) | a);
    };
    for (std::size_t i = 0; i < units; ++i) {
        const char16_t u = unit(i);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 < units) {
                const char16_t lo = unit(i + 1);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    append_utf8(out, 0x10000 + ((char32_t(u) - 0xD800) << 10) + (char32_t(lo) - 0xDC00));
                    ++i;
                    continue;
                }
            }
            append_utf8(out, kReplacement);
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            append_utf8(out, kReplacement);
        } else {
            append_utf8(out, u);
        }
    }
    if (data.size() % 2 != 0) {
        append_utf8(out, kReplacement);
    }
    return out;
}

// Windows-1252 bytes 0x80..0x9F. Undefined positions keep their C1 value.
constexpr std::array<char16_t, 32> kCp1252High = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

// Decodes one UTF-8 sequence at s[i]; returns the code point and advances i.
// Returns kReplacement (advancing one byte) for an invalid or overlong sequence.
char32_t decode_utf8(std::string_view s, std::size_t& i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    int len = 0;
    char32_t cp = 0;
    if (b0 < 0x80) {
        ++i;
        return b0;
    } else if ((b0 & 0xE0) == 0xC0) {
        len = 2;
        cp = b0 & 0x1F;
    } else if ((b0 & 0xF0) == 0xE0) {
        len = 3;
        cp = b0 & 0x0F;
    } else if ((b0 & 0xF8) == 0xF0) {
        len = 4;
        cp = b0 & 0x07;
    } else {
        ++i;
        return kReplacement;
    }
    if (i + static_cast<std::size_t>(len) > s.size()) {
        ++i;
        return kReplacement;
    }
    for (int k = 1; k < len; ++k) {
        const auto b = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if ((b & 0xC0) != 0x80) {
            ++i;
            return kReplacement;
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    static constexpr char32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        ++i;
        return kReplacement;
    }
    i += static_cast<std::size_t>(len);
    return cp;
}

} // namespace

std::string utf16le_to_utf8(ByteView data) { return utf16_to_utf8<false>(data); }
std::string utf16be_to_utf8(ByteView data) { return utf16_to_utf8<true>(data); }

char32_t windows1252_to_unicode(std::uint8_t byte) noexcept {
    if (byte >= 0x80 && byte < 0xA0) {
        return kCp1252High[byte - 0x80];
    }
    return byte; // ASCII, and 0xA0..0xFF equal Latin-1 / Unicode
}

std::optional<std::string> utf8_to_windows1252(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();) {
        const std::size_t start = i;
        const char32_t cp = decode_utf8(utf8, i);
        if (cp == kReplacement && utf8.substr(start, i - start) != "\xEF\xBF\xBD") {
            return std::nullopt; // invalid UTF-8
        }
        if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) {
            out += static_cast<char>(cp);
            continue;
        }
        const auto it = std::find(kCp1252High.begin(), kCp1252High.end(), static_cast<char16_t>(cp));
        if (cp > 0xFFFF || it == kCp1252High.end()) {
            return std::nullopt;
        }
        out += static_cast<char>(0x80 + (it - kCp1252High.begin()));
    }
    return out;
}

std::string windows1252_to_utf8(std::string_view data) {
    std::string out;
    out.reserve(data.size());
    for (char c : data) {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x80) {
            out += c;
        } else {
            append_utf8(out, windows1252_to_unicode(b));
        }
    }
    return out;
}

bool is_valid_utf8(std::string_view data) {
    std::size_t i = 0;
    while (i < data.size()) {
        const std::size_t before = i;
        const char32_t cp = decode_utf8(data, i);
        if (cp == kReplacement) {
            // A literal U+FFFD (EF BF BD) is valid; anything else that decoded to it is not.
            if (i - before != 3) {
                return false;
            }
        }
    }
    return true;
}

Encoding detect_encoding(ByteView data) {
    if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        return Encoding::Utf8Bom;
    }
    if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        return Encoding::Utf16Le;
    }
    if (data.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        return Encoding::Utf16Be;
    }
    const std::string_view sv(reinterpret_cast<const char*>(data.data()), data.size());
    return is_valid_utf8(sv) ? Encoding::Utf8 : Encoding::Windows1252;
}

std::string decode_legacy_text(ByteView data) {
    switch (detect_encoding(data)) {
    case Encoding::Utf8Bom:
        return std::string(reinterpret_cast<const char*>(data.data()) + 3, data.size() - 3);
    case Encoding::Utf16Le:
        return utf16le_to_utf8(data.subspan(2));
    case Encoding::Utf16Be:
        return utf16be_to_utf8(data.subspan(2));
    case Encoding::Utf8:
        return std::string(reinterpret_cast<const char*>(data.data()), data.size());
    case Encoding::Windows1252:
        return windows1252_to_utf8(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    }
    return {};
}

Bytes utf8_to_utf16le(std::string_view utf8) {
    Bytes out;
    out.reserve(utf8.size() * 2);
    auto put = [&](char16_t u) {
        out.push_back(static_cast<std::uint8_t>(u & 0xFF));
        out.push_back(static_cast<std::uint8_t>(u >> 8));
    };
    std::size_t i = 0;
    while (i < utf8.size()) {
        const char32_t cp = decode_utf8(utf8, i);
        if (cp >= 0x10000) {
            const char32_t v = cp - 0x10000;
            put(static_cast<char16_t>(0xD800 + (v >> 10)));
            put(static_cast<char16_t>(0xDC00 + (v & 0x3FF)));
        } else {
            put(static_cast<char16_t>(cp));
        }
    }
    return out;
}

} // namespace oe::text
