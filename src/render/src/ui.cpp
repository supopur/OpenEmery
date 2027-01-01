#include "oe/render/ui.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace oe::render {

UiRect UiRect::intersect(const UiRect& o) const {
    return {std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
}

void UiDrawList::clear() {
    vertices.clear();
    indices.clear();
    batches.clear();
}

void UiDrawList::append(const UiDrawList& other) {
    const auto vertex = static_cast<std::uint32_t>(vertices.size());
    const auto index = static_cast<std::uint32_t>(indices.size());
    vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end());
    indices.reserve(indices.size() + other.indices.size());
    for (const std::uint32_t i : other.indices) {
        indices.push_back(vertex + i);
    }
    for (UiBatch batch : other.batches) {
        batch.first_index += index;
        batches.push_back(batch);
    }
}

void UiDrawList::button_outline(const UiRect& screen, const UiRect& clip, bool hovered) {
    const auto r = screen.intersect(clip);
    if (!(r.width() > 0 && r.height() > 0)) return;
    const auto color = hovered ? 0xffffbaffu : 0xffff38bcu;
    const float t = std::min({hovered ? 3.0f : 2.0f, r.width() * 0.5f, r.height() * 0.5f});
    quad({r.x0, r.y0, r.x1, r.y0 + t}, {}, 0, color, r);
    quad({r.x0, r.y1 - t, r.x1, r.y1}, {}, 0, color, r);
    quad({r.x0, r.y0, r.x0 + t, r.y1}, {}, 0, color, r);
    quad({r.x1 - t, r.y0, r.x1, r.y1}, {}, 0, color, r);
}

void UiDrawList::line(float x, float y, float end_x, float end_y, float width, std::uint32_t color,
                      const UiRect& clip) {
    const float dx = end_x - x, dy = end_y - y;
    const float len = std::hypot(dx, dy), r = width * 0.5f;
    if (!(len > 0) || !std::isfinite(len) || !(r > 0) || clip.width() <= width || clip.height() <= width)
        return;
    float start = 0, end = 1;
    const auto cut = [&](float p, float d, float lo, float hi) {
        if (d == 0) return p >= lo && p <= hi;
        float a = (lo - p) / d, b = (hi - p) / d;
        start = std::max(start, std::min(a, b));
        end = std::min(end, std::max(a, b));
        return start < end;
    };
    if (!cut(x, dx, clip.x0 + r, clip.x1 - r) || !cut(y, dy, clip.y0 + r, clip.y1 - r)) return;
    const float nx = -dy / len * r, ny = dx / len * r;
    const auto base = static_cast<std::uint32_t>(vertices.size());
    const auto corner = [&](float t, float side) {
        vertices.push_back({x + t * dx + side * nx, y + t * dy + side * ny, 0, 0, color});
    };
    corner(start, -1);
    corner(end, -1);
    corner(end, 1);
    corner(start, 1);
    if (batches.empty() || batches.back().texture || batches.back().repeat)
        batches.push_back({0, false, static_cast<std::uint32_t>(indices.size()), 0});
    indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    batches.back().index_count += 6;
}

void UiDrawList::disc(float x, float y, float radius, std::uint32_t color) {
    if (!(radius > 0.5f) || !std::isfinite(x + y + radius)) {
        return;
    }
    constexpr std::uint32_t kSides = 32;
    const auto base = static_cast<std::uint32_t>(vertices.size());
    const std::uint32_t clear_edge = color & 0x00ffffffu;
    vertices.push_back({x, y, 0, 0, color});
    for (std::uint32_t i = 0; i < kSides; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(kSides);
        const float c = std::cos(a), s = std::sin(a);
        vertices.push_back({x + c * (radius - 0.5f), y + s * (radius - 0.5f), 0, 0, color});
        vertices.push_back({x + c * (radius + 0.5f), y + s * (radius + 0.5f), 0, 0, clear_edge});
    }
    if (batches.empty() || batches.back().texture || batches.back().repeat) {
        batches.push_back({0, false, static_cast<std::uint32_t>(indices.size()), 0});
    }
    for (std::uint32_t i = 0; i < kSides; ++i) {
        const std::uint32_t a = base + 1 + 2 * i, b = base + 1 + 2 * ((i + 1) % kSides);
        indices.insert(indices.end(), {base, a, b, a, a + 1, b + 1, a, b + 1, b});
    }
    batches.back().index_count += 9 * kSides;
}

