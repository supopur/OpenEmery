#include "oe/vfs/path.hpp"

#include <utf8proc.h>

#include <cstdlib>
#include <memory>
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
    bool ascii = true;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (static_cast<unsigned char>(path[i]) >= 0x80)
            ascii = false;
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
    // Compose before folding: the U of a decomposed Ü must not become a lowercase u.
    // Some ZIP extractors leave DOS bytes. Keep invalid UTF-8 intact for archive repair.
    if (!ascii) {
        utf8proc_uint8_t* data = nullptr;
        const auto size = utf8proc_map(reinterpret_cast<const utf8proc_uint8_t*>(out.data()),
                                       static_cast<utf8proc_ssize_t>(out.size()), &data,
                                       static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPOSE));
        std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> buffer(data, std::free);
        if (size >= 0)
            out.assign(reinterpret_cast<const char*>(buffer.get()), static_cast<std::size_t>(size));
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
