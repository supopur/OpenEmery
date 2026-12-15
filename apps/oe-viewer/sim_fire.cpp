#include "sim_fire.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace oe::viewer {

using render::cross;
using render::length;
using render::operator+;
using render::operator-;
using render::operator*;

std::vector<std::uint32_t> SimFire::init(const sim::World& world, const sim::FireSystem& fire) {
    bodies_.clear();
    placed_index_.clear();
    indexed_upto_ = 0;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        const sim::ObjectId id = world.id(s);
        if (!fire.has_fire(id)) {
            continue;
        }
        const bool mover = world.mover_index(s) != sim::World::kNoSlot ||
                           world.kind(s) == sim::ObjectKind::Vehicle || world.kind(s) == sim::ObjectKind::Person;
        if (mover) {
            continue; // movers are tracked by the stream already
        }
        Body b;
        b.position = world.position(s);
        b.radius = std::max(140.0f, world.radius_xy(s));
        b.house = world.kind(s) == sim::ObjectKind::OpenHouse || world.kind(s) == sim::ObjectKind::House;
        bodies_.emplace(id.value, b);
        ids.push_back(id.value);
    }
    return ids;
}

void SimFire::ignite_near(sim::SimRunner& runner, Vec3 centre, std::uint32_t n) {
    std::vector<std::pair<float, std::uint32_t>> candidates;
    for (const auto& [id, b] : bodies_) {
        if (b.house) {
            candidates.emplace_back(std::hypot(b.position.x - centre.x, b.position.y - centre.y), id);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    for (std::size_t i = 0; i < candidates.size() && i < n; ++i) {
        runner.submit(sim::cmd::Ignite{sim::ObjectId{candidates[i].second}, sim::kNoFire, 0.0f});
    }
    std::fprintf(stderr, "fire demo: %zu objects set on fire\n", std::min<std::size_t>(n, candidates.size()));
}

const MapStream::PlacedObject* SimFire::placed(sim::ObjectId id, const MapStream& stream) {
    const auto& list = stream.placed_objects();
    for (; indexed_upto_ < list.size(); ++indexed_upto_) {
        if (list[indexed_upto_].map_id != 0) {
            placed_index_[list[indexed_upto_].map_id] = indexed_upto_;
        }
    }
    const auto it = placed_index_.find(id.value);
    return it != placed_index_.end() && it->second < list.size() && list[it->second].map_id == id.value
               ? &list[it->second]
               : nullptr;
}

std::optional<sim::EventPlace> SimFire::place_of(sim::ObjectId id, const MapStream& stream, const Scene& scene) {
    const auto it = bodies_.find(id.value);
    if (const auto* p = placed(id, stream); p && !p->parts.empty()) {
        // Over the instances: the centre of their spheres on the ground below, the radius over all.
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const auto& part : p->parts) {
            const Vec4 s = scene.instances.sphere(part.id);
            if (s.w <= 0) {
                continue;
            }
            lo = {std::min(lo.x, s.x - s.w), std::min(lo.y, s.y - s.w), std::min(lo.z, s.z - s.w)};
            hi = {std::max(hi.x, s.x + s.w), std::max(hi.y, s.y + s.w), std::max(hi.z, s.z + s.w)};
        }
        if (lo.x < hi.x) {
            const float radius = 0.5f * std::max(hi.x - lo.x, hi.y - lo.y);
            return sim::EventPlace{{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, lo.z}, radius};
        }
    }
    if (it != bodies_.end()) {
        return sim::EventPlace{it->second.position, it->second.radius};
    }
    return std::nullopt;
}

namespace {

std::uint32_t mix(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

constexpr std::size_t kSurfaceSamples = 400;
constexpr std::uint32_t kMaxFlames = 40; // per fire of the sim
constexpr float kFlameRadiusMin = 40, kFlameRadiusMax = 70;

} // namespace

const SimFire::Surface* SimFire::surface_of(const MapStream::PlacedObject& object) {
    Surface& s = surfaces_[object.map_id];
    if (s.ready) {
        return s.points.empty() ? nullptr : &s;
    }
    struct Tri {
        Vec3 a, b, c;
    };
    std::vector<Tri> tris;
    std::vector<float> cumulative;
    float total = 0;
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    std::size_t parts_with_model = 0;
    for (const auto& part : object.parts) {
        if (!part.model || part.model->render.vertices.empty()) {
            continue;
        }
        ++parts_with_model;
        const auto& v = part.model->render.vertices;
        const auto& idx = part.model->render.indices;
        std::vector<Vec3> p(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) {
            p[i] = render::transform_point(part.offset, v[i].position);
            lo = {std::min(lo.x, p[i].x), std::min(lo.y, p[i].y), std::min(lo.z, p[i].z)};
            hi = {std::max(hi.x, p[i].x), std::max(hi.y, p[i].y), std::max(hi.z, p[i].z)};
        }
        for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
            if (idx[i] >= p.size() || idx[i + 1] >= p.size() || idx[i + 2] >= p.size()) {
                continue;
            }
            tris.push_back({p[idx[i]], p[idx[i + 1]], p[idx[i + 2]]});
        }
    }
    if (parts_with_model == 0) {
        s.ready = !object.parts.empty(); // placed, but nothing to take points from: no flames
        return nullptr;
    }
    // Only the upper part of the object burns in the picture: a house's windows and roof, a tree's
    // crown, a car's body; never what touches the ground.
    const float height = hi.z - lo.z;
    const float min_z = lo.z + (height >= 100.0f ? 0.3f * height : 0.0f);
    std::vector<Vec3> candidates;
    for (int pass = 0; pass < 2 && candidates.empty(); ++pass) {
        tris.erase(std::remove_if(tris.begin(), tris.end(),
                                  [&](const Tri& t) {
                                      const Vec3 n = cross(t.b - t.a, t.c - t.a);
                                      const float len = length(n);
                                      return len < 1e-3f || n.z / len < -0.3f; // underside
                                  }),
                   tris.end());
        cumulative.clear();
        total = 0;
        for (const Tri& t : tris) {
            const float area = 0.5f * length(cross(t.b - t.a, t.c - t.a));
            // Roofs and walls both; the roof more, since flames show best there.
            total += area;
            cumulative.push_back(total);
        }
        if (total <= 0) {
            break;
        }
        std::uint32_t rng = 0x9e3779b9u ^ object.map_id;
        const auto next = [&] {
            rng = mix(rng + 0x9e3779b9u);
            return static_cast<float>(rng >> 8) / 16777216.0f;
        };
        for (std::size_t i = 0; i < kSurfaceSamples * 8 && candidates.size() < kSurfaceSamples; ++i) {
            const float pick = next() * total;
            const std::size_t t = static_cast<std::size_t>(
                std::lower_bound(cumulative.begin(), cumulative.end(), pick) - cumulative.begin());
            if (t >= tris.size()) {
                continue;
            }
            float u = next(), w = next();
            if (u + w > 1) {
                u = 1 - u;
                w = 1 - w;
            }
            const Tri& tr = tris[t];
            const Vec3 point = tr.a + (tr.b - tr.a) * u + (tr.c - tr.a) * w;
            if (point.z >= (pass == 0 ? min_z : lo.z)) {
                candidates.push_back(point);
            }
        }
    }
    s.points = std::move(candidates);
    s.ready = true;
    return s.points.empty() ? nullptr : &s;
}

void SimFire::anchor(const sim::Snapshot& latest, const MapStream& stream, float dt) {
    anchored_.clear();
    const float keep = dt > 0 ? std::exp(-dt / 1.5f) : 0.0f; // strength follows the sim over ~1.5 s
    for (std::size_t n = 0; n < latest.fire_emitters.size() && n < frame_.emitters.size(); ++n) {
        const sim::FireEmitter& e = latest.fire_emitters[n];
        const model::FireEmitter& base = frame_.emitters[n];
        float& smooth = smooth_.try_emplace(e.fire.value, base.intensity).first->second;
        smooth = smooth * keep + base.intensity * (1 - keep);
        const MapStream::PlacedObject* object = e.object ? placed(e.object, stream) : nullptr;
        if (!e.object) {
            anchored_.push_back(base); // a fire the map placed itself: where the map says
            continue;
        }
        const Surface* surface = object ? surface_of(*object) : nullptr;
        if (!surface) {
            continue; // the object's model is not here yet: no flames in the air
        }
        // Where the object is now: placed once, or moved by the simulation.
        Mat4 world = object->world;
        if (object->mover) {
            const sim::ObjectState* state = latest.find(e.object);
            if (!state || (state->flags & (sim::kHidden | sim::kInVehicle))) {
                continue;
            }
            world = render::affine(state->rotation, state->position);
        }
        // The flames: this many for this fire, started in a fixed order so that a growing fire
        // lights more places instead of rearranging.
        const float reach = std::max(e.size, 60.0f);
        const std::uint32_t count =
            std::clamp(static_cast<std::uint32_t>(std::ceil(reach / 40.0f)), 1u, kMaxFlames);
        chosen_.clear();
        const bool whole_object = std::hypot(e.position.x - world.m[0][3], e.position.y - world.m[1][3]) < 5.0f;
        std::uint32_t nearest = 0;
        float nearest_d = 1e30f;
        for (std::uint32_t i = 0; i < surface->points.size(); ++i) {
            const Vec3 w = render::transform_point(world, surface->points[i]);
            const float dx = w.x - e.position.x, dy = w.y - e.position.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < nearest_d) {
                nearest_d = d;
                nearest = i;
            }
            if (whole_object || d <= reach) {
                chosen_.emplace_back(mix(i * 2654435761u + e.fire.value), i);
            }
        }
        if (chosen_.empty()) {
            chosen_.emplace_back(0u, nearest);
        }
        std::sort(chosen_.begin(), chosen_.end());
        const std::uint32_t total = std::min<std::uint32_t>(count, static_cast<std::uint32_t>(chosen_.size()));
        // The sim's strength is a share of the fire's own peak, which creeps up slowly for a car:
        // a lit fire shows at once, and its flames grow with the square root of that share.
        const float strength = std::clamp(0.2f + 0.8f * std::sqrt(smooth), 0.0f, 1.0f);
        const std::uint32_t active = std::clamp(
            static_cast<std::uint32_t>(std::ceil(static_cast<float>(total) * std::min(1.0f, strength * 1.2f))), 1u,
            total);
        const float radius =
            std::clamp(e.size / std::sqrt(static_cast<float>(total)) * 0.5f, kFlameRadiusMin, kFlameRadiusMax);
        for (std::uint32_t k = 0; k < active; ++k) {
            model::FireEmitter f = base;
            f.id = base.id * 32 + k;
            f.position = render::transform_point(world, surface->points[chosen_[k].second]);
            f.radius = radius;
            f.intensity = strength;
            anchored_.push_back(f);
        }
    }
    frame_.emitters.swap(anchored_);
}

