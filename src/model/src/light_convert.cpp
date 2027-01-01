#include "oe/model/light_convert.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace oe::model {
namespace {

constexpr float kMaxBpm = 60000;

// The steps of one flash period: bit k is on when the legacy flash is lit in the middle of step k.
std::uint64_t flash_steps(const Flash& f, std::uint32_t steps) {
    std::uint64_t mask = 0;
    double best = -2;
    std::uint32_t peak = 0;
    for (std::uint32_t k = 0; k < steps; ++k) {
        const double s = std::sin(2 * std::numbers::pi * ((k + 0.5) / steps + f.phase));
        if (s > f.threshold) {
            mask |= std::uint64_t{1} << k;
        }
        if (s > best) {
            best = s;
            peak = k;
        }
    }
    // A pulse shorter than a step must not vanish.
    return mask != 0 ? mask : std::uint64_t{1} << peak;
}

struct PatternKey {
    LightGroup group;
    float rate;
};

} // namespace

LightSetup convert_legacy_lights(std::span<const Light> lights) {
    LightSetup setup;
    LightGroupDef stage{"stage3", 3, {}, {}};
    LightGroupDef special{"special", 0, {}, {}};
    std::vector<PatternKey> keys;
    std::vector<std::uint32_t> seen;
    for (const Light& l : lights) {
        const bool blue = l.group == LightGroup::Blue;
        if (!blue && l.group != LightGroup::Special) {
            continue;
        }
        if ((!l.corona && l.polygons.empty() && !l.glow) || setup.lights.size() >= kMaxSetupLights ||
            std::find(seen.begin(), seen.end(), l.id) != seen.end()) {
            continue; // lights of one id share a switch: one entry drives them
        }
        seen.push_back(l.id);
        SetupLight s;
        s.id = (blue ? "blue_" : "special_") + std::to_string(l.id);
        s.legacy = {l.id};
        LightGroupDef& group = blue ? stage : special;
        const float rate = l.flash.rate_hz;
        if (!(rate > 0)) {
            group.lights.push_back(s.id);
            setup.lights.push_back(std::move(s));
            continue;
        }
        if (!l.flash.full) { // the sine itself: a soft flash, as a filament gives
            s.source = LightSource::Halogen;
            s.rise = s.fall = std::min(0.15f / rate, 2.0f);
        }
        std::size_t p = 0;
        while (p < keys.size() && !(keys[p].group == l.group && keys[p].rate == rate)) {
            ++p;
        }
        if (p == keys.size()) {
            if (setup.patterns.size() >= kMaxSetupPatterns) {
                group.lights.push_back(s.id); // no room: it keeps its legacy flash
                setup.lights.push_back(std::move(s));
                continue;
            }
            std::uint32_t steps = 32;
            while (steps > 2 && rate * static_cast<float>(steps) * 60 > kMaxBpm) {
                steps /= 2;
            }
            StepPattern pattern;
            pattern.id = std::string(blue ? "blue_" : "special_") + std::to_string(p + 1);
            pattern.steps = steps;
            pattern.bpm = std::min(rate * static_cast<float>(steps) * 60, kMaxBpm);
            group.patterns.push_back(pattern.id);
            keys.push_back({l.group, rate});
            setup.patterns.push_back(std::move(pattern));
        }
        StepPattern& pattern = setup.patterns[p];
        const std::uint64_t mask = flash_steps(l.flash, pattern.steps);
        auto row = std::find_if(pattern.rows.begin(), pattern.rows.end(),
                                [&](const PatternRow& r) { return r.on == mask; });
        if (row == pattern.rows.end()) {
            if (pattern.rows.size() >= kMaxPatternRows) {
                group.lights.push_back(s.id);
                setup.lights.push_back(std::move(s));
                continue;
            }
            row = pattern.rows.insert(pattern.rows.end(), {{}, WigWag::None, mask});
        }
        row->lights.push_back(s.id);
        setup.lights.push_back(std::move(s));
    }
    for (LightGroupDef* g : {&stage, &special}) {
        if (!g->lights.empty() || !g->patterns.empty()) {
            setup.groups.push_back(std::move(*g));
        }
    }
    if (!setup.groups.empty() && setup.groups.front().name == "stage3") {
        setup.blue_switch = {"stage3"};
    }
    return setup;
}

