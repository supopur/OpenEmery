#include "oe/editor/preferences.hpp"

#include <charconv>
#include <fstream>
#include <iterator>
#include <system_error>

namespace oe::editor {
namespace {

// Window sizes outside this are a damaged file, not a wish.
constexpr std::uint32_t kMinWindow = 320, kMaxWindow = 16384;

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

struct SizeKey {
    std::string_view name;
    std::uint32_t Preferences::* member;
};
struct FlagKey {
    std::string_view name;
    bool Preferences::* member;
};
constexpr SizeKey kSizes[] = {{"window_width", &Preferences::window_width},
                              {"window_height", &Preferences::window_height}};
constexpr FlagKey kFlags[] = {{"show_viewport", &Preferences::show_viewport},
                              {"show_outliner", &Preferences::show_outliner},
                              {"show_inspector", &Preferences::show_inspector},
                              {"show_assets", &Preferences::show_assets},
                              {"show_log", &Preferences::show_log}};

} // namespace

Preferences parse_preferences(std::string_view text) {
    Preferences out;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));
        for (const auto& k : kSizes) {
            std::uint32_t n = 0;
            const auto r = std::from_chars(value.data(), value.data() + value.size(), n);
            if (key == k.name && r.ec == std::errc{} && r.ptr == value.data() + value.size() &&
                n >= kMinWindow && n <= kMaxWindow) {
                out.*k.member = n;
            }
        }
        for (const auto& k : kFlags) {
            if (key == k.name && (value == "true" || value == "false")) {
                out.*k.member = value == "true";
            }
        }
    }
    return out;
}

std::string write_preferences(const Preferences& preferences) {
    std::string out;
    for (const auto& k : kSizes) {
        out += std::string(k.name) + " = " + std::to_string(preferences.*k.member) + "\n";
    }
    for (const auto& k : kFlags) {
        out += std::string(k.name) + " = " + (preferences.*k.member ? "true" : "false") + "\n";
    }
    return out;
}

Preferences load_preferences(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    std::string text;
    // The file is a few hundred bytes; do not read something huge that is in its place.
    text.resize(64 * 1024);
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return parse_preferences(text);
}

Result<void> save_preferences(const std::filesystem::path& file, const Preferences& preferences) {
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        const std::string text = write_preferences(preferences);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            return make_error("cannot write the preferences");
        }
    }
    std::error_code error;
    std::filesystem::rename(temporary, file, error);
    if (error) {
        return make_error("cannot replace the preferences: " + error.message());
    }
    return {};
}

} // namespace oe::editor