void UiDrawList::quad(const UiRect& rect, const UiRect& uv, std::uint32_t texture, std::uint32_t color,
                      const UiRect& clip, bool repeat) {
    const UiRect r = rect.intersect(clip);
    if (r.empty() || rect.empty() || (color >> 24) == 0) {
        return;
    }
    // Texture coordinates of the cut rectangle, by linear interpolation.
    const float su = uv.width() / rect.width(), sv = uv.height() / rect.height();
    const float u0 = uv.x0 + (r.x0 - rect.x0) * su, u1 = uv.x0 + (r.x1 - rect.x0) * su;
    const float v0 = uv.y0 + (r.y0 - rect.y0) * sv, v1 = uv.y0 + (r.y1 - rect.y0) * sv;
    const auto base = static_cast<std::uint32_t>(vertices.size());
    vertices.push_back({r.x0, r.y0, u0, v0, color});
    vertices.push_back({r.x1, r.y0, u1, v0, color});
    vertices.push_back({r.x1, r.y1, u1, v1, color});
    vertices.push_back({r.x0, r.y1, u0, v1, color});
    if (batches.empty() || batches.back().texture != texture || batches.back().repeat != repeat) {
        batches.push_back({texture, repeat, static_cast<std::uint32_t>(indices.size()), 0});
    }
    indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    batches.back().index_count += 6;
}

UiFont::UiFont(model::BitmapFont font, std::uint32_t texture, std::uint32_t atlas_width,
               std::uint32_t atlas_height, float density)
    : font_(std::move(font)), texture_(texture), atlas_w_(static_cast<float>(std::max(atlas_width, 1u))),
      atlas_h_(static_cast<float>(std::max(atlas_height, 1u))), density_(std::max(density, 0.01f)) {
    for (std::size_t i = 0; i < font_.glyphs.size(); ++i) {
        const auto& g = font_.glyphs[i];
        line_height_ = std::max(line_height_, static_cast<float>(g.y_offset + static_cast<std::int32_t>(g.height)));
        if (g.codepoint < 256 && latin_[g.codepoint] == 0 && (g.codepoint != 0 || g.width > 0)) {
            latin_[g.codepoint] = static_cast<std::int32_t>(i) + 1;
        }
    }
    line_height_ /= density_;
}

const model::Glyph* UiFont::glyph(char32_t c) const {
    if (c < 256) {
        const std::int32_t i = latin_[c];
        return i > 0 ? &font_.glyphs[static_cast<std::size_t>(i - 1)] : nullptr;
    }
    return font_.find(c);
}

char32_t next_code_point(std::string_view s, std::size_t& pos) {
    const auto b0 = static_cast<unsigned char>(s[pos++]);
    if (b0 < 0x80) {
        return b0;
    }
    int extra = b0 >= 0xf0 ? 3 : b0 >= 0xe0 ? 2 : b0 >= 0xc0 ? 1 : -1;
    if (extra < 0) {
        return 0xfffd;
    }
    char32_t c = b0 & (0x3f >> extra);
    for (; extra > 0; --extra) {
        if (pos >= s.size() || (static_cast<unsigned char>(s[pos]) & 0xc0) != 0x80) {
            return 0xfffd;
        }
        c = (c << 6) | (static_cast<unsigned char>(s[pos++]) & 0x3f);
    }
    return c;
}

