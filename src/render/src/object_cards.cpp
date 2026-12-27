#include "oe/render/object_cards.hpp"

#include "oe/codec/image/bc1.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh_lod.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace oe::render {
namespace {

constexpr std::uint32_t kSamples = 2; // along each side of a pixel
constexpr std::uint32_t kGutter = 4;  // pixels around a picture, so that small mips stay apart
constexpr std::uint32_t kSlot = kCardPixels + 2 * kGutter;
constexpr std::uint32_t kColumns = 3, kRows = 2;
constexpr std::uint32_t kWidth = 128, kHeight = kRows * kSlot; // whole BC blocks at every level
constexpr std::uint32_t kLevels = 3;
constexpr std::uint64_t kFewTriangles = 16; // cards would save next to nothing

static_assert(kColumns * kSlot <= kWidth && kHeight % 16 == 0);

float linear(float srgb) {
    return srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
}
float encoded(float x) {
    return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f;
}
const std::array<float, 256>& linear_table() {
    static const auto table = [] {
        std::array<float, 256> t{};
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = linear(static_cast<float>(i) / 255);
        }
        return t;
    }();
    return table;
}

// One side: which axes run along the picture, and where the viewer stands.
struct Side {
    int u, v, depth;
    float towards; // +1: seen from the positive end of the depth axis
};
constexpr std::array<Side, 5> kSides{{{0, 1, 2, 1}, {1, 2, 0, 1}, {1, 2, 0, -1}, {0, 2, 1, 1}, {0, 2, 1, -1}}};

float part(const Vec3& v, int axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
void set_part(Vec3& v, int axis, float value) {
    (axis == 0 ? v.x : axis == 1 ? v.y : v.z) = value;
}

struct Sample {
    float depth = -std::numeric_limits<float>::infinity(); // towards the viewer
    Vec3 color{}, normal{};
    bool holes = false; // of an alpha-tested material
};
struct Pixel {
    Vec3 color{};
    float alpha = 0;
};

// Scales the alpha of a level so that the alpha test keeps as much of it as there is. Averaging alone
// makes thin things (a lamp post, twigs) vanish.
void keep_coverage(std::vector<Pixel>& pixels) {
    double sum = 0;
    std::vector<float> values;
    for (const Pixel& p : pixels) {
        if (p.alpha > 0) {
            values.push_back(p.alpha);
            sum += static_cast<double>(p.alpha);
        }
    }
    if (values.empty()) {
        return;
    }
    const auto kept = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(sum)), 1, values.size());
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(kept - 1), values.end(),
                     std::greater<>());
    const float scale = std::max(0.55f / values[kept - 1], 0.0f);
    for (Pixel& p : pixels) {
        p.alpha = std::min(p.alpha * scale, 1.0f);
    }
}

// Pixels without a colour take their neighbours', so that filtering does not darken the edges.
void spread_colors(std::vector<Pixel>& pixels, std::uint32_t width, std::uint32_t height) {
    std::vector<std::uint8_t> known(pixels.size());
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        known[i] = pixels[i].alpha > 0;
    }
    for (std::uint32_t pass = 0; pass < 2 * kGutter; ++pass) {
        const auto before = known;
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::size_t at = std::size_t{y} * width + x;
                if (before[at]) {
                    continue;
                }
                Vec3 sum{};
                float n = 0;
                const auto take = [&](std::size_t from) {
                    if (before[from]) {
                        sum = sum + pixels[from].color;
                        ++n;
                    }
                };
                if (x > 0) take(at - 1);
                if (x + 1 < width) take(at + 1);
                if (y > 0) take(at - width);
                if (y + 1 < height) take(at + width);
                if (n > 0) {
                    pixels[at].color = sum * (1 / n);
                    known[at] = 1;
                }
            }
        }
    }
}

std::uint8_t byte(float x) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255));
}

} // namespace

Material card_material(std::uint32_t texture) {
    Material m;
    m.texture = texture;
    m.alpha = AlphaMode::Test;
    m.clamp_texture = true;
    return m;
}