namespace {

Vec3 xform_point(const Mat4& m, Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

Vec3 xform_dir(const Mat4& m, Vec3 d) {
    Vec3 r{m.m[0][0] * d.x + m.m[0][1] * d.y + m.m[0][2] * d.z,
           m.m[1][0] * d.x + m.m[1][1] * d.y + m.m[1][2] * d.z,
           m.m[2][0] * d.x + m.m[2][1] * d.y + m.m[2][2] * d.z};
    const float len = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
    if (len > 1e-6f) {
        r = {r.x / len, r.y / len, r.z / len};
    }
    return r;
}

std::string scoped_id(const std::string& scope, const std::string& id) {
    return scope.empty() ? id : scope + "/" + id;
}

} // namespace

void add_mounted_groups(std::vector<MountedLightGroup>& paths, const std::string& prefix,
                        std::vector<std::string> names, const MountedLightGroup& range) {
    // The server reads a sorted catalogue, while the client reads the file's order.
    std::ranges::sort(names);
    for (const auto& name : names) {
        if (paths.size() >= kMaxSetupGroups)
            break;
        if (prefix.size() + name.size() > kMaxLightName)
            continue;
        const auto base = prefix + name;
        auto path = base;
        for (int n = 2; std::ranges::find(paths, path, &MountedLightGroup::path) != paths.end(); ++n)
            path = base + "#" + std::to_string(n);
        if (path.size() <= kMaxLightName) {
            auto& entry = paths.emplace_back(range);
            entry.path = std::move(path);
            entry.group = name;
        }
    }
}

void merge_child_light_setup(LightSetup& dst, const LightSetup& src, const Mat4& transform,
                             const std::string& scope, const std::string& attachment,
                             bool default_enabled, const std::string& group_prefix) {
    MountedLightGroup range;
    range.first_light = dst.lights.size();
    range.first_beacon = dst.beacons.size();
    for (const GlowSurface& g : src.surfaces) {
        if (g.mesh.empty() || !g.model.empty() || dst.surfaces.size() >= kMaxGlowSurfaces)
            continue;
        auto& copy = dst.surfaces.emplace_back(g);
        copy.light = scoped_id(scope, g.light);
        // The assembler qualifies the mesh name along with the actual parts (including duplicates).
    }
    if (src.sync) {
        dst.sync = true;
    }
    for (const auto& g : src.blue_switch) {
        if (std::find(dst.blue_switch.begin(), dst.blue_switch.end(), g) == dst.blue_switch.end()) {
            dst.blue_switch.push_back(g);
        }
    }
    for (const SetupLight& l : src.lights) {
        if (dst.lights.size() >= kMaxSetupLights) {
            break;
        }
        SetupLight copy = l;
        copy.id = scoped_id(scope, l.id);
        copy.legacy.clear(); // legacy ids belong to the child's own lamps, not the parent's
        if (copy.position) {
            copy.position = xform_point(transform, *copy.position);
        }
        if (copy.direction) {
            copy.direction = xform_dir(transform, *copy.direction);
        }
        for (LitPolygon& poly : copy.polygons) {
            for (Vec3& pt : poly.points) {
                pt = xform_point(transform, pt);
            }
        }
        if (copy.glow) {
            for (Vec3& pt : copy.glow->corners) {
                pt = xform_point(transform, pt);
            }
        }
        copy.attachment = attachment;
        copy.default_enabled = default_enabled;
        dst.lights.push_back(std::move(copy));
    }
    for (const Beacon& b : src.beacons) {
        if (dst.beacons.size() >= kMaxSetupBeacons) {
            break;
        }
        Beacon copy = b;
        copy.id = scoped_id(scope, b.id);
        copy.position = xform_point(transform, b.position);
        copy.replaces.clear();
        copy.attachment = attachment;
        copy.default_enabled = default_enabled;
        dst.beacons.push_back(std::move(copy));
    }
    if (!group_prefix.empty() && !src.groups.empty()) {
        range.end_light = dst.lights.size();
        range.end_beacon = dst.beacons.size();
        std::vector<std::string> names;
        for (const auto& group : src.groups)
            names.push_back(group.name);
        add_mounted_groups(dst.mounted_groups, group_prefix, std::move(names), range);
    }
    for (const StepPattern& p : src.patterns) {
        if (dst.patterns.size() >= kMaxSetupPatterns) {
            break;
        }
        StepPattern copy = p;
        copy.id = scoped_id(scope, p.id);
        for (PatternRow& r : copy.rows) {
            for (std::string& lid : r.lights) {
                lid = scoped_id(scope, lid);
            }
        }
        dst.patterns.push_back(std::move(copy));
    }
    for (const LightGroupDef& g : src.groups) {
        auto it = std::find_if(dst.groups.begin(), dst.groups.end(),
                               [&](const LightGroupDef& existing) { return existing.name == g.name; });
        if (it == dst.groups.end()) {
            if (dst.groups.size() >= kMaxSetupGroups) {
                continue;
            }
            LightGroupDef added;
            added.name = g.name;
            added.priority = g.priority;
            for (const std::string& lid : g.lights) {
                added.lights.push_back(scoped_id(scope, lid));
            }
            for (const std::string& pid : g.patterns) {
                added.patterns.push_back(scoped_id(scope, pid));
            }
            dst.groups.push_back(std::move(added));
        } else {
            for (const std::string& lid : g.lights) {
                it->lights.push_back(scoped_id(scope, lid));
            }
            for (const std::string& pid : g.patterns) {
                it->patterns.push_back(scoped_id(scope, pid));
            }
        }
    }
}

} // namespace oe::model
