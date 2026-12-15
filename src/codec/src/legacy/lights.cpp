#include "oe/codec/legacy/lights.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace oe::codec::legacy {
namespace {

// Bad mod data must not cost unbounded memory or draw absurd geometry.
constexpr std::size_t kMaxLights = 4096;   // per prototype
constexpr std::size_t kMaxPolygons = 4096; // per light
constexpr std::size_t kMaxPoints = 64;     // per polygon
constexpr float kMaxCoordinate = 1e6f;
constexpr float kMaxCoronaSize = 4096;
constexpr float kMaxFlashRate = 1000;
// Below this flashfreq (often 1e-7 or 1e-8) a light is steady.
constexpr float kSteady = 0.001f;

float finite(float v, float limit) {
    return std::isfinite(v) ? std::clamp(v, -limit, limit) : 0.0f;
}

float number(const model::PropertyNode& n, std::string_view key, float limit) {
    return finite(n.get_float(key).value_or(0.0f), limit);
}

int integer(const model::PropertyNode& n, std::string_view key, int fallback = 0) {
    return n.get_int(key).value_or(fallback);
}

// ARGB: binary files store a signed int, the XML form 8 hex digits.
model::Color8 color(const model::PropertyNode& n, std::string_view key) {
    std::uint32_t argb = 0xffffffffu;
    if (const model::Property* p = n.find(key)) {
        if (const auto* i = std::get_if<std::int32_t>(&p->value)) {
            argb = static_cast<std::uint32_t>(*i);
        } else if (const auto* s = std::get_if<std::string>(&p->value)) {
            std::uint32_t v = 0;
            const auto r = std::from_chars(s->data(), s->data() + s->size(), v, 16);
            if (s->size() == 8 && r.ec == std::errc{} && r.ptr == s->data() + s->size()) {
                argb = v;
            } else if (const auto d = n.get_int(key)) {
                argb = static_cast<std::uint32_t>(*d);
            }
        }
    }
    return {static_cast<std::uint8_t>(argb >> 16), static_cast<std::uint8_t>(argb >> 8),
            static_cast<std::uint8_t>(argb), static_cast<std::uint8_t>(argb >> 24)};
}

// "x, y, z".
Vec3 offset(const model::PropertyNode& n) {
    const std::string text = n.get_string("offset").value_or("");
    float v[3] = {};
    const char* p = text.data();
    const char* end = p + text.size();
    for (float& out : v) {
        while (p < end && (*p == ' ' || *p == ',' || *p == '+')) {
            ++p;
        }
        // strtod would depend on the locale.
        const auto r = std::from_chars(p, end, out);
        if (r.ec != std::errc{}) {
            break;
        }
        out = finite(out, kMaxCoordinate);
        p = r.ptr;
    }
    return {v[0], v[1], v[2]};
}

Vec3 point(const model::PropertyNode& n) {
    return {number(n, "x", kMaxCoordinate), number(n, "y", kMaxCoordinate), number(n, "z", kMaxCoordinate)};
}

model::Flash flash(const model::PropertyNode& n) {
    model::Flash f;
    const float freq = number(n, "flashfreq", kMaxFlashRate);
    // One cycle is 2 units of flashoffs and flashfreq / 2 per second (working model).
    f.rate_hz = freq >= kSteady ? freq * 0.5f : 0.0f;
    const float phase = number(n, "flashoffs", 1e6f) * 0.5f;
    f.phase = phase - std::floor(phase);
    f.threshold = std::clamp(number(n, "ilimit", 1.0f), 0.0f, 1.0f);
    f.full = integer(n, "capintensity") != 0;
    return f;
}

void polygons(const model::PropertyNode& light, model::Light& out) {
    const model::PropertyNode* data = light.child("polydata");
    // polygon=0 switches the polygons off (likely); a missing flag keeps them.
    if (!data || integer(*data, "polygon", 1) == 0) {
        return;
    }
    const model::PolygonBlend blend = integer(light, "darklight") != 0    ? model::PolygonBlend::Darken
                                      : integer(light, "brightlight") != 0 ? model::PolygonBlend::Glow
                                                                           : model::PolygonBlend::Brighten;
    for (const model::PropertyNode& n : data->children) {
        if (n.name != "litpolygon" || out.polygons.size() >= kMaxPolygons) {
            continue;
        }
        model::LitPolygon poly;
        poly.color = color(n, "litpolycolor");
        poly.blend = blend;
        if (integer(n, "textured") != 0) {
            poly.texture = n.get_string("texture").value_or("");
        }
        for (const model::PropertyNode& p : n.children) {
            if (p.name == "point" && poly.points.size() < kMaxPoints) {
                poly.points.push_back(point(p));
            }
        }
        if (poly.points.size() >= 3) {
            out.polygons.push_back(std::move(poly));
        }
    }
}

std::optional<model::GroundGlow> glow(const model::PropertyNode& light) {
    const model::PropertyNode* points = light.child("points");
    if (integer(light, "radiate") == 0 || !points) {
        return std::nullopt;
    }
    model::GroundGlow g;
    std::size_t i = 0;
    for (const model::PropertyNode& p : points->children) {
        if (p.name == "point" && i < g.corners.size()) {
            g.corners[i++] = point(p);
        }
    }
    g.texture = light.get_string("lightmap").value_or("");
    if (i != g.corners.size() || g.texture.empty()) {
        return std::nullopt;
    }
    g.color = color(light, "color");
    return g;
}

model::Light read_light(const model::PropertyNode& n) {
    model::Light l;
    l.id = static_cast<std::uint32_t>(integer(n, "id"));
    const int type = integer(n, "lighttype");
    l.group = type >= 0 && type < static_cast<int>(model::kLightGroupCount) ? static_cast<model::LightGroup>(type)
                                                                            : model::LightGroup::Standard;
    const int vis = integer(n, "lightvis");
    l.schedule = vis == 1   ? model::LightSchedule::Night
                 : vis == 2 ? model::LightSchedule::RandomNight
                            : model::LightSchedule::Always;
    l.states = static_cast<std::uint8_t>(std::clamp(integer(n, "burnstatus", 7), 0, 255));
    l.position = offset(n);
    l.flash = flash(n);
    if (integer(n, "corona") != 0) {
        std::string texture = n.get_string("coronatex").value_or("");
        const float size = std::max(number(n, "coronasize", kMaxCoronaSize), 0.0f);
        if (!texture.empty() && size > 0) {
            l.corona = model::Corona{std::move(texture), size};
        }
    }
    polygons(n, l);
    l.glow = glow(n);
    return l;
}

} // namespace

std::vector<model::Light> read_lights(const model::PropertyNode& prototype) {
    std::vector<model::Light> out;
    const model::PropertyNode* list = prototype.child("lights");
    if (!list) {
        return out;
    }
    for (const model::PropertyNode& n : list->children) {
        if (n.name == "light" && out.size() < kMaxLights) {
            out.push_back(read_light(n));
        }
    }
    return out;
}

} // namespace oe::codec::legacy
