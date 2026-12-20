#include "oe/core/archive_names.hpp"

#include <array>

namespace oe::text {

std::vector<std::string> decode_german_archive_names(std::span<const std::string_view> names) {
    // Some ZIP extractors preserve DOS bytes. Others interpret the same bytes as
    // Mac Central European, sometimes with decomposed combining marks.
    struct Letter {
        std::string_view dos, mac, decomposed, german;
    };
    constexpr std::array letters{
        Letter{"\x81", "Ā", "A\u0304", "ü"},
        Letter{"\x84", "Ą", "A\u0328", "ä"},
        Letter{"\x94", "Ē", "E\u0304", "ö"},
        Letter{"\xe1", "Š", "S\u030c", "ß"},
    };
    std::array<bool, letters.size()> seen{};
    bool dos = false, mac = false;
    std::vector<std::string> result;
    for (auto path : names) {
        auto& decoded = result.emplace_back();
        while (!path.empty()) {
            std::size_t i = 0;
            for (; i < letters.size(); ++i) {
                const auto& letter = letters[i];
                if (path.starts_with(letter.decomposed)) {
                    mac = true;
                    path.remove_prefix(letter.decomposed.size());
                } else if (path.starts_with(letter.mac)) {
                    mac = true;
                    path.remove_prefix(letter.mac.size());
                } else if (path.starts_with(letter.dos)) {
                    dos = true;
                    path.remove_prefix(letter.dos.size());
                } else {
                    continue;
                }
                seen[i] = true;
                decoded += letter.german;
                break;
            }
            if (i == letters.size()) {
                if (static_cast<unsigned char>(path.front()) >= 0x80)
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
