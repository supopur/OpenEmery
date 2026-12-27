#include "oe/render/emergency_shadows.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {

// Keep in step with vehicle_visibility() in shaders/lighting.glsl.
constexpr float kNear = 40, kFar = 2000;
constexpr float kLow = -2.1445069f, kHigh = 0.3639702f; // tan of -65 and 20 degrees
constexpr float kAround = 1500;                         // what moves this near changes a standing map
constexpr double kStill = 0.5;                          // seconds without moving: standing
constexpr float kBodySlack = 10;     // units around the model's box that still belong to the vehicle
constexpr float kBodyGrowth = 1.25f; // a part's sphere may be this much larger than the model's
constexpr std::uint32_t kChecks = 8;                    // standing maps compared with their surroundings

CullFilter casters(const ShadowCandidate& c, const LightObjectGpu& object) {
    CullFilter filter;
    filter.shadow_casters = true;
    filter.min_radius = 20;
    filter.body = vehicle_body(object.rows, c.body);
    return filter;
}

} // namespace

std::optional<CullFilter::Body> vehicle_body(const float (&rows)[3][4], const Aabb& body) {
    if (body.min.x > body.max.x || body.min.y > body.max.y || body.min.z > body.max.z) {
        return std::nullopt; // no model bounds: nothing is known to be its own
    }
    // Inverse of the upper 3 x 3 (any affine map: a rotation, a scale), by cofactors.
    const auto& a = rows;
    const float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    const float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    const float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (std::abs(det) < 1e-12f) {
        return std::nullopt;
    }
    const float r = 1.0f / det;
    float inv[3][3] = {{c00 * r, (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * r, (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * r},
                       {c01 * r, (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * r, (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * r},
                       {c02 * r, (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * r, (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * r}};
    CullFilter::Body result;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            result.to_local.m[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = inv[i][j];
        }
        result.to_local.m[static_cast<std::size_t>(i)][3] =
            -(inv[i][0] * a[0][3] + inv[i][1] * a[1][3] + inv[i][2] * a[2][3]);
    }
    // A little roomy: a part sticking out of the model's box (a mirror, a ladder) is its own too.
    result.box = {{body.min.x - kBodySlack, body.min.y - kBodySlack, body.min.z - kBodySlack},
                  {body.max.x + kBodySlack, body.max.y + kBodySlack, body.max.z + kBodySlack}};
    const Vec3 d{body.max.x - body.min.x, body.max.y - body.min.y, body.max.z - body.min.z};
    result.max_radius = kBodyGrowth * 0.5f * std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return result;
}

Mat4 emergency_face(Vec3 origin, std::uint32_t face) {
    const Vec3 forward[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    const Vec3 f = forward[face & 3];
    const Vec3 right{f.y, -f.x, 0}; // forward x up
    const auto along = [&](const Vec3& v) { return v.x * origin.x + v.y * origin.y + v.z * origin.z; };
    const Vec3 down{-(kHigh + kLow) * f.x / (kHigh - kLow), -(kHigh + kLow) * f.y / (kHigh - kLow),
                    2 / (kHigh - kLow)};
    const float depth = kFar / (kFar - kNear);
    Mat4 m;
    m.m[0] = {right.x, right.y, right.z, -along(right)};
    m.m[1] = {down.x, down.y, down.z, -along(down)};
    m.m[2] = {depth * f.x, depth * f.y, depth * f.z, -depth * (along(f) + kNear)};
    m.m[3] = {f.x, f.y, f.z, -along(f)};
    return m;
}

void EmergencyShadows::clear() {
    slots_ = {};
    tracks_.clear();
    frame_.count = 0;
}

void EmergencyShadows::add_faces(InstanceSet& instances, std::uint32_t slot, Vec3 origin,
                                 const CullFilter& filter) {
    const auto first = frame_.count;
    frame_.count += 4;
    if (frame_.renders.size() < frame_.count) {
        frame_.renders.resize(frame_.count);
    }
    std::array<Frustum, 4> faces;
    for (std::uint32_t face = 0; face < 4; ++face) {
        ShadowRender& r = frame_.renders[first + face];
        r.x = (slot % 8) * kEmergencyTile + (face % 2) * kEmergencyFace;
        r.y = (slot / 8) * kEmergencyTile + (face / 2) * kEmergencyFace;
        r.width = r.height = kEmergencyFace;
        r.view_projection = emergency_face(origin, face);
        faces[face] = frustum_from(r.view_projection);
        r.list.clear();
    }
    // Visit the sorted casters once per vehicle. Each list grows only to its own high-water mark.
    // A sphere can pass the far plane by its radius and a 45-degree side by another sqrt(2)
    // radii. Round up for the broad test, then keep the exact face tests, including overlaps.
    const auto reaches = [&](const Vec4& s) {
        const float reach = kFar + 3 * s.w;
        return std::abs(s.x - origin.x) <= reach && std::abs(s.y - origin.y) <= reach;
    };
    instances.for_each_near(filter, reaches, [&](std::uint32_t mesh, const GpuInstance& g, const Vec4& s) {
        if (!reaches(s)) {
            return;
        }
        for (std::size_t face = 0; face < faces.size(); ++face) {
            if (sphere_visible(faces[face], {s.x, s.y, s.z}, s.w)) {
                frame_.renders[first + face].list.add(mesh, g);
            }
        }
    });
}

const EmergencyShadowFrame& EmergencyShadows::prepare(InstanceSet& instances, LightFrameBuilder& lights,
                                                      Vec3 focus, double time, bool all) {
    frame_.count = frame_.lit = frame_.baked = 0;
    moving_ = 0;
    const LightFrame& frame = lights.frame();
    const auto& candidates = frame.shadow_candidates;
    if (candidates.empty()) {
        return frame_;
    }
    order_.clear();
    for (std::uint32_t i = 0; i < candidates.size(); ++i) {
        const Vec3& o = candidates[i].origin;
        order_.push_back({std::hypot(o.x - focus.x, o.y - focus.y), i});
    }
    std::sort(order_.begin(), order_.end());

    std::uint32_t budget = all ? kEmergencySlots * 4 : bake_faces;
    ++turn_;
    for (const auto& [distance, i] : order_) {
        const ShadowCandidate& c = candidates[i];
        const LightObjectGpu& object = frame.objects[c.object];
        auto [it, fresh] = tracks_.try_emplace(c.id);
        Track& t = it->second;
        const float moved = std::hypot(c.origin.x - t.origin.x, c.origin.y - t.origin.y, c.origin.z - t.origin.z);
        if (!fresh && (moved > 8 || std::abs(object.rows[0][0] - t.heading[0]) > 0.02f ||
                       std::abs(object.rows[1][0] - t.heading[1]) > 0.02f)) {
            t.moved_at = time;
        }
        if (fresh || t.moved_at == time) {
            t.origin = c.origin;
            t.heading[0] = object.rows[0][0];
            t.heading[1] = object.rows[1][0];
        }
        t.seen_at = time;

        // Its standing map, if it has one.
        Slot* own = nullptr;
        for (std::uint32_t s = kEmergencyMoving; s < kEmergencySlots; ++s) {
            if (slots_[s].used && slots_[s].id == c.id) {
                own = &slots_[s];
            }
        }
        if (!all && std::abs(time - t.moved_at) < kStill) {
            if (own) {
                own->drawn = false; // it left
            }
            if (moving_ < std::min(moving_limit, kEmergencyMoving)) {
                add_faces(instances, moving_, c.origin, casters(c, object));
                lights.set_shadow(c.object, c.origin, moving_);
                ++moving_;
                ++frame_.lit;
            }
            continue;
        }
        if (!own) {
            // A free one, else the one not seen for the longest.
            for (std::uint32_t s = kEmergencyMoving; s < kEmergencySlots; ++s) {
                Slot& slot = slots_[s];
                if (!slot.used) {
                    own = &slot;
                    break;
                }
                if (slot.seen_at < time && (!own || slot.seen_at < own->seen_at)) {
                    own = &slot;
                }
            }
            if (!own) {
                continue; // more vehicles than maps: the far ones go without
            }
            *own = {};
            own->used = true;
            own->id = c.id;
        }
        own->seen_at = time;
        const auto index = static_cast<std::uint32_t>(own - slots_.data());
        // What stands around it, now and then: a changed sum means its map is stale.
        std::uint64_t signature = own->signature;
        const bool check = all || !own->drawn || (turn_ + index) % (kEmergencySlots / kChecks) == 0;
        if (check) {
            signature = 1;
            CullFilter filter = casters(c, object);
            filter.statics = false;
            const auto near = [&](const Vec4& s) {
                return std::abs(s.x - c.origin.x) <= kAround + s.w && std::abs(s.y - c.origin.y) <= kAround + s.w;
            };
            instances.for_each_near(filter, near, [&](std::uint32_t mesh, const GpuInstance& g,
                                                      const Vec4& sphere) {
                if (std::abs(sphere.x - c.origin.x) > kAround || std::abs(sphere.y - c.origin.y) > kAround) {
                    return;
                }
                const auto q = [](float v) { return static_cast<std::uint64_t>(std::llround(v)) * 0x9E3779B97F4A7C15ull; };
                std::uint64_t h = q(sphere.x / 8) + (q(sphere.y / 8) << 1) + (q(sphere.z / 8) << 2) +
                                  (q(g.rows[0][0] * 16) << 3) + (q(g.rows[1][0] * 16) << 4) + mesh;
                signature += (h ^ (h >> 29)) * 0xBF58476D1CE4E5B9ull;
            });
        }
        const bool stale = !own->drawn || signature != own->signature ||
                           std::hypot(c.origin.x - own->origin.x, c.origin.y - own->origin.y) > 8;
        if (stale && budget >= 4) {
            budget -= 4;
            add_faces(instances, index, c.origin, casters(c, object));
            own->origin = c.origin;
            own->signature = signature;
            own->drawn = true;
            frame_.baked += 4;
        }
        if (own->drawn) { // a stale map serves until its turn comes
            lights.set_shadow(c.object, own->origin, index);
            ++frame_.lit;
        }
    }
    // Forget vehicles long gone.
    if (tracks_.size() > 4 * kEmergencySlots) {
        std::erase_if(tracks_, [&](const auto& entry) { return time - entry.second.seen_at > 5; });
    }
    return frame_;
}

} // namespace oe::render
