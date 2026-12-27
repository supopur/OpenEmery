#include "oe/assets/openings.hpp"

#include "oe/render/math.hpp"
#include "oe/render/texture_decode.hpp"

#include <algorithm>
#include <cmath>

namespace oe::assets {

using render::cross;
using render::dot;
using render::length;
using render::normalize;
using render::operator+;
using render::operator-;
using render::operator*;

namespace {

constexpr std::uint32_t kMaxSide = 256; // textures are looked at no finer than this

// sRGB colour and alpha of the texel, 0..1, box-averaged down to at most kMaxSide.
struct Small {
    std::uint32_t w = 0, h = 0;
    std::vector<float> rgba; // w * h * 4
    float lum(std::uint32_t x, std::uint32_t y) const {
        const float* p = &rgba[(std::size_t{y} * w + x) * 4];
        return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    }
    float alpha(std::uint32_t x, std::uint32_t y) const {
        return rgba[(std::size_t{y} * w + x) * 4 + 3];
    }
};

Small shrink(const model::Image& img) {
    Small s;
    if (!img.valid() || img.width == 0 || img.height == 0) {
        return s;
    }
    const std::uint32_t f = std::max<std::uint32_t>(1, std::max(img.width, img.height) / kMaxSide);
    s.w = std::max<std::uint32_t>(1, img.width / f);
    s.h = std::max<std::uint32_t>(1, img.height / f);
    s.rgba.assign(std::size_t{s.w} * s.h * 4, 0.0f);
    const float norm = 1.0f / (255.0f * static_cast<float>(f * f));
    for (std::uint32_t y = 0; y < s.h; ++y) {
        for (std::uint32_t x = 0; x < s.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            for (std::uint32_t j = 0; j < f; ++j) {
                const std::uint8_t* row = &img.rgba[(std::size_t{y * f + j} * img.width + x * f) * 4];
                for (std::uint32_t i = 0; i < f; ++i) {
                    acc[0] += row[i * 4];
                    acc[1] += row[i * 4 + 1];
                    acc[2] += row[i * 4 + 2];
                    acc[3] += row[i * 4 + 3];
                }
            }
            float* o = &s.rgba[(std::size_t{y} * s.w + x) * 4];
            o[0] = acc[0] * norm;
            o[1] = acc[1] * norm;
            o[2] = acc[2] * norm;
            o[3] = acc[3] * norm;
        }
    }
    return s;
}

// Glass: opaque, dark and not warm (neutral grey, green or blue), or somewhat lighter but clearly cool.
bool is_glass(const float* p) {
    const float r = p[0], g = p[1], b = p[2], a = p[3];
    if (a < 0.8f) {
        return false; // transparent cutout (fence, foliage, see-through garage door), not painted glass
    }
    const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float sat = (mx - mn) / (mx + 1e-3f);
    const float cool = std::max(g, b) - r;
    return (lum < 0.30f && sat < 0.45f && cool > -0.04f) || (lum < 0.42f && cool > 0.025f && sat < 0.5f);
}

std::vector<TextureWindow> find_windows(const Small& s) {
    std::vector<TextureWindow> out;
    if (s.w < 8 || s.h < 8) {
        return out;
    }
    const std::uint32_t w = s.w, h = s.h;
    std::vector<std::uint8_t> glass(std::size_t{w} * h);
    for (std::size_t i = 0; i < glass.size(); ++i) {
        glass[i] = is_glass(&s.rgba[i * 4]) ? 1 : 0;
    }
    std::vector<std::uint32_t> label(glass.size(), 0);
    std::vector<std::uint32_t> stack;
    std::uint32_t next = 0;
    for (std::uint32_t y0 = 0; y0 < h; ++y0) {
        for (std::uint32_t x0 = 0; x0 < w; ++x0) {
            const std::size_t seed = std::size_t{y0} * w + x0;
            if (!glass[seed] || label[seed]) {
                continue;
            }
            // One connected region of glass: its box, area and mean brightness.
            ++next;
            label[seed] = next;
            stack.assign(1, static_cast<std::uint32_t>(seed));
            std::uint32_t bx0 = x0, bx1 = x0, by0 = y0, by1 = y0, area = 0;
            float inside = 0;
            while (!stack.empty()) {
                const std::uint32_t i = stack.back();
                stack.pop_back();
                const std::uint32_t x = i % w, y = i / w;
                ++area;
                inside += s.lum(x, y);
                bx0 = std::min(bx0, x);
                bx1 = std::max(bx1, x);
                by0 = std::min(by0, y);
                by1 = std::max(by1, y);
                const auto visit = [&](std::uint32_t nx, std::uint32_t ny) {
                    const std::size_t j = std::size_t{ny} * w + nx;
                    if (glass[j] && !label[j]) {
                        label[j] = next;
                        stack.push_back(static_cast<std::uint32_t>(j));
                    }
                };
                if (x + 1 < w) visit(x + 1, y);
                if (x > 0) visit(x - 1, y);
                if (y + 1 < h) visit(x, y + 1);
                if (y > 0) visit(x, y - 1);
            }
            const std::uint32_t bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
            const float fill = static_cast<float>(area) / static_cast<float>(bw * bh);
            // A window: not a speck, roughly a filled rectangle, not a whole wall or a thin line.
            if (area < 10 || bw < 3 || bh < 3 || fill < 0.5f || bw > 8 * bh || bh > 8 * bw ||
                static_cast<float>(bw) > 0.4f * static_cast<float>(w) ||
                static_cast<float>(bh) > 0.4f * static_cast<float>(h)) {
                continue;
            }
            // Set in a lighter wall: the ring around the box is clearly brighter than the glass.
            inside /= static_cast<float>(area);
            float ring = 0;
            std::uint32_t ring_n = 0;
            const auto sample = [&](std::int64_t x, std::int64_t y) {
                if (x >= 0 && y >= 0 && x < w && y < h) {
                    const auto ux = static_cast<std::uint32_t>(x), uy = static_cast<std::uint32_t>(y);
                    if (s.alpha(ux, uy) >= 0.8f) {
                        ring += s.lum(ux, uy);
                        ++ring_n;
                    }
                }
            };
            for (std::int64_t x = std::int64_t{bx0} - 2; x <= std::int64_t{bx1} + 2; ++x) {
                sample(x, std::int64_t{by0} - 2);
                sample(x, std::int64_t{by1} + 2);
            }
            for (std::int64_t y = std::int64_t{by0} - 2; y <= std::int64_t{by1} + 2; ++y) {
                sample(std::int64_t{bx0} - 2, y);
                sample(std::int64_t{bx1} + 2, y);
            }
            if (ring_n == 0 || ring / static_cast<float>(ring_n) < inside + 0.12f) {
                continue;
            }
            const float fw = static_cast<float>(w), fh = static_cast<float>(h);
            out.push_back({static_cast<float>(bx0) / fw, static_cast<float>(by0) / fh,
                           static_cast<float>(bx1 + 1) / fw, static_cast<float>(by1 + 1) / fh});
        }
    }
    return out;
}

} // namespace

const std::vector<TextureWindow>& OpeningFinder::windows(const CpuTexture& texture) {
    const auto it = cache_.find(&texture);
    if (it != cache_.end()) {
        return it->second;
    }
    model::Image image;
    if (texture.image) {
        image = *texture.image;
    } else if (const auto all = texture.texture()) {
        image = render::decode_texture(*all);
    }
    return cache_[&texture] = find_windows(shrink(image));
}

void OpeningFinder::add_part(const CpuModel& model, const Mat4& offset, std::vector<Opening>& out) {
    const auto& verts = model.render.vertices;
    const auto& idx = model.render.indices;
    for (const auto& sub : model.render.submeshes) {
        if (sub.material >= model.textures.size() || !model.textures[sub.material] ||
            !model.textures[sub.material]->ok()) {
            continue;
        }
        if (sub.material < model.render.materials.size() &&
            model.render.materials[sub.material].alpha == render::AlphaMode::Blend) {
            continue; // decals
        }
        const auto& found = windows(*model.textures[sub.material]);
        if (found.empty()) {
            continue;
        }
        const std::uint32_t end = std::min<std::uint32_t>(sub.first_index + sub.index_count,
                                                          static_cast<std::uint32_t>(idx.size()));
        for (std::uint32_t i = sub.first_index; i + 2 < end; i += 3) {
            if (idx[i] >= verts.size() || idx[i + 1] >= verts.size() || idx[i + 2] >= verts.size()) {
                continue;
            }
            const render::Vertex& a = verts[idx[i]];
            const render::Vertex& b = verts[idx[i + 1]];
            const render::Vertex& c = verts[idx[i + 2]];
            const Vec3 p0 = render::transform_point(offset, a.position);
            const Vec3 p1 = render::transform_point(offset, b.position);
            const Vec3 p2 = render::transform_point(offset, c.position);
            Vec3 n = cross(p1 - p0, p2 - p0);
            const float area2 = length(n);
            if (area2 < 1e-2f) {
                continue;
            }
            n = n * (1.0f / area2);
            if (std::abs(n.z) > 0.3f) {
                continue; // a roof or a floor
            }
            // Out of the model: as its vertex normals say.
            const Vec3 vn = render::transform_direction(offset, a.normal + b.normal + c.normal);
            if (dot(vn, n) < 0) {
                n = n * -1.0f;
            }
            const Vec3 out_n = normalize(Vec3{n.x, n.y, 0});
            // Texture space to the triangle's plane (affine, also beyond its edges).
            const float e1u = b.uv.x - a.uv.x, e1v = b.uv.y - a.uv.y;
            const float e2u = c.uv.x - a.uv.x, e2v = c.uv.y - a.uv.y;
            const float det = e1u * e2v - e1v * e2u;
            if (std::abs(det) < 1e-9f) {
                continue;
            }
            const auto bary = [&](float u, float v, float& s, float& t) {
                const float du = u - a.uv.x, dv = v - a.uv.y;
                s = (du * e2v - dv * e2u) / det;
                t = (e1u * dv - e1v * du) / det;
            };
            const auto at = [&](float u, float v) {
                float s = 0, t = 0;
                bary(u, v, s, t);
                return p0 + (p1 - p0) * s + (p2 - p0) * t;
            };
            const float umin = std::min({a.uv.x, b.uv.x, c.uv.x}), umax = std::max({a.uv.x, b.uv.x, c.uv.x});
            const float vmin = std::min({a.uv.y, b.uv.y, c.uv.y}), vmax = std::max({a.uv.y, b.uv.y, c.uv.y});
            if (umax - umin > 16 || vmax - vmin > 16) {
                continue; // tiled far too often to be a facade with windows
            }
            const Vec3 across{-out_n.y, out_n.x, 0};
            for (float ou = std::floor(umin); ou <= umax; ou += 1) {
                for (float ov = std::floor(vmin); ov <= vmax; ov += 1) {
                    for (const TextureWindow& wnd : found) {
                        const float cu = ou + 0.5f * (wnd.u0 + wnd.u1), cv = ov + 0.5f * (wnd.v0 + wnd.v1);
                        if (cu < umin || cu > umax || cv < vmin || cv > vmax) {
                            continue;
                        }
                        float s = 0, t = 0;
                        bary(cu, cv, s, t);
                        if (s < -1e-4f || t < -1e-4f || s + t > 1.0001f) {
                            continue; // its middle is on another triangle
                        }
                        // Its size on the facade: the corners through the same mapping.
                        float lo_a = 1e30f, hi_a = -1e30f, lo_z = 1e30f, hi_z = -1e30f;
                        for (int k = 0; k < 4; ++k) {
                            const Vec3 q = at(ou + ((k & 1) ? wnd.u1 : wnd.u0), ov + ((k & 2) ? wnd.v1 : wnd.v0));
                            lo_a = std::min(lo_a, dot(q, across));
                            hi_a = std::max(hi_a, dot(q, across));
                            lo_z = std::min(lo_z, q.z);
                            hi_z = std::max(hi_z, q.z);
                        }
                        const float width = hi_a - lo_a, height = hi_z - lo_z;
                        if (width < 15 || height < 20 || width > 900 || height > 600) {
                            continue;
                        }
                        Vec3 centre = p0 + (p1 - p0) * s + (p2 - p0) * t;
                        centre.z = 0.5f * (lo_z + hi_z);
                        out.push_back({centre, out_n, width, height});
                    }
                }
            }
        }
    }
}

void OpeningFinder::merge(std::vector<Opening>& openings) {
    std::vector<Opening> kept;
    kept.reserve(openings.size());
    for (const Opening& o : openings) {
        bool same = false;
        for (Opening& k : kept) {
            if (dot(k.normal, o.normal) > 0.9f && length(k.center - o.center) < 0.4f * std::min(k.width, o.width) + 10) {
                same = true;
                break;
            }
        }
        if (!same) {
            kept.push_back(o);
        }
    }
    openings.swap(kept);
}

ObjectOpenings find_object_openings(OpeningFinder& finder, std::span<const OpeningPart> parts, std::size_t limit) {
    ObjectOpenings out;
    std::size_t with_model = 0;
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const OpeningPart& part : parts) {
        if (!part.model || part.model->render.vertices.empty()) {
            continue;
        }
        ++with_model;
        for (const auto& v : part.model->render.vertices) {
            const Vec3 p = render::transform_point(part.offset, v.position);
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        finder.add_part(*part.model, part.offset, out.list);
    }
    if (with_model == 0) {
        out.list.clear();
        return out;
    }
    OpeningFinder::merge(out.list);
    // Nothing under the ground.
    out.list.erase(std::remove_if(out.list.begin(), out.list.end(),
                                  [&](const Opening& o) { return o.center.z < lo.z + 10; }),
                   out.list.end());
    if (out.list.size() > limit) {
        out.list.resize(limit);
    }
    out.lo = lo;
    out.hi = hi;
    out.ready = true;
    return out;
}

} // namespace oe::assets