void SimFire::update(const sim::Snapshot& latest, const MapStream& stream, Scene& scene) {
    const sim::PlaceOf place = [&](sim::ObjectId id) { return place_of(id, stream, scene); };
    // Each event is drawn once, however many ticks came since the last frame; the first frame
    // draws none of those from before it (a map loading).
    if (!seen_events_) {
        seen_events_ = true;
        for (const auto& e : latest.recent_fire_events) {
            last_event_ = std::max(last_event_, e.seq);
        }
    }
    last_event_ = sim::write_fire_frame(latest, place, last_event_, frame_);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float dt = last_time_ < 0 ? 0.0f : static_cast<float>(std::min(0.25, now - last_time_));
    last_time_ = now;
    anchor(latest, stream, dt);
    fires_ = static_cast<std::uint32_t>(frame_.emitters.size());
    jets_ = static_cast<std::uint32_t>(frame_.streams.size());

    // Char: each burning or burnt object's instances darken with its burn amount and glow while a
    // fire on it is strong.
    heat_.clear();
    for (const sim::FireEmitter& e : latest.fire_emitters) {
        if (e.object) {
            float& h = heat_[e.object.value];
            h = std::max(h, e.intensity);
        }
    }
    charred_ = 0;
    for (const sim::BurnAmount& b : latest.burn_amounts) {
        const auto* p = placed(b.object, stream);
        if (!p) {
            continue;
        }
        const auto h = heat_.find(b.object.value);
        const float heat = h != heat_.end() ? h->second : 0.0f;
        for (const auto& part : p->parts) {
            scene.instances.set_burn(part.id, b.amount, heat);
        }
        ++charred_;
    }
}

std::string SimFire::status() const {
    if (fires_ == 0 && jets_ == 0 && charred_ == 0) {
        return {};
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, ", flames %u, jets %u, charred %u", fires_, jets_, charred_);
    return buf;
}

} // namespace oe::viewer
