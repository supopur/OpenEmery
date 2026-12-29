#pragma once
// Turns the HTML people write into the stricter documents RmlUi reads, and takes the scripts out.

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace oe::webui {

struct PageScriptSource {
    std::string name; // for error messages
    std::string code;
};

struct PreparedPage {
    std::string markup;
    std::vector<PageScriptSource> scripts; // in the order they run
    std::vector<std::string> problems;
};

using ReadFile = std::function<std::optional<std::string>(const std::string&)>;

// `model` names the page's data for RmlUi, whatever the author called it.
PreparedPage prepare_page(const std::string& html, const std::string& path, const std::string& model,
                          const ReadFile& read);

// CSS pixels become RmlUi's density-independent ones, so that pages grow with the interface.
std::string scale_pixels(const std::string& css);

// `path` as written in the file `from`: relative to it, or from the mod's root with "mod:" or "/".
// Never leaves the root.
std::string resolve_path(const std::string& from, const std::string& path);

} // namespace oe::webui
