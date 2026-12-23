#include "oe/editor/landscape.hpp"
#include "oe/editor/entity_edit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::editor {
namespace {
float length(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
Vec3 mix(Vec3 a, Vec3 b, float t) {
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
}
float random_height(unsigned index, unsigned seed) {
    unsigned v = index + seed * 2654435761u;
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    v ^= v >> 16;
    return static_cast<float>(v & 65535) / 32767.5f - 1;
}
float width(const model::MapEntity& road, std::size_t i) {
    if (road.widths.empty()) return 100.f;
    // The final sample is unused and often zero on imported streets.
    i = std::min(i, road.widths.size() - 1);
    if (i && i + 1 == road.points.size() && road.widths[i] == 0) --i;
    return road.widths[i];
}
} // namespace

void Stroke::sweep(const model::Heightfield& f, Vec3 a, Vec3 b, const Brush& brush) {
    const float r = brush.radius;
    if (!(r > 0 && f.spacing > 0) || f.width < 2 || f.height < 2 ||
        f.width > 4097 || f.height > 4097 || f.heights.size() != f.width * f.height ||
        !std::isfinite(length(a, b)) || !std::isfinite(r)) return;

    const auto range = [&](float p, float q, float origin, unsigned count) {
        const auto cell = [&](float x) {
            return static_cast<int>(std::clamp((x - origin) / f.spacing, 0.f, static_cast<float>(count - 1)));
        };
        return std::pair{cell(std::min(p, q) - r), cell(std::max(p, q) + r)};
    };
    const auto [left, right] = range(a.x, b.x, f.origin.x, f.width);
    const auto [bottom, top] = range(a.y, b.y, f.origin.y, f.height);
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float squared = dx * dx + dy * dy;
    const auto at = [&](int x, int y) {
        return f.heights[static_cast<unsigned>(std::clamp(y, 0, static_cast<int>(f.height) - 1)) * f.width +
                         static_cast<unsigned>(std::clamp(x, 0, static_cast<int>(f.width) - 1))];
    };
    for (int y = bottom; y <= top; ++y) {
        for (int x = left; x <= right; ++x) {
            const float px = f.origin.x + static_cast<float>(x) * f.spacing - a.x;
            const float py = f.origin.y + static_cast<float>(y) * f.spacing - a.y;
            const float t = squared > 0 ? std::clamp((px * dx + py * dy) / squared, 0.f, 1.f) : 0;
            const float d = std::hypot(px - t * dx, py - t * dy) / r;
            const float z = at(x, y);
            if (d > 1 || z < brush.minimum || z > brush.maximum) continue;
            if (brush.max_slope < 90) {
                const float rise = std::hypot(at(x + 1, y) - at(x - 1, y), at(x, y + 1) - at(x, y - 1));
                if (std::atan2(rise, 2 * f.spacing) * 180 / std::numbers::pi_v<float> > brush.max_slope) continue;
            }
            const auto i = static_cast<unsigned>(y) * f.width + static_cast<unsigned>(x);
            const float u = brush.hardness >= 1 ? 1 : std::clamp((1 - d) / (1 - brush.hardness), 0.f, 1.f);
            const float weight = u * u * (3 - 2 * u) * brush.opacity;
            const auto old = samples_.find(i);
            if (!(weight > 0)) continue;
            // Flat tops overlap at bends. Resolve equal weights using the nearest centreline.
            if (old != samples_.end() && (old->second.weight > weight ||
                (old->second.weight == weight && old->second.distance <= d * r))) continue;
            float target = z;
            switch (brush.mode) {
            case Sculpt::Raise: target += brush.amount; break;
            case Sculpt::Lower: target -= brush.amount; break;
            case Sculpt::Level: target = brush.level; break;
            case Sculpt::Noise: target += brush.amount * random_height(i, brush.seed); break;
            case Sculpt::Terrace:
                if (brush.amount > 0) target = std::round(z / brush.amount) * brush.amount;
                break;
            case Sculpt::Grade: target = std::lerp(a.z, b.z, t); break;
            case Sculpt::Smooth:
                target = 0;
                for (int j = -1; j <= 1; ++j)
                    for (int k = -1; k <= 1; ++k)
                        target += at(x + j, y + k) * (j ? 1.f : 2.f) * (k ? 1.f : 2.f) / 16;
                break;
            }
            if (!std::isfinite(target)) continue;
            const float h = std::clamp(std::round(std::lerp(z, target, weight) * 16) / 16, -2032.f, 2063.9375f);
            const Elevation change{i, z, h == 0 ? 0.f : h};
            samples_[i] = {weight, d * r, change};
            preview_.push_back(change);
        }
    }
}

std::vector<Elevation> Stroke::changes() const {
    std::vector<Elevation> result;
    for (const auto& entry : samples_) {
        const auto c = entry.second.edit;
        if (c.before != c.after) result.push_back(c);
    }
    return result;
}

std::vector<Elevation> heightmap_changes(const model::Heightfield& f, const codec::image::GrayImage& image,
                                         float low, float high, bool north_first) {
    std::vector<Elevation> changes;
    if (f.width < 2 || f.height < 2 || f.width > 4097 || f.height > 4097 ||
        f.heights.size() != f.width * f.height || !image.width || !image.height ||
        image.samples.size() != std::size_t{image.width} * image.height ||
        !std::isfinite(low) || !std::isfinite(high)) return changes;
    const auto at = [&](unsigned x, unsigned y) {
        return static_cast<float>(image.samples[std::size_t{y} * image.width + x]);
    };
    for (unsigned y = 0; y < f.height; ++y) {
        const float row = static_cast<float>(north_first ? f.height - 1 - y : y) /
                          static_cast<float>(f.height - 1) * static_cast<float>(image.height - 1);
        const auto j = static_cast<unsigned>(row), k = std::min(j + 1, image.height - 1);
        for (unsigned x = 0; x < f.width; ++x) {
            const float col = static_cast<float>(x) / static_cast<float>(f.width - 1) *
                              static_cast<float>(image.width - 1);
            const auto a = static_cast<unsigned>(col), b = std::min(a + 1, image.width - 1);
            const float t = col - static_cast<float>(a);
            const float grey = std::lerp(std::lerp(at(a, j), at(b, j), t), std::lerp(at(a, k), at(b, k), t),
                                         row - static_cast<float>(j));
            const float z = std::lerp(low, high, grey / (image.bits == 16 ? 65535.f : 255.f));
            const float h = std::clamp(std::round(z * 16) / 16, -2032.f, 2063.9375f);
            const auto i = y * f.width + x;
            if (h != f.heights[i]) changes.push_back({i, f.heights[i], h == 0 ? 0.f : h});
        }
    }
    return changes;
}

void grade_road(MapEdit& edit, const model::MapEntity& road, float shoulder, float feather) {
    Stroke stroke;
    Brush brush;
    brush.mode = Sculpt::Grade;
    for (std::size_t i = 1; i < road.points.size(); ++i) {
        const float flat = 2 * width(road, i - 1) + shoulder;
        brush.radius = flat + feather;
        if (brush.radius <= 0) continue;
        brush.hardness = flat / brush.radius;
        stroke.sweep(edit.document().map().terrain, road.points[i - 1], road.points[i], brush);
        stroke.take_preview();
    }
    apply_heights(edit, stroke.changes(), "Grade roadbed");
}

bool shape_road(model::MapEntity& road, RoadShape action, float spacing, const model::Heightfield& field) {
    auto& p = road.points;
    if (p.size() < 2 || p.size() > 8192 || !(spacing > 0)) return false;
    if (action == RoadShape::Straighten && length(p.front(), p.back()) < 1) return false;
    if (action == RoadShape::Drape) {
        snap_to_terrain(p, field);
        return true;
    }
    std::vector<Vec3> result{p.front()};
    std::vector<float> widths{width(road, 0)};
    float total = 0, travelled = 0;
    for (std::size_t i = 1; i < p.size(); ++i) total += length(p[i - 1], p[i]);
    if (!(total > 0) || !std::isfinite(total)) return false;
    for (std::size_t i = 1; i < p.size(); ++i) {
        const float segment = length(p[i - 1], p[i]);
        travelled += segment;
        const auto append = [&](std::size_t j, float t) {
            result.push_back(mix(p[j - 1], p[j], t));
            widths.push_back(std::lerp(width(road, j - 1), width(road, j), t));
        };
        if (action == RoadShape::Round && i + 1 < p.size()) {
            const float next = length(p[i], p[i + 1]);
            if (segment > 0 && next > 0) {
                append(i, 1 - std::min(0.25f, spacing / segment));
                append(i + 1, std::min(0.25f, spacing / next));
            }
        } else {
            if (action == RoadShape::Subdivide) {
                const float count = std::ceil(segment / spacing);
                if (count > 8192) return false;
                for (int j = 1; j < static_cast<int>(count); ++j) append(i, static_cast<float>(j) / count);
            }
            append(i, 1);
            const Vec3 line = mix(p.front(), p.back(), travelled / total);
            if (action == RoadShape::Grade) result.back().z = line.z;
            if (action == RoadShape::Straighten) {
                result.back().x = line.x;
                result.back().y = line.y;
            }
        }
        if (result.size() > 8192) return false;
    }
    p = std::move(result);
    road.widths = std::move(widths);
    return true;
}

std::vector<Vec3> parallel_line(const model::MapEntity& road, float offset, bool relative) {
    const auto& p = road.points;
    std::vector<Vec3> line;
    const auto normal = [&](std::size_t j) {
        const float n = std::max(0.001f, length(p[j], p[j + 1]));
        return Vec2{(p[j].y - p[j + 1].y) / n, (p[j + 1].x - p[j].x) / n};
    };
    if (p.size() < 2) return line;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec2 a = normal(i == 0 ? 0 : i - 1), b = normal(std::min(i, p.size() - 2));
        const float scale = offset * (relative ? 2 * width(road, i) : 1) /
                            std::max(0.5f, 1 + a.x * b.x + a.y * b.y);
        line.push_back({p[i].x + (a.x + b.x) * scale, p[i].y + (a.y + b.y) * scale, p[i].z});
    }
    return line;
}

