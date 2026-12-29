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

// CSS as people write it for RmlUi: pixels become its density-independent ones, so that pages grow with
// the interface; background pictures become its image decorator; borders lose their style. A style
// sheet, and what stands between the braces of a rule or in style="".
std::string translate_css(const std::string& css);
std::string translate_declarations(const std::string& css);

// `path` as written in the file `from`: relative to it, or from the mod's root with "mod:" or "/".
// Never leaves the root.
std::string resolve_path(const std::string& from, const std::string& path);

} // namespace oe::webui
