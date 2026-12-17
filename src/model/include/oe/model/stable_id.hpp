#pragma once
// The text form of the ids that authored elements keep for life (docs/editor-plan.md 3.2): 13
// characters of base32 (Crockford's digits, lower case), so that the order of the texts is the
// order of the numbers.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace oe::model {

inline constexpr std::string_view kIdDigits = "0123456789abcdefghjkmnpqrstvwxyz";
inline constexpr std::size_t kIdLength = 13; // 5 bits each: 65, one more than needed

inline std::string id_text(std::uint64_t id) {
    std::string out(kIdLength, '0');
    for (std::size_t i = kIdLength; i-- > 0; id >>= 5) {
        out[i] = kIdDigits[id & 31];
    }
    return out;
}

inline std::optional<std::uint64_t> parse_id_text(std::string_view text) {
    if (text.size() != kIdLength || kIdDigits.find(text[0]) > 15) { // the first digit has 4 bits
        return std::nullopt;
    }
    std::uint64_t id = 0;
    for (const char c : text) {
        const auto digit = kIdDigits.find(c);
        if (digit == std::string_view::npos) {
            return std::nullopt;
        }
        id = (id << 5) | digit;
    }
    return id;
}

} // namespace oe::model