std::vector<Vec3> road_outline(const model::MapEntity& road) {
    auto polygon = parallel_line(road, -1, true);
    auto left = parallel_line(road, 1, true);
    polygon.insert(polygon.end(), left.rbegin(), left.rend());
    return polygon;
}

Vec3 RoadSection::point(float along, float left) const {
    return {centre.x + along * forward.x - left * forward.y,
            centre.y + along * forward.y + left * forward.x, centre.z};
}

std::vector<Vec3> RoadSection::rectangle(float size, float from_left, float to_left) const {
    const float h = size * 0.5f;
    if (from_left > to_left) std::swap(from_left, to_left);
    return {point(-h, from_left), point(h, from_left), point(h, to_left), point(-h, to_left)};
}

std::optional<RoadSection> road_section(const model::MapEntity& road, float distance) {
    if (distance < 0) return {};
    for (std::size_t i = 1; i < road.points.size(); ++i) {
        const auto a = road.points[i - 1], b = road.points[i];
        const float run = length(a, b);
        if (run < 0.001f) continue;
        if (distance <= run) {
            return RoadSection{mix(a, b, distance / run), {(b.x - a.x) / run, (b.y - a.y) / run},
                               2 * width(road, i - 1)};
        }
        distance -= run;
    }
    return {};
}

bool connect_ends(model::MapEntity& road, const MapDocument& document, ElementId self,
                  float distance, float tolerance) {
    if (road.points.size() < 2) return false;
    bool changed = false;
    for (const auto i : {std::size_t{0}, road.points.size() - 1}) {
        Vec3 best = road.points[i];
        float limit = distance;
        for (const auto& e : document.elements()) {
            if (e.removed || e.id == self || e.layer != MapLayer::Streets || e.hidden) continue;
            const auto* other = document.map_entity(e.id);
            if (!other) continue;
            auto hit = nearest_edge(other->points, false, road.points[i]);
            if (hit && hit->distance <= limit && std::abs(hit->point.z - road.points[i].z) <= tolerance) {
                best = hit->point;
                limit = hit->distance;
            }
        }
        if (best != road.points[i] && length(best, road.points[i ? i - 1 : 1]) > 1) {
            road.points[i] = best;
            changed = true;
        }
    }
    return changed;
}
} // namespace oe::editor