std::optional<model::Texture> add_object_cards(RenderMesh& mesh, const CardTexture& texture) {
    if (!mesh.lods || !mesh.allow_lod || !mesh.skinned_vertices.empty() || mesh.vertices.empty()) {
        return std::nullopt;
    }
    const MeshLods& levels = *mesh.lods;
    const auto triangles = [](const std::vector<Submesh>& parts) {
        std::uint64_t n = 0;
        for (const Submesh& sm : parts) {
            n += sm.index_count / 3;
        }
        return n;
    };
    // Pictures are made from a level of 64 clusters: finer things than a sample do not show.
    const std::vector<Submesh>* parts = &mesh.submeshes;
    const std::vector<Submesh>* coarsest = &mesh.submeshes;
    for (std::size_t i = 0; i < levels.levels.size(); ++i) {
        if (!levels.levels[i].empty()) {
            parts = i < 3 ? &levels.levels[i] : parts;
            coarsest = &levels.levels[i];
        }
    }
    if (triangles(*coarsest) <= kFewTriangles) {
        return std::nullopt;
    }
    const auto vertex = [&](std::uint32_t i) -> const Vertex& {
        return i < mesh.vertices.size() ? mesh.vertices[i] : levels.extra.vertices[i - mesh.vertices.size()];
    };
    const auto index = [&](std::uint32_t i) {
        return i < mesh.indices.size() ? mesh.indices[i] : levels.extra.indices[i - mesh.indices.size()];
    };
    Vec3 lo = mesh.vertices.front().position, hi = lo;
    for (const Vertex& v : mesh.vertices) {
        lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
        hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
    }
    const Vec3 size = hi - lo;
    const float longest = std::max({size.x, size.y, size.z});
    if (!(longest > 0) || !std::isfinite(longest)) {
        return std::nullopt;
    }
    const float unit = longest / static_cast<float>(kCardPixels); // of a pixel

    struct Look {
        bool drawn = false, holes = false;
        Vec3 color{1, 1, 1};
        model::Image picture;
    };
    std::vector<Look> looks(mesh.materials.size());
    for (const Submesh& sm : *parts) {
        if (sm.material >= looks.size() || sm.index_count == 0 || looks[sm.material].drawn) {
            continue;
        }
        const Material& m = mesh.materials[sm.material];
        const bool glass = m.shading == Shading::Glass;
        if (m.shading != Shading::Surface && !glass) {
            continue;
        }
        if (m.alpha == AlphaMode::Blend && !glass) {
            continue; // a shadow blob or a glow
        }
        Look& look = looks[sm.material];
        look.drawn = true;
        look.holes = m.alpha == AlphaMode::Test;
        look.color = {m.color.x, m.color.y, m.color.z};
        look.picture = texture(sm.material);
    }

    std::vector<Pixel> sheet(std::size_t{kWidth} * kHeight);
    std::vector<Vertex> corners;
    std::vector<std::uint32_t> quads;
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size() + levels.extra.vertices.size());
    std::vector<Sample> samples;
    const auto& to_linear = linear_table();
    for (std::size_t s = 0; s < kSides.size(); ++s) {
        const Side& side = kSides[s];
        const auto pixels_along = [&](int axis) {
            return std::clamp(static_cast<std::uint32_t>(std::ceil(part(size, axis) / unit)), 1u, kCardPixels);
        };
        const std::uint32_t width = pixels_along(side.u), height = pixels_along(side.v);
        const std::uint32_t across = width * kSamples, down = height * kSamples;
        samples.assign(std::size_t{across} * down, {});
        const float per_unit = static_cast<float>(kSamples) / unit;
        for (const Submesh& sm : *parts) {
            if (sm.material >= looks.size() || !looks[sm.material].drawn) {
                continue;
            }
            const Look& look = looks[sm.material];
            const model::Image& image = look.picture;
            const bool textured = image.valid() && image.width > 0 && image.height > 0;
            for (std::uint32_t t = 0; t + 2 < sm.index_count; t += 3) {
                const std::array<const Vertex*, 3> v{&vertex(index(sm.first_index + t)),
                                                     &vertex(index(sm.first_index + t + 1)),
                                                     &vertex(index(sm.first_index + t + 2))};
                std::array<float, 3> x{}, y{}, z{};
                for (std::size_t k = 0; k < 3; ++k) {
                    x[k] = (part(v[k]->position, side.u) - part(lo, side.u)) * per_unit;
                    y[k] = (part(v[k]->position, side.v) - part(lo, side.v)) * per_unit;
                    z[k] = part(v[k]->position, side.depth) * side.towards;
                }
                const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
                if (!(std::abs(area) > 1e-6f)) {
                    continue; // seen from its edge
                }
                const auto first = [](float a, float b, float c) {
                    return static_cast<std::uint32_t>(std::max(0.0f, std::ceil(std::min({a, b, c}) - 0.5f)));
                };
                const auto last = [](float a, float b, float c, std::uint32_t n) {
                    const float m = std::floor(std::max({a, b, c}) - 0.5f);
                    return m < 0 ? 0u : std::min(static_cast<std::uint32_t>(m) + 1, n); // one past
                };
                const std::uint32_t x1 = last(x[0], x[1], x[2], across), y1 = last(y[0], y[1], y[2], down);
                for (std::uint32_t py = first(y[0], y[1], y[2]); py < y1; ++py) {
                    for (std::uint32_t px = first(x[0], x[1], x[2]); px < x1; ++px) {
                        const float cx = static_cast<float>(px) + 0.5f, cy = static_cast<float>(py) + 0.5f;
                        const float b1 = ((cx - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (cy - y[0])) / area;
                        const float b2 = ((x[1] - x[0]) * (cy - y[0]) - (cx - x[0]) * (y[1] - y[0])) / area;
                        const float b0 = 1 - b1 - b2;
                        if (b0 < 0 || b1 < 0 || b2 < 0) {
                            continue;
                        }
                        const float depth = b0 * z[0] + b1 * z[1] + b2 * z[2];
                        Sample& at = samples[std::size_t{py} * across + px];
                        if (depth <= at.depth) {
                            continue;
                        }
                        Vec3 color = look.color;
                        if (textured) {
                            const auto wrap = [](float a, std::uint32_t n) {
                                const float f = a - std::floor(a);
                                return std::min(static_cast<std::uint32_t>(f * static_cast<float>(n)), n - 1);
                            };
                            const float tu = b0 * v[0]->uv.x + b1 * v[1]->uv.x + b2 * v[2]->uv.x;
                            const float tv = b0 * v[0]->uv.y + b1 * v[1]->uv.y + b2 * v[2]->uv.y;
                            if (!std::isfinite(tu) || !std::isfinite(tv)) {
                                continue;
                            }
                            const std::uint8_t* texel =
                                image.rgba.data() +
                                (std::size_t{wrap(tv, image.height)} * image.width + wrap(tu, image.width)) * 4;
                            if (look.holes && texel[3] < 128) {
                                continue;
                            }
                            color = {color.x * to_linear[texel[0]], color.y * to_linear[texel[1]],
                                     color.z * to_linear[texel[2]]};
                        }
                        const std::uint32_t tint = v[0]->color;
                        color = {color.x * static_cast<float>(tint & 0xff) / 255,
                                 color.y * static_cast<float>(tint >> 8 & 0xff) / 255,
                                 color.z * static_cast<float>(tint >> 16 & 0xff) / 255};
                        Vec3 normal = v[0]->normal * b0 + v[1]->normal * b1 + v[2]->normal * b2;
                        if (part(normal, side.depth) * side.towards < 0) {
                            normal = normal * -1.0f; // both sides of a face are lit alike
                        }
                        at = {depth, color, normal, look.holes};
                    }
                }
            }
        }
        // To pixels; the card stands at the mean depth of what is seen.
        double depth = 0;
        float nearest = -std::numeric_limits<float>::infinity();
        std::size_t seen = 0, leafy = 0;
        Vec3 normal{};
        std::vector<Pixel> pixels(std::size_t{width} * height);
        for (std::uint32_t py = 0; py < down; ++py) {
            for (std::uint32_t px = 0; px < across; ++px) {
                const Sample& from = samples[std::size_t{py} * across + px];
                if (!std::isfinite(from.depth)) {
                    continue;
                }
                Pixel& to = pixels[std::size_t{py / kSamples} * width + px / kSamples];
                to.color = to.color + from.color;
                to.alpha += 1;
                depth += static_cast<double>(from.depth);
                nearest = std::max(nearest, from.depth);
                leafy += from.holes;
                normal = normal + from.normal;
                ++seen;
            }
        }
        if (seen == 0) {
            continue;
        }
        for (Pixel& p : pixels) {
            if (p.alpha > 0) {
                p.color = p.color * (1 / p.alpha);
                p.alpha /= kSamples * kSamples;
            }
        }
        keep_coverage(pixels);
        const std::uint32_t left = static_cast<std::uint32_t>(s) % kColumns * kSlot + kGutter;
        const std::uint32_t top = static_cast<std::uint32_t>(s) / kColumns * kSlot + kGutter;
        for (std::uint32_t y = 0; y < height; ++y) {
            std::copy_n(pixels.begin() + static_cast<std::ptrdiff_t>(std::size_t{y} * width), width,
                        sheet.begin() + static_cast<std::ptrdiff_t>(std::size_t{top + y} * kWidth + left));
        }
        const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
        Vec3 facing{};
        set_part(facing, side.depth, side.towards);
        if (length > 1e-6f && std::isfinite(length)) {
            facing = normal * (1 / length);
        }
        // From above a house is its roof: the side pictures must not rise through it. A tree's crown stays
        // at its mean height, where it is right from low views too.
        const bool roof = s == 0 && leafy * 2 < seen;
        const float at = roof ? nearest : static_cast<float>(depth / static_cast<double>(seen));
        const auto first = base + static_cast<std::uint32_t>(corners.size());
        for (const auto& [u, v] : {std::pair{0u, 0u}, {1u, 0u}, {1u, 1u}, {0u, 1u}}) {
            Vertex c;
            set_part(c.position, side.u, part(lo, side.u) + static_cast<float>(u * width) * unit);
            set_part(c.position, side.v, part(lo, side.v) + static_cast<float>(v * height) * unit);
            set_part(c.position, side.depth, at * side.towards);
            c.normal = facing;
            c.uv = {static_cast<float>(left + u * width) / kWidth, static_cast<float>(top + v * height) / kHeight};
            corners.push_back(c);
        }
        quads.insert(quads.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
    if (quads.empty()) {
        return std::nullopt;
    }

    // The picture and its small levels, colours averaged in linear light.
    model::Texture rgba{model::PixelFormat::Rgba8, kWidth, kHeight, {}, kLevels};
    auto& bytes = rgba.data.edit();
    std::vector<Pixel> level = std::move(sheet);
    std::uint32_t width = kWidth, height = kHeight;
    for (std::uint32_t l = 0; l < kLevels; ++l) {
        spread_colors(level, width, height);
        for (const Pixel& p : level) {
            bytes.insert(bytes.end(), {byte(encoded(p.color.x)), byte(encoded(p.color.y)),
                                       byte(encoded(p.color.z)), byte(p.alpha)});
        }
        std::vector<Pixel> next(std::size_t{width / 2} * (height / 2));
        for (std::uint32_t y = 0; y < height / 2; ++y) {
            for (std::uint32_t x = 0; x < width / 2; ++x) {
                Pixel& to = next[std::size_t{y} * (width / 2) + x];
                for (const std::size_t from : {std::size_t{2 * y} * width + 2 * x, std::size_t{2 * y} * width + 2 * x + 1,
                                               std::size_t{2 * y + 1} * width + 2 * x,
                                               std::size_t{2 * y + 1} * width + 2 * x + 1}) {
                    to.color = to.color + level[from].color * 0.25f;
                    to.alpha += level[from].alpha * 0.25f;
                }
            }
        }
        level = std::move(next);
        width /= 2;
        height /= 2;
    }

    auto added = std::make_shared<MeshLods>(levels);
    added->cards = {static_cast<std::uint32_t>(mesh.indices.size() + added->extra.indices.size()),
                    static_cast<std::uint32_t>(quads.size()), static_cast<std::uint32_t>(mesh.materials.size())};
    added->extra.vertices.insert(added->extra.vertices.end(), corners.begin(), corners.end());
    added->extra.indices.insert(added->extra.indices.end(), quads.begin(), quads.end());
    mesh.lods = std::move(added);
    auto blocks = codec::image::encode_bc_levels(rgba, model::PixelFormat::Bc3, false);
    return blocks ? std::move(*blocks) : std::move(rgba);
}

} // namespace oe::render
