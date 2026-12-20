#include "system_font.hpp"

#include "oe/codec/image/truetype.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace oe::viewer {

namespace {

// Arial (Liberation Sans has its widths), Arial Black and Tahoma where the system has them.
std::vector<std::vector<std::uint8_t>> load_faces() {
    std::vector<std::filesystem::path> paths;
#if defined(_WIN32)
    const char* windir = std::getenv("WINDIR");
    const std::filesystem::path dir = std::filesystem::path(windir ? windir : "C:\\Windows") / "Fonts";
    for (const char* name : {"arial.ttf", "arialbd.ttf", "ariblk.ttf", "tahoma.ttf", "tahomabd.ttf"}) {
        paths.push_back(dir / name);
    }
#elif defined(__APPLE__)
    for (const char* name : {"Arial", "Arial Bold", "Arial Black", "Tahoma", "Tahoma Bold"}) {
        paths.push_back(std::filesystem::path("/System/Library/Fonts/Supplemental") / (std::string(name) + ".ttf"));
    }
#else
    for (const char* dir : {"/usr/share/fonts/truetype/liberation", "/usr/share/fonts/truetype/liberation2",
                            "/usr/share/fonts/liberation", "/usr/share/fonts/liberation-sans",
                            "/usr/share/fonts/TTF", "/usr/share/fonts/truetype/dejavu", "/usr/share/fonts/dejavu"}) {
        for (const char* name : {"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf", "DejaVuSans.ttf",
                                 "DejaVuSans-Bold.ttf"}) {
            paths.push_back(std::filesystem::path(dir) / name);
        }
    }
#endif
    std::vector<std::vector<std::uint8_t>> faces;
    for (const auto& path : paths) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            continue;
        }
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (codec::image::truetype_advance(bytes, 16, U'a') > 0) {
            faces.push_back(std::move(bytes));
        }
    }
    return faces;
}

const auto& system_faces() {
    static const auto faces = load_faces();
    return faces;
}

} // namespace

const std::vector<std::uint8_t>* menu_font() {
    const auto& faces = system_faces();
    return faces.empty() ? nullptr : &faces.front();
}

std::optional<model::BitmapFont> system_font(const model::BitmapFont& legacy, const model::Image& atlas) {
    const auto& faces = system_faces();
    std::uint32_t line_height = 0;
    for (const model::Glyph& g : legacy.glyphs) {
        line_height = std::max(line_height, static_cast<std::uint32_t>(std::max(0, g.y_offset)) + g.height);
    }
    // Where the original draws an "H": its top and baseline within the line.
    const model::Glyph* h = legacy.find(U'H');
    if (faces.empty() || line_height == 0 || !h || !atlas.valid() || h->x + h->width > atlas.width ||
        h->y + h->height > atlas.height) {
        return std::nullopt;
    }
    int top = -1, bottom = -1;
    for (std::uint32_t row = 0; row < h->height; ++row) {
        for (std::uint32_t col = 0; col < h->width; ++col) {
            if (atlas.rgba[(std::size_t{h->y + row} * atlas.width + h->x + col) * 4 + 3] > 96) {
                top = top < 0 ? static_cast<int>(row) : top;
                bottom = static_cast<int>(row);
            }
        }
    }
    if (top < 0 || bottom - top < 3) {
        return std::nullopt;
    }
    const float cap = static_cast<float>(bottom - top + 1);

    constexpr std::u32string_view kSample = U"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    const std::vector<std::uint8_t>* best = nullptr;
    float best_error = 1e30f, best_padding = 0;
    std::vector<float> extra;
    for (const auto& face : faces) {
        // What the original's cells add to this face's advances, and how much that varies.
        extra.clear();
        for (const char32_t c : kSample) {
            const float a = codec::image::truetype_advance(face, cap, c);
            if (const model::Glyph* g = legacy.find(c); g && a > 0) {
                extra.push_back(static_cast<float>(g->width) - a);
            }
        }
        if (extra.empty()) {
            continue;
        }
        std::sort(extra.begin(), extra.end());
        const float padding = extra[extra.size() / 2];
        float error = 0;
        for (const float e : extra) {
            error += std::abs(e - padding);
        }
        error /= static_cast<float>(extra.size());
        if (error < best_error) {
            best_error = error;
            best = &face;
            best_padding = padding;
        }
    }
    if (!best) {
        return std::nullopt;
    }
    constexpr float d = kSystemFontDensity;
    codec::image::TrueTypeCells cells;
    cells.height = line_height * kSystemFontDensity;
    cells.baseline = static_cast<float>(h->y_offset + bottom + 1) * d;
    cells.cap_height = cap * d;
    cells.padding = best_padding * d;
    auto font = codec::image::read_truetype(*best, cells);
    return font ? std::optional(std::move(*font)) : std::nullopt;
}

} // namespace oe::viewer
