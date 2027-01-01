#include "sim_fire.hpp"

#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <utility>

namespace oe::viewer {

using render::cross;
using render::length;
using render::operator+;
using render::operator-;
using render::operator*;

std::vector<std::uint32_t> SimFire::init(const std::vector<net::Burnable>& burnables) {
    bodies_.clear();
    std::vector<std::uint32_t> ids;
    for (const net::Burnable& burnable : burnables) {
        if (!burnable.object || burnable.moves) {
            continue; // movers are tracked by the stream already
        }
        Body b;
        b.position = burnable.position;
        b.radius = std::max(140.0f, burnable.radius_xy);
        b.house = burnable.kind == sim::ObjectKind::OpenHouse || burnable.kind == sim::ObjectKind::House;
        bodies_.emplace(burnable.object.value, b);
        ids.push_back(burnable.object.value);
    }
    return ids;
}

void SimFire::ignite_near(GameLink& game, Vec3 centre, std::uint32_t n) {
    std::vector<std::pair<float, std::uint32_t>> candidates;
    for (const auto& [id, b] : bodies_) {
        if (b.house) {
            candidates.emplace_back(std::hypot(b.position.x - centre.x, b.position.y - centre.y), id);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    for (std::size_t i = 0; i < candidates.size() && i < n; ++i) {
        game.submit(sim::cmd::Ignite{sim::ObjectId{candidates[i].second}, sim::kNoFire, 0.0f});
    }
    std::fprintf(stderr, "fire demo: %zu objects set on fire\n", std::min<std::size_t>(n, candidates.size()));
}

const MapStream::PlacedObject* SimFire::placed(sim::ObjectId id, const MapStream& stream) {
    return stream.placed_object(id.value);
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

constexpr std::size_t kSurfaceSamples = 1500;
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
    // Points spread over the surface by area, in the object's own frame: roofs and walls, not the
    // underside and not what touches the ground.
    const float height = hi.z - lo.z;
    const float min_z = lo.z + std::min(0.1f * height, 100.0f);
    tris.erase(std::remove_if(tris.begin(), tris.end(),
                              [&](const Tri& t) {
                                  const Vec3 n = cross(t.b - t.a, t.c - t.a);
                                  const float len = length(n);
                                  return len < 1e-3f || n.z / len < -0.3f;
                              }),
               tris.end());
    std::vector<float> cumulative;
    float total = 0;
    for (const Tri& t : tris) {
        total += 0.5f * length(cross(t.b - t.a, t.c - t.a));
        cumulative.push_back(total);
    }
    std::uint32_t rng = 0x9e3779b9u ^ object.map_id;
    const auto next = [&] {
        rng ^= rng << 13; // xorshift32
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return static_cast<float>(rng >> 8) / 16777216.0f;
    };
    for (std::size_t i = 0; total > 0 && i < kSurfaceSamples * 4 && s.points.size() < kSurfaceSamples; ++i) {
        const std::size_t t = static_cast<std::size_t>(
            std::lower_bound(cumulative.begin(), cumulative.end(), next() * total) - cumulative.begin());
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
        if (point.z >= min_z) {
            s.points.push_back(point);
        }
    }
    s.lo = lo;
    s.hi = hi;
    s.ready = true;
    return s.points.empty() ? nullptr : &s;
}

SimFire::Openings& SimFire::openings_of(const MapStream::PlacedObject& object) {
    Openings& op = openings_[object.map_id];
    if (op.ready) {
        return op;
    }
    // The same finder and filters as the night windows use (assets/openings.hpp).
    std::vector<OpeningPart> parts;
    parts.reserve(object.parts.size());
    for (const auto& part : object.parts) {
        parts.push_back({part.model, part.offset});
    }
    ObjectOpenings found = find_object_openings(finder_, parts);
    if (!found.ready) {
        return op; // its models are not here yet: try again later
    }
    op.list = std::move(found.list);
    op.heat.assign(op.list.size(), 0.0f);
    op.soot.assign(op.list.size(), 0.0f);
    op.lo = found.lo;
    op.hi = found.hi;
    op.ready = true;
    return op;
}

void SimFire::add_vehicle(const model::FireEmitter& base, const Openings& op, float share) {
    // A burning car burns from its cabin: a tall flame mass over it, flames out of its windows (the
    // openings), and once it is well alight burning fuel under it and burning tyres.
    const Vec3 size = op.hi - op.lo;
    const bool along_x = size.x >= size.y;
    const float length_ = along_x ? size.x : size.y, width = along_x ? size.y : size.x;
    const auto local = [&](float l, float w, float z) {
        const Vec3 p = along_x ? Vec3{0.5f * (op.lo.x + op.hi.x) + l, 0.5f * (op.lo.y + op.hi.y) + w, z}
                               : Vec3{0.5f * (op.lo.x + op.hi.x) + w, 0.5f * (op.lo.y + op.hi.y) + l, z};
        return render::transform_point(op.world, p);
    };
    std::uint32_t k = 0;
    const auto add = [&](Vec3 at, float radius, float intensity, model::FireType type, float smoke) {
        model::FireEmitter f = base;
        f.id = base.id * 64 + 40 + k++;
        f.position = at;
        f.radius = radius;
        f.intensity = std::clamp(intensity, 0.0f, 1.0f);
        f.type = type;
        f.smoke = smoke;
        anchored_.push_back(f);
    };
    const float cabin_z = op.lo.z + 0.62f * size.z;
    const float mass = std::clamp(0.2f + 0.8f * share, 0.0f, 1.0f);
    add(local(-0.18f * length_, 0, cabin_z), 0.42f * width, mass, model::FireType::Plastic, 1.0f);
    if (share > 0.35f) {
        add(local(0.18f * length_, 0, cabin_z), 0.38f * width, (share - 0.35f) / 0.65f, model::FireType::Plastic, 1.0f);
    }
    if (share > 0.5f) {
        const float pool = (share - 0.5f) / 0.5f;
        add(local(-0.15f * length_, 0, op.lo.z + 2), 0.35f * width, 0.8f * pool, model::FireType::Liquid, 0.9f);
        add(local(0.2f * length_, 0.1f * width, op.lo.z + 2), 0.3f * width, 0.6f * pool, model::FireType::Liquid, 0.9f);
        for (int c = 0; c < 4; ++c) { // tyres
            add(local(((c & 1) ? 0.33f : -0.33f) * length_, ((c & 2) ? 0.42f : -0.42f) * width, op.lo.z + 14), 16,
                0.5f * pool, model::FireType::Plastic, 1.0f);
        }
    }
}

void SimFire::add_roof(const model::FireEmitter& base, const MapStream::PlacedObject& object, const Mat4& world,
                       Vec3 at, float share) {
    // Late in a building fire the roof above the room burns through: flames on the roof's surface
    // nearest above the fire point.
    const Surface* surface = surface_of(object);
    if (!surface || share < 0.7f) {
        return;
    }
    Placement& place = placements_[base.id ^ 0x80000000u];
    if (!place.ready) {
        place.ready = true;
        const float top = surface->hi.z - 0.12f * (surface->hi.z - surface->lo.z);
        std::vector<std::pair<float, std::uint32_t>> by_distance;
        for (std::uint32_t i = 0; i < surface->points.size(); ++i) {
            const Vec3& p = surface->points[i];
            if (p.z >= top) {
                by_distance.emplace_back(std::hypot(p.x - at.x, p.y - at.y), i);
            }
        }
        std::sort(by_distance.begin(), by_distance.end());
        for (std::size_t j = 0; j < by_distance.size() && j < 6; ++j) {
            place.points.push_back(surface->points[by_distance[j * 3 < by_distance.size() ? j * 3 : j].second]);
        }
        place.radius = 60;
    }
    const float strength = (share - 0.7f) / 0.3f;
    const auto active = static_cast<std::uint32_t>(std::ceil(strength * static_cast<float>(place.points.size())));
    for (std::uint32_t k = 0; k < active && k < place.points.size(); ++k) {
        model::FireEmitter f = base;
        f.id = base.id * 64 + 50 + k;
        f.position = render::transform_point(world, place.points[k]);
        f.radius = place.radius;
        f.intensity = std::clamp(0.3f + 0.7f * strength, 0.0f, 1.0f);
        anchored_.push_back(f);
    }
}

void SimFire::anchor(const sim::Snapshot& latest, const MapStream& stream, float dt, float sim_dt, Scene& scene) {
    anchored_.clear();
    const float keep = dt > 0 ? std::exp(-dt / 1.5f) : 0.0f; // strength follows the sim over ~1.5 s
    for (auto& [id, c] : chars_) {
        c.heat = 0; // set again below for the fires that still burn
    }
    for (auto& [id, op] : openings_) {
        std::fill(op.heat.begin(), op.heat.end(), 0.0f);
        op.seen = false;
    }
    for (std::size_t n = 0; n < latest.fire_emitters.size() && n < frame_.emitters.size(); ++n) {
        const sim::FireEmitter& e = latest.fire_emitters[n];
        // Invisible, non-selectable vehicles are used as blinking radar markers.
        if (e.intensity == 0) {
            const auto* state = latest.find(e.object);
            if (state && (state->flags & sim::kSmoking) && (state->flags & sim::kNotSelectable)) continue;
        }
        const model::FireEmitter& base = frame_.emitters[n];
        float& smooth = smooth_.try_emplace(e.fire.value, base.intensity).first->second;
        smooth = smooth * keep + base.intensity * (1 - keep);
        const auto place_effects = [&](const model::FireStages& stages, const Mat4& world) {
            const auto& list = e.large && !stages.large.empty() ? stages.large : stages.small;
            const auto& effects = list.empty() ? stages.large : list;
            std::uint32_t slot = 0;
            for (const auto& effect : effects) {
                auto f = base;
                f.id = base.id * 128 + (e.large ? 64 : 0) + slot++;
                f.position = render::transform_point(world, effect.position);
                f.heading = std::atan2(world.m[1][0], world.m[0][0]) +
                            effect.rotation.x * (std::numbers::pi_v<float> / 180.0f);
                f.effect = effect.name;
                anchored_.push_back(std::move(f));
            }
            return !effects.empty();
        };
        if (!e.object) {
            if (original && e.intensity > 0 && e.effect_index && e.effect_index <= map_fires.size() &&
                place_effects(map_fires[e.effect_index - 1].effects, render::translation(e.position))) continue;
            anchored_.push_back(base); // a fire the map placed itself: where the map says
            continue;
        }
        const MapStream::PlacedObject* object = placed(e.object, stream);
        if (!object) {
            continue; // not drawn (yet): no flames in the air
        }
        if (e.intensity > 0) hot_[e.object.value] = true;
        // Where the object is now: placed once, or moved by the simulation.
        Mat4 world = object->world;
        if (object->mover) {
            const sim::ObjectState* state = latest.find(e.object);
            if (!state || (state->flags & (sim::kHidden | sim::kInVehicle))) {
                continue;
            }
            world = render::affine(state->rotation, state->position);
        }
        if (original && e.intensity > 0 && object->prototype && e.effect_index &&
            e.effect_index <= object->prototype->fire_stages.size() &&
            place_effects(object->prototype->fire_stages[e.effect_index - 1], world)) {
            if (gated_.insert(e.object.value).second) {
                for (const auto& part : object->parts) scene.instances.set_burn(part.id, 1.0f);
            }
            continue;
        }
        if (original) {
            auto f = base;
            if (e.intensity == 0 && object->mover) {
                f.effect = "smokeaccidentcar";
                f.position = render::transform_point(world, {0, 0, 80});
            }
            anchored_.push_back(std::move(f));
            continue;
        }
        // The sim's strength is a share of the fire's own peak, which creeps up slowly (a car's
        // reaches 0.07 in a minute): the look follows its square root.
        const float share = std::sqrt(std::clamp(smooth, 0.0f, 1.0f));
        const Vec3 at = render::transform_point(render::inverse_rigid(world), e.position);
        const bool vehicle = latest.find(e.object) && object->mover && e.size >= 60;
        // A smoking engine has no flame front. Do not light the cabin, mark
        // bodywork burnt or wait for window geometry before showing the smoke.
        if (vehicle && e.intensity == 0 && e.smoke > 0) {
            auto smoke = base;
            smoke.position = render::transform_point(world, {0, 0, 80});
            smoke.radius = 55;
            smoke.type = model::FireType::Plastic;
            anchored_.push_back(smoke);
            continue;
        }
        Openings& op = openings_of(*object);
        if (!op.ready) {
            continue;
        }
        if (!op.list.empty() || vehicle) {
            // The room's fire reaches the openings around its fire point, nearest first, farther
            // ones as it grows (heights count more: a fire spreads along its floor first).
            op.world = world;
            op.seen = true;
            op.smoke = std::max(base.smoke, 0.6f);
            op.type = base.type;
            const float reach = vehicle ? std::max(e.size * 2.5f, 400.0f) : std::max(e.size * 1.1f, 350.0f);
            for (std::size_t i = 0; i < op.list.size(); ++i) {
                Vec3 d = op.list[i].center - at;
                d.z *= 1.6f;
                const float r = length(d) / reach;
                op.heat[i] = std::max(op.heat[i], std::clamp((share * 1.25f - r) * 2.5f, 0.0f, 1.0f));
            }
            if (vehicle) {
                add_vehicle(base, op, share);
            } else {
                add_roof(base, *object, world, at, share);
            }
            if (gated_.insert(e.object.value).second) {
                for (const auto& part : object->parts) {
                    scene.instances.set_burn(part.id, vehicle ? 0.5f : 1.0f);
                }
            }
            if (!vehicle) {
                continue; // a building's damage is the soot above its openings
            }
        } else {
            // Anything else: small flames on its own surface around the fire point, spreading
            // from there in a fixed order, chosen once per fire in the object's own frame.
            const Surface* surface = surface_of(*object);
            if (!surface) {
                continue;
            }
            Placement& place = placements_[e.fire.value];
            if (!place.ready) {
                place.ready = true;
                std::vector<std::pair<float, std::uint32_t>> by_distance;
                const float reach = std::max(e.size * 1.3f, 150.0f);
                for (std::uint32_t i = 0; i < surface->points.size(); ++i) {
                    const float d = length(surface->points[i] - at);
                    if (d <= reach) {
                        by_distance.emplace_back(d, i);
                    }
                }
                std::sort(by_distance.begin(), by_distance.end());
                if (by_distance.empty()) { // the point is far from any surface: the nearest one
                    float best = 1e30f;
                    std::uint32_t nearest = 0;
                    for (std::uint32_t i = 0; i < surface->points.size(); ++i) {
                        const float d = length(surface->points[i] - at);
                        if (d < best) {
                            best = d;
                            nearest = i;
                        }
                    }
                    by_distance.emplace_back(best, nearest);
                }
                const std::uint32_t want = std::clamp(static_cast<std::uint32_t>(std::ceil(e.size / 40.0f)), 1u, kMaxFlames);
                const std::uint32_t count = std::min<std::uint32_t>(want, static_cast<std::uint32_t>(by_distance.size()));
                for (std::uint32_t j = 0; j < count; ++j) { // evenly through the distance order
                    place.points.push_back(surface->points[by_distance[(static_cast<std::size_t>(j) * by_distance.size()) / count].second]);
                }
                place.radius = std::clamp(e.size / std::sqrt(static_cast<float>(count)) * 0.5f, kFlameRadiusMin, kFlameRadiusMax);
            }
            const auto total = static_cast<std::uint32_t>(place.points.size());
            const float strength = std::clamp(0.2f + 0.8f * share, 0.0f, 1.0f);
            const std::uint32_t active =
                std::clamp(static_cast<std::uint32_t>(std::ceil(static_cast<float>(total) * share)), 1u, total);
            for (std::uint32_t k = 0; k < active; ++k) {
                model::FireEmitter f = base;
                f.id = base.id * 64 + k;
                f.position = render::transform_point(world, place.points[k]);
                f.radius = place.radius;
                f.intensity = strength;
                anchored_.push_back(f);
            }
            if (gated_.insert(e.object.value).second) {
                for (const auto& part : object->parts) {
                    scene.instances.set_burn(part.id, 1.0f);
                }
            }
        }

        // Char: a patch around the fire point that grows with the fire and darkens while it burns;
        // it stays when the fire is out.
        Char& c = chars_[e.fire.value];
        c.position = e.position;
        c.radius = std::max(c.radius, std::min(90.0f + share * e.size * (vehicle ? 2.0f : 0.8f), 420.0f));
        const float strength = std::clamp(0.2f + 0.8f * share, 0.0f, 1.0f);
        c.amount = settle_ ? strength
                           : std::min(1.0f, c.amount + sim_dt * (0.35f + 0.65f * strength) / 45.0f);
        c.heat = strength;
    }
    // After the char above: what burns melts its snow, and cold again it collects it.
    for (auto it = hot_.begin(); it != hot_.end();) {
        if (const auto* o = stream.placed_object(it->first)) {
            for (const auto& part : o->parts) scene.instances.set_heat(part.id, it->second ? 1.0f : 0.0f);
        }
        if (!it->second) {
            it = hot_.erase(it);
            continue;
        }
        it->second = false;
        ++it;
    }
    add_vents(scene, sim_dt);
    frame_.emitters.swap(anchored_);
}

void SimFire::add_vents(Scene& scene, float sim_dt) {
    vents_.clear();
    for (auto& [id, op] : openings_) {
        if (op.list.empty()) {
            continue;
        }
        const Mat4& world = op.world;
        for (std::size_t i = 0; i < op.list.size(); ++i) {
            const float heat = op.seen ? op.heat[i] : 0.0f;
            const float flames = std::clamp((heat - 0.22f) / 0.63f, 0.0f, 1.0f);
            op.soot[i] = settle_ ? flames : std::min(1.0f, op.soot[i] + sim_dt * flames / 25.0f);
            if (heat < 0.02f && op.soot[i] < 0.01f) {
                continue;
            }
            const Opening& o = op.list[i];
            const Vec3 centre = render::transform_point(world, o.center);
            Vec3 normal = render::transform_direction(world, o.normal);
            normal = render::normalize(Vec3{normal.x, normal.y, 0});
            const float glow = std::clamp(heat / 0.45f, 0.0f, 1.0f);
            vents_.push_back({centre, normal, 0.5f * o.width, 0.5f * o.height, glow * glow * (3 - 2 * glow), op.soot[i]});
            if (heat < 0.02f) {
                continue;
            }
            model::FireEmitter f;
            f.id = id * 1031u + static_cast<std::uint32_t>(i) + 0x40000000u;
            f.position = centre;
            f.radius = 0.5f * o.width;
            f.intensity = heat;
            f.smoke = op.smoke;
            f.type = op.type;
            f.vent_normal = normal;
            f.vent_width = o.width;
            f.vent_height = o.height;
            anchored_.push_back(f);
        }
    }
    // The openings for the surface shader: the glowing ones first, then the most sooted.
    const std::size_t shown = std::min<std::size_t>(vents_.size(), render::kMaxFireVents);
    std::partial_sort(vents_.begin(), vents_.begin() + static_cast<std::ptrdiff_t>(shown), vents_.end(),
                      [](const render::FireVent& a, const render::FireVent& b) {
                          return a.glow * 4 + a.soot > b.glow * 4 + b.soot;
                      });
    std::copy_n(vents_.begin(), shown, scene.lighting.fire_vents.begin());
    scene.lighting.fire_vent_count = static_cast<std::uint32_t>(shown);
}

void SimFire::restart() {
    uncharr_ = settle_ = true;
    monitors_.clear();
    smooth_.clear();
    placements_.clear();
    chars_.clear();
    for (auto& [id, op] : openings_) { // the openings found stay: finding them is slow
        std::fill(op.heat.begin(), op.heat.end(), 0.0f);
        std::fill(op.soot.begin(), op.soot.end(), 0.0f);
        op.seen = false;
    }
    frame_.clear();
    last_event_ = 0;
    seen_events_ = false;
    last_time_ = last_sim_time_ = -1;
}

void SimFire::apply_damage(const sim::Snapshot& latest, MapStream& stream, Scene& scene) {
    if (std::exchange(uncharr_, false)) {
        for (const std::uint32_t id : gated_) {
            if (const auto* o = stream.placed_object(id)) {
                for (const auto& part : o->parts) scene.instances.set_burn(part.id, 0);
            }
        }
        for (const auto& [id, hot] : hot_) {
            if (const auto* o = stream.placed_object(id)) {
                for (const auto& part : o->parts) scene.instances.set_heat(part.id, 0.0f);
            }
        }
        gated_.clear(); // what the state still says burnt is charred again below
        hot_.clear();
    }
    // A script resetting the status to normal removes the entry from the sparse snapshot.
    for (const auto& b : latest.burn_amounts) {
        damaged_[b.object.value] = true;
        if (const auto* o = placed(b.object, stream)) {
            const auto stage = b.status == sim::BurnStatus::FullBurned   ? 2
                               : b.status == sim::BurnStatus::HalfBurned ? 1
                                                                         : 0;
            stream.show_burnt(*o, static_cast<std::uint8_t>(stage), scene);
            // A late join or a scripted fire can skip the live flames that normally darken windows.
            if (stage && !o->mover && gated_.insert(b.object.value).second) {
                for (const auto& part : o->parts) {
                    scene.instances.set_burn(part.id, 1.0f);
                }
            }
        }
    }
    for (auto it = damaged_.begin(); it != damaged_.end();) {
        if (it->second) {
            it->second = false;
            ++it;
            continue;
        }
        if (const auto* o = stream.placed_object(it->first)) {
            stream.show_burnt(*o, 0, scene);
            for (const auto& part : o->parts) {
                scene.instances.set_burn(part.id, 0);
            }
        }
        gated_.erase(it->first);
        it = damaged_.erase(it);
    }
}

Mat4 SimFire::pose_monitor(const sim::Snapshot& latest, sim::ObjectId id, const Mat4& world,
                           const Mat4& mount, const render::RenderMesh& mesh, float dt) {
    std::optional<Vec3> target;
    for (const auto& jet : latest.agent_jets) {
        if (jet.source == id && jet.mode == sim::ExtinguishMode::Cannon) {
            target = render::transform_point(render::inverse_rigid(world), jet.target);
            break;
        }
    }
    if (!target && !monitors_.contains(id.value)) return mount;
    auto [it, fresh] = monitors_.try_emplace(id.value);
    Monitor& m = it->second;
    if (fresh) m.tip = render::monitor_tip(mesh.vertices);
    const Mat4 pose = render::turn_monitor(mount, target, dt, m.yaw);
    m.nozzle = render::transform_point(world * pose, m.tip);
    m.seen = target.has_value() || m.yaw != 0;
    return pose;
}

void SimFire::update(const sim::Snapshot& latest, MapStream& stream, Scene& scene,
                     const std::unordered_map<std::uint32_t, Vec3>& hands) {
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
    const auto steady = std::chrono::steady_clock::now().time_since_epoch();
    const double now = time_ ? *time_ : std::chrono::duration<double>(steady).count();
    const float dt = last_time_ < 0 ? 0.0f : static_cast<float>(std::clamp(now - last_time_, 0.0, 0.25));
    last_time_ = now;
    const float sim_dt = last_sim_time_ < 0 ? 0.0f : static_cast<float>(std::clamp(latest.time - last_sim_time_, 0.0, 1.0));
    last_sim_time_ = latest.time;
    anchor(latest, stream, dt, sim_dt, scene);
    fires_ = static_cast<std::uint32_t>(frame_.emitters.size());
    for (model::AgentStream& s : frame_.streams) {
        const auto id = static_cast<std::uint32_t>(s.id);
        if (s.monitor) {
            if (const auto it = monitors_.find(id); it != monitors_.end() && it->second.seen) {
                s.nozzle = it->second.nozzle;
            }
            continue;
        }
        const auto hand = hands.find(id);
        if (hand != hands.end()) {
            const Vec3 to{s.target.x - hand->second.x, s.target.y - hand->second.y, s.target.z - hand->second.z};
            const float far = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
            const float out = far > 1 ? 35 / far : 0;
            s.nozzle = {hand->second.x + to.x * out, hand->second.y + to.y * out, hand->second.z + to.z * out};
        }
    }
    for (auto it = monitors_.begin(); it != monitors_.end();) {
        if (it->second.seen) {
            it->second.seen = false;
            ++it;
        } else {
            it = monitors_.erase(it);
        }
    }
    jets_ = static_cast<std::uint32_t>(frame_.streams.size());
    charred_ = static_cast<std::uint32_t>(gated_.size());

    // The char patches for the shader: the most burnt ones if there are more than fit.
    std::vector<const Char*> patches;
    for (const auto& [id, c] : chars_) {
        if (c.amount > 0.01f) {
            patches.push_back(&c);
        }
    }
    const std::size_t shown = std::min<std::size_t>(patches.size(), render::kMaxCharSources);
    std::partial_sort(patches.begin(), patches.begin() + static_cast<std::ptrdiff_t>(shown), patches.end(),
                      [](const Char* a, const Char* b) { return a->amount * a->radius > b->amount * b->radius; });
    scene.lighting.char_count = static_cast<std::uint32_t>(shown);
    for (std::size_t i = 0; i < shown; ++i) {
        scene.lighting.char_sources[i] = {patches[i]->position, patches[i]->radius, patches[i]->amount, patches[i]->heat};
    }
}

namespace {

// Where an object is drawn, between two snapshots; nothing if it is gone or not to be seen.
std::optional<Mat4> drawn_at(sim::ObjectId id, const sim::Snapshot& previous, const sim::Snapshot& latest,
                             float alpha, const GameLink& link) {
    if (const sim::ObjectState* b = latest.find(id)) {
        if (b->flags & (sim::kHidden | sim::kUnplaced)) {
            return {};
        }
        Vec3 position = b->position;
        Mat3 rotation = b->rotation;
        if (const sim::ObjectState* a = previous.find(id); a && !(a->flags & sim::kHidden)) {
            sim::interpolate(*a, *b, alpha, position, rotation);
        }
        return render::affine(rotation, position);
    }
    const net::WorldObject* o = link.client().object(id);
    if (!o || o->moves || (o->flags & (sim::kHidden | sim::kUnplaced))) {
        return {};
    }
    return render::affine(o->rotation, o->position);
}

} // namespace

void SimFire::add_particles(const sim::Snapshot& previous, const sim::Snapshot& latest, float alpha,
                            const GameLink& link, const MapStream& stream) {
    frame_.authored.clear();
    for (const auto& [raw, object] : stream.particle_objects()) {
        const sim::ObjectId id{raw};
        const auto world = drawn_at(id, previous, latest, alpha, link);
        if (!world) {
            continue;
        }
        const auto change = std::ranges::lower_bound(latest.particle_switches, id, {}, &sim::ParticleSwitch::id);
        const bool own_on = change == latest.particle_switches.end() || change->id != id || change->on;
        const auto states = std::ranges::lower_bound(latest.child_states, id, {}, &sim::ChildStates::id);
        const bool switched = states != latest.child_states.end() && states->id == id;
        const auto* placed = stream.placed_object(raw);
        const int burnt = placed ? placed->burnt : 0;
        for (std::size_t i = 0; i < object.on.size(); ++i) {
            const PrototypeParticles& p = object.particles[i];
            bool on = object.on[i] && (p.child >= 0 || own_on);
            if (switched && p.child >= 0) {
                const auto child = static_cast<std::int32_t>(p.child);
                on = (on || std::ranges::find(states->on, child) != states->on.end()) &&
                     std::ranges::find(states->off, child) == states->off.end();
            }
            if (!on || !(p.burn_states & (1u << burnt))) {
                continue;
            }
            const Mat4 at = *world * p.transform;
            frame_.authored.push_back({raw * 16 + static_cast<std::uint32_t>(i), &p.effect,
                                       render::transform_point(at, {0, 0, 0}), std::atan2(at.m[1][0], at.m[0][0])});
        }
    }
    // Use the mod's emitters at the same interpolated position as the swimmer.
    // Hidden divers, carried patients and people who have come ashore no longer
    // have the swimming pose. A person in a coma or dead makes no splashes.
    static const std::string waves = "waves01";
    static const std::string splashes = "watersplashes01";
    for (const auto& person : latest.objects) {
        if (!(person.pose.bits & sim::kPoseSwimming) || (person.flags & (sim::kDead | sim::kDying))) continue;
        const auto at = drawn_at(person.id, previous, latest, alpha, link);
        if (!at) continue;
        const auto* effect = (person.pose.bits & sim::kPoseDiver) ? &waves : &splashes;
        frame_.authored.push_back({person.id.value * 16 + 15, effect, render::transform_point(*at, {}),
                                   std::atan2(at->m[1][0], at->m[0][0])});
    }
    // The stream keeps them in no order; particles are drawn in the same one every frame.
    std::ranges::sort(frame_.authored, {}, &model::FireFrame::Authored::source);
}

void SimFire::add_placed(const sim::Snapshot& previous, const sim::Snapshot& latest, float alpha,
                         const GameLink& link) {
    frame_.placed.clear();
    for (const sim::ScriptEffect& e : latest.effects) {
        Vec3 at = e.position;
        if (e.object) {
            Vec3 position;
            Mat3 rotation;
            if (const sim::ObjectState* b = latest.find(e.object)) {
                position = b->position;
                rotation = b->rotation;
                if (const sim::ObjectState* a = previous.find(e.object); a && !(a->flags & sim::kHidden)) {
                    sim::interpolate(*a, *b, alpha, position, rotation);
                }
            } else if (const net::WorldObject* o = link.client().object(e.object)) {
                position = o->position;
                rotation = o->rotation;
            } else {
                continue;
            }
            at = render::transform_point(render::affine(rotation, position), e.position);
        }
        frame_.placed.push_back({e.id, e.kind, at, e.color, e.tinted, e.size, e.strength});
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
