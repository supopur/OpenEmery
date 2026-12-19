#pragma once

#include <string>
#include <string_view>

namespace oe::text {

// Encode a UTF-8 path, retaining directory separators and URI unreserved characters.
inline std::string uri_path(std::string_view path) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char byte : path) {
        const auto c = static_cast<unsigned char>(byte);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out += byte;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// Absolute path with forward slashes, as returned by filesystem::path::generic_u8string().
inline std::string file_uri(std::string_view path) {
    if (path.size() >= 3 && path[1] == ':' && path[2] == '/') {
        return "file:///" + std::string(path.substr(0, 2)) + uri_path(path.substr(2));
    }
    return (path.starts_with("//") ? "file:" : "file://") + uri_path(path);
}

} // namespace oe::text