namespace {

float advance(const UiTextStyle& style, char32_t c) {
    const model::Glyph* g = style.font->glyph(c);
    if (!g) {
        g = style.font->glyph(U'?');
    }
    return g ? (static_cast<float>(g->width) / style.font->density() + style.char_spacing) * style.scale : 0.0f;
}

float width_of(std::string_view s, const UiTextStyle& style) {
    float w = 0;
    for (std::size_t pos = 0; pos < s.size();) {
        w += advance(style, next_code_point(s, pos));
    }
    // The spacing after the last glyph is not part of the text.
    return s.empty() ? 0.0f : std::max(0.0f, w - style.char_spacing * style.scale);
}

// Lines of the text as [begin, end) byte ranges; reused between calls so that
// drawing does not allocate in steady state.
thread_local std::vector<std::pair<std::size_t, std::size_t>> t_lines;

void break_lines(std::string_view s, float max_width, const UiTextStyle& style) {
    t_lines.clear();
    std::size_t line_start = 0;
    while (line_start <= s.size()) {
        std::size_t nl = s.find('\n', line_start);
        if (style.single_line || nl == std::string_view::npos) {
            nl = s.size();
        }
        // Wrap [line_start, nl) at spaces.
        std::size_t start = line_start;
        while (true) {
            std::size_t end = nl, last_space = std::string_view::npos;
            float w = 0;
            for (std::size_t pos = start; pos < nl;) {
                const std::size_t here = pos;
                const char32_t c = next_code_point(s, pos);
                if (c == U' ') {
                    last_space = here;
                }
                w += advance(style, c);
                if (!style.single_line && w - style.char_spacing * style.scale > max_width && here > start) {
                    end = last_space != std::string_view::npos && last_space > start ? last_space : here;
                    break;
                }
            }
            t_lines.emplace_back(start, end);
            if (end >= nl) {
                break;
            }
            start = s[end] == ' ' ? end + 1 : end;
        }
        line_start = nl + 1;
        if (nl >= s.size()) {
            break;
        }
    }
}

} // namespace

float text_width(std::string_view utf8, const UiTextStyle& style) {
    return style.font ? width_of(utf8, style) : 0.0f;
}

float draw_text(UiDrawList& list, std::string_view utf8, const UiRect& box, const UiTextStyle& style,
                const UiRect& clip) {
    if (!style.font || utf8.empty()) {
        return 0;
    }
    const UiFont& font = *style.font;
    break_lines(utf8, box.width(), style);
    const float line_h = (font.line_height() + style.line_spacing) * style.scale;
    const float total = line_h * static_cast<float>(t_lines.size()) - style.line_spacing * style.scale;
    float y = box.y0;
    if (style.valign == model::UiVAlign::Center) {
        y = box.y0 + (box.height() - total) * 0.5f;
    } else if (style.valign == model::UiVAlign::Bottom) {
        y = box.y1 - total;
    }
    y = std::round(y);
    const UiRect cut = box.intersect(clip);
    for (const auto& [begin, end] : t_lines) {
        const std::string_view line = utf8.substr(begin, end - begin);
        float x = box.x0;
        if (style.halign != model::UiHAlign::Left) {
            const float w = width_of(line, style);
            x = style.halign == model::UiHAlign::Center ? box.x0 + (box.width() - w) * 0.5f : box.x1 - w;
        }
        if (style.snap_x) {
            x = std::round(x);
        }
        for (std::size_t pos = 0; pos < line.size();) {
            char32_t c = next_code_point(line, pos);
            const model::Glyph* g = font.glyph(c);
            if (!g) {
                g = font.glyph(U'?');
            }
            if (!g) {
                continue;
            }
            const float gw = static_cast<float>(g->width) / font.density() * style.scale;
            const float gh = static_cast<float>(g->height) / font.density() * style.scale;
            const float gy = y + static_cast<float>(g->y_offset) / font.density() * style.scale;
            if (c != U' ' && g->width > 0) {
                const UiRect uv{static_cast<float>(g->x) / font.atlas_width(), static_cast<float>(g->y) / font.atlas_height(),
                                static_cast<float>(g->x + g->width) / font.atlas_width(),
                                static_cast<float>(g->y + g->height) / font.atlas_height()};
                list.quad({x, gy, x + gw, gy + gh}, uv, font.texture(), style.color, cut);
            }
            x += gw + style.char_spacing * style.scale;
        }
        y += line_h;
    }
    return total;
}

} // namespace oe::render
