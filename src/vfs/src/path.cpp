#include "oe/vfs/path.hpp"

#include <vector>

namespace oe::vfs {

std::string normalize(std::string_view path) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    auto flush = [&](std::size_t end) {
        std::string_view seg = path.substr(start, end - start);
        if (seg.empty() || seg == ".") {
            // skip
        } else if (seg == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else {
            parts.push_back(seg);
        }
    };
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '/' || path[i] == '\\') {
            flush(i);
            start = i + 1;
        }
    }
    flush(path.size());

    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) {
            out += '/';
        }
        out += parts[i];
    }
    return out;
}

std::string fold_case(std::string_view normalized) {
    std::string out(normalized);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

ParsedPath parse(std::string_view virtual_path) {
    ParsedPath result;
    const std::size_t colon = virtual_path.find(':');
    const std::size_t slash = virtual_path.find_first_of("/\\");
    if (colon != std::string_view::npos && colon > 1 && (slash == std::string_view::npos || colon < slash)) {
        result.device = fold_case(virtual_path.substr(0, colon));
        virtual_path.remove_prefix(colon + 1);
    }
    result.path = normalize(virtual_path);
    return result;
}

} // namespace oe::vfs
