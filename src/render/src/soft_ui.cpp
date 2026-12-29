#include "oe/render/soft_ui.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {

struct Texel {
    float r = 0, g = 0, b = 0, a = 0;
};

Texel at(const model::Image& image, int x, int y) {
    x = std::clamp(x, 0, static_cast<int>(image.width) - 1);
    y = std::clamp(y, 0, static_cast<int>(image.height) - 1);
    const auto* p = &image.rgba[(static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4];
    return {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2]), static_cast<float>(p[3])};
}

// Bilinear; colours weighted by alpha, so that clear texels do not darken an edge.
void add(const model::Image& image, float x, float y, Texel& sum) {
    x -= 0.5f;
    y -= 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            const float w = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
            if (w <= 0) {
                continue;
            }
            const Texel t = at(image, static_cast<int>(fx) + i, static_cast<int>(fy) + j);
            sum.r += w * t.a * t.r;
            sum.g += w * t.a * t.g;
            sum.b += w * t.a * t.b;
            sum.a += w * t.a;
        }
    }
}

// The part of a texture a rectangle shows is all opaque white, as under every plain area.
bool white(const model::Image& image, float u0, float v0, float u1, float v1) {
    const int x0 = static_cast<int>(std::floor(u0 - 0.5f)), x1 = static_cast<int>(std::ceil(u1 + 0.5f));
    const int y0 = static_cast<int>(std::floor(v0 - 0.5f)), y1 = static_cast<int>(std::ceil(v1 + 0.5f));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const Texel t = at(image, x, y);
            if (t.r + t.g + t.b + t.a < 4 * 255) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

void draw_ui(const UiDrawList& list, std::span<const model::Image> textures, model::Image& target) {
    for (const UiBatch& batch : list.batches) {
        const model::Image* image = batch.texture > 0 && batch.texture < textures.size() && textures[batch.texture].valid() &&
                                            textures[batch.texture].width > 0 && textures[batch.texture].height > 0
                                        ? &textures[batch.texture]
                                        : nullptr;
        for (std::uint32_t i = 0; i + 6 <= batch.index_count; i += 6) {
            const auto* index = &list.indices[batch.first_index + i];
            const UiVertex& a = list.vertices[index[0]]; // top left
            const UiVertex& b = list.vertices[index[2]]; // bottom right
            if (list.vertices[index[1]].y != a.y || b.x <= a.x || b.y <= a.y) {
                continue;
            }
            const int x0 = std::max(0, static_cast<int>(std::floor(a.x)));
            const int y0 = std::max(0, static_cast<int>(std::floor(a.y)));
            const int x1 = std::min(static_cast<int>(target.width), static_cast<int>(std::ceil(b.x)));
            const int y1 = std::min(static_cast<int>(target.height), static_cast<int>(std::ceil(b.y)));
            const auto channel = [&](int c) { return static_cast<float>((a.color >> (8 * c)) & 255u) / 255; };
            const float tint[4] = {channel(0), channel(1), channel(2), channel(3)};
            float u = 0, v = 0, du = 0, dv = 0;
            int nx = 1, ny = 1;
            bool plain = image == nullptr;
            if (image) {
                const auto w = static_cast<float>(image->width), h = static_cast<float>(image->height);
                u = a.u * w, v = a.v * h;
                du = (b.u * w - u) / (b.x - a.x), dv = (b.v * h - v) / (b.y - a.y);
                // Smaller than its texels: the average of several, one per texel.
                nx = std::clamp(static_cast<int>(std::ceil(std::abs(du) - 0.01f)), 1, 16);
                ny = std::clamp(static_cast<int>(std::ceil(std::abs(dv) - 0.01f)), 1, 16);
                plain = du > 0 && dv > 0 && (b.u * w - u) * (b.v * h - v) < 4096 && white(*image, u, v, b.u * w, b.v * h);
            }
            for (int y = y0; y < y1; ++y) {
                const float in_y = std::min(b.y, static_cast<float>(y + 1)) - std::max(a.y, static_cast<float>(y));
                auto* out = &target.rgba[(static_cast<std::size_t>(y) * target.width + static_cast<std::size_t>(x0)) * 4];
                for (int x = x0; x < x1; ++x, out += 4) {
                    const float in_x = std::min(b.x, static_cast<float>(x + 1)) - std::max(a.x, static_cast<float>(x));
                    Texel t{255, 255, 255, 255};
                    if (!plain) {
                        t = {};
                        for (int j = 0; j < ny; ++j) {
                            for (int k = 0; k < nx; ++k) {
                                add(*image,
                                    u + (static_cast<float>(x) + (static_cast<float>(k) + 0.5f) / static_cast<float>(nx) - a.x) * du,
                                    v + (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / static_cast<float>(ny) - a.y) * dv, t);
                            }
                        }
                        if (t.a <= 0) {
                            continue;
                        }
                        t.r /= t.a, t.g /= t.a, t.b /= t.a;
                        t.a /= static_cast<float>(nx * ny);
                    }
                    const float alpha = t.a / 255 * tint[3] * in_x * in_y;
                    const float colour[3] = {t.r * tint[0], t.g * tint[1], t.b * tint[2]};
                    for (int c = 0; c < 3; ++c) {
                        const auto under = static_cast<float>(out[c]);
                        out[c] = static_cast<std::uint8_t>(std::lround(under + (colour[c] - under) * alpha));
                    }
                    const auto under = static_cast<float>(out[3]);
                    out[3] = static_cast<std::uint8_t>(std::lround(under + (255 - under) * alpha));
                }
            }
        }
    }
}

} // namespace oe::render
