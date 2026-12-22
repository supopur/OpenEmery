#include "oe/codec/legacy/particle.hpp"

#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
#include <cmath>

namespace oe::codec::legacy {

Result<model::ParticleEffect> read_particle_effect(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) return doc.error();
    const auto* root = doc->root.child("effect");
    if (!root) return make_error("missing particle effect");
    model::ParticleEffect result;
    for (const auto& layer : root->children) {
        if (layer.name != "layer") continue;
        if (result.size() >= 64) return make_error("too many particle layers");
        const auto num = [&](const char* node, std::string_view key, float fallback = 0.0f) {
            const auto* n = layer.child(node);
            const float v = n ? n->get_float(key).value_or(fallback) : fallback;
            return std::isfinite(v) ? std::clamp(v, -100000.0f, 100000.0f) : fallback;
        };
        const auto xyz = [&](const char* node) {
            return Vec3{num(node, "x"), num(node, "y"), num(node, "z")};
        };
        const auto curve = [&](const char* key, float start, float end, float divisor = 1.0f) {
            model::ParticleCurve out;
            const auto count = static_cast<unsigned>(std::max(0.0f, num(key, "numValues")));
            if (count < 2 || count > out.values.size()) {
                out.values[0] = start / divisor;
                out.values[1] = end / divisor;
            } else {
                out.count = count;
                const float scale = num(key, "scale", divisor) / divisor;
                for (unsigned i = 0; i < count; ++i) {
                    out.values[i] = std::clamp(scale * num(key, "v" + std::to_string(i)), -1e5f, 1e5f);
                }
            }
            return out;
        };
        const auto* texture = layer.child("TexName");
        if (!texture || num("Enabled", "Enabled", 1) == 0) continue;
        model::ParticleLayer p;
        p.texture = texture->get_string("TexName").value_or("");
        p.limit = static_cast<std::uint32_t>(std::clamp(num("maxparticles", "count"), 0.0f, 4096.0f));
        p.rate = std::min(num("birthrate", "value"), 10000.0f);
        p.lifetime = std::min(num("lifetime", "time"), 120.0f);
        if (p.texture.empty() || !p.limit || p.rate <= 0 || p.lifetime <= 0) continue;
        p.lifetime_variation = std::clamp(num("lifetime", "variation"), 0.0f, p.lifetime);
        p.delay = std::max(0.0f, num("delay", "time"));
        p.restart = num("restart", "delay", -1);
        p.continuous = num("Type", "Type", 1) != 0;
        p.prewarm = layer.child("fullinit") != nullptr;
        p.detail = static_cast<int>(num("detail", "value", 1));
        p.shape = static_cast<int>(num("Shape", "Shape"));
        p.alignment = static_cast<int>(num("alignment", "type"));
        p.collision = static_cast<int>(num("Collision", "Collision"));
        p.haze = num("haze", "enabled") != 0;
        p.additive = num("blending", "mode") == 0;
        p.flip_u = num("flipTex", "u") != 0;
        p.flip_v = num("flipTex", "v") != 0;
        p.center = xyz("center");
        p.radius = xyz("radius");
        p.direction = xyz("direction");
        p.world = num("direction", "worldspace") != 0;
        p.spread = {num("direction", "vx"), num("direction", "vy"), num("direction", "vz")};
        p.gravity = xyz("gravity");
        p.size = curve("newsize", num("size", "start"), num("size", "end"));
        p.speed = curve("newspeed", num("speed", "start"), num("speed", "end"));
        p.size_variation = num("size", "startvariation");
        p.end_variation = num("size", "endvariation");
        p.speed_variation = num("speed", "variation");
        p.spin = num("rotation", "startspeed");
        p.spin_end = num("rotation", "endspeed");
        p.spin_variation = num("rotation", "startvar");
        p.spin_end_variation = num("rotation", "endvar");
        p.random_angle = num("rotation", "randomStart") != 0;
        constexpr const char* names[] = {"colorRed", "colorGreen", "colorBlue", "colorAlpha"};
        constexpr const char* channels[] = {"r", "g", "b", "a"};
        for (unsigned i = 0; i < 4; ++i) {
            p.color[i] = curve(names[i], num("startcolor", channels[i], 255),
                               num("endcolor", channels[i], 255), 255);
        }
        result.push_back(std::move(p));
    }
    return result;
}

} // namespace oe::codec::legacy
