// Vehicle bodies (vehicle_body.hpp, docs/sim.md "Vehicle bodies"): launched vehicles drive straight
// ahead, the simulation hands them and what they are about to touch to rigid bodies, and takes them
// back once they stand. Bodies are walked in id order and nothing reads a wall clock: replays agree.
#include "vehicle_math.hpp"

#include <array>
#include <limits>
#include <utility>
#include <vector>

namespace oe::sim {
namespace {

constexpr int kLookaheadTicks = 2;    // of travel tested before each step of a launched vehicle
constexpr int kLookaheadSamples = 8;  // poses tested over that time, so nothing is jumped over
constexpr float kGroundNormal = 0.7f; // an unnamed contact steeper than this is the ground
constexpr float kGripSeconds = 0.3f;  // tyres hold from this on even before a contact
constexpr float kParkedMargin = 500;  // beyond the indexed reach of a vehicle, for its footprint

constexpr float kOnWheels = 0.6f;  // the up axis above this: the car is on its wheels
constexpr float kUnderDeck = 100;  // lower than a bridge deck by more than this: under the bridge
constexpr float kOffGround = 10;   // higher above the ground than this: no tyres touch it

Vec3 velocity_of(const Mover& m, float speed) {
    return {std::cos(m.heading) * speed, std::sin(m.heading) * speed, 0};
}

// A ground vehicle on the road: what a launched or rolling one can shove.
bool can_be_struck(const World& world, const Mover& m) {
    return m.ground_vehicle() && m.collides && !m.airborne && !m.loaded_on &&
           world.kind(m.slot) == ObjectKind::Vehicle &&
           !(world.flags(m.slot) & (kHidden | kUnplaced | kAirborne | kInVehicle | kInHouse));
}

// On its way by its own orders, also while it waits at a light; else it is parked.
bool on_its_way(const Mover& m) {
    return m.speed != 0 || std::ranges::any_of(m.actions, [](const Action& a) {
        using T = Action::Type;
        return a.type == T::Move || a.type == T::FollowPath || a.type == T::Flee || a.type == T::Fly ||
               a.type == T::MoveWithHose || a.type == T::ReturnToBase || a.type == T::DeleteOwner ||
               a.type == T::Pursue || a.type == T::Evade || a.type == T::MoveToPoint;
    });
}

// Whether two footprints, each given by time, overlap within `horizon` seconds.
template <class A, class B> bool about_to_touch(float horizon, const A& first, const B& second) {
    for (int k = 0; k <= kLookaheadSamples; ++k) {
        const float t = horizon * static_cast<float>(k) / kLookaheadSamples;
        const Obstacle a = first(t), b = second(t);
        if (a.z_min < b.z_max && b.z_min < a.z_max && overlaps(a, b)) {
            return true;
        }
    }
    return false;
}

// How far a point is from the sides of a body (its footprint; the height does not matter).
float off_the_sides(const VehicleBody& body, Vec3 local) {
    const float x = std::abs(local.x) - (body.half.x - body.crumple.x);
    const float y = std::abs(local.y) - (body.half.y - body.crumple.y);
    return x > 0 && y > 0 ? std::sqrt(x * x + y * y) : std::abs(std::max(x, y));
}

} // namespace

const VehicleBody* Simulation::find_vehicle_body(ObjectId id) const {
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    return it != bodies_.end() && it->id == id ? &*it : nullptr;
}

VehicleBody* Simulation::find_vehicle_body(ObjectId id) {
    return const_cast<VehicleBody*>(std::as_const(*this).find_vehicle_body(id));
}

bool Simulation::has_vehicle_body(ObjectId id) const {
    return find_vehicle_body(id) != nullptr;
}

bool Simulation::vehicle_body_moving(ObjectId id) const {
    const VehicleBody* body = find_vehicle_body(id);
    return body && body->state != VehicleBodyState::Registered;
}

bool Simulation::is_vehicle(ObjectId id) const {
    const Mover* m = world_.mover(id);
    return m && m->vehicle_like();
}

const char* Simulation::vehicle_refusal(ObjectId id, bool on_ground) const {
    const Mover* m = world_.mover(id);
    if (world_.slot(id) == World::kNoSlot) {
        return "no such object";
    }
    if (world_.kind(world_.slot(id)) != ObjectKind::Vehicle || !m) {
        return "not a vehicle";
    }
    if (m->params.mover_class == MoverClass::Airplane) {
        return "aircraft are not supported";
    }
    if (world_.flags(m->slot) & (kHidden | kUnplaced)) {
        return "the vehicle is hidden";
    }
    if (m->loaded_on) {
        return "the vehicle is loaded on another";
    }
    if (on_ground && (!m->ground_vehicle() || m->airborne || (world_.flags(m->slot) & kAirborne))) {
        return "the vehicle is not standing on the ground";
    }
    return nullptr;
}

VehicleBody Simulation::make_vehicle_body(const Mover& m, const cmd::SetVehicleBody& size) const {
    const VehicleBodyRules& r = body_rules_;
    const Obstacle box = footprint(world_, m, {}, 0);
    const float length = size.length > 0 ? std::clamp(size.length, 20.0f, 5000.0f) : box.half_length * 2;
    const float width = size.width > 0 ? std::clamp(size.width, 20.0f, 2000.0f) : box.half_width * 2;
    float height = 0;
    if (size.height > 0) {
        height = std::clamp(size.height, 10.0f, 2000.0f);
    } else {
        std::string key = world_.prototype(m.slot);
        for (char& ch : key) {
            ch = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
        // How far above the prototype's origin its collision shapes reach.
        if (const auto shapes = setup_.collision.find(key); shapes != setup_.collision.end()) {
            for (const model::CollisionShape& s : shapes->second) {
                const auto& t = s.rotation.m;
                const float up = s.type == model::CollisionShape::Type::Sphere
                                     ? s.half.x
                                     : std::abs(t[2][0]) * s.half.x + std::abs(t[2][1]) * s.half.y +
                                           std::abs(t[2][2]) * s.half.z;
                height = std::max(height, s.centre.z + up);
            }
        }
        if (!(height > 0)) {
            height = r.car_height * std::max(1.0f, width / r.car_width);
        }
        height = std::clamp(height, r.min_height, r.max_height);
    }
    VehicleBody body;
    body.id = m.id;
    body.half = {length * 0.5f, width * 0.5f, height * 0.5f};
    const float density = r.car_mass / (r.car_length * r.car_width * r.car_height);
    body.mass = size.mass > 0 ? std::clamp(size.mass, 1.0f, 1000000.0f)
                              : std::clamp(length * width * height * density, r.min_mass, r.max_mass);
    body.centre_height = size.centre_height > 0 ? std::min(size.centre_height, height)
                                                : height * (r.car_centre_height / r.car_height);
    body.crumple = {std::clamp(size.crumple_ends, 0.0f, std::min(r.max_crumple, 0.5f * body.half.x)),
                    std::clamp(size.crumple_sides, 0.0f, std::min(r.max_crumple, 0.5f * body.half.y))};
    body.grip_along = r.grip_along;
    body.grip_across = r.grip_across;
    return body;
}

VehicleBody& Simulation::register_vehicle_body(ObjectId id) {
    if (VehicleBody* body = find_vehicle_body(id)) {
        return *body;
    }
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    return *bodies_.insert(it, make_vehicle_body(*world_.mover(id), cmd::SetVehicleBody{id}));
}

Vec3 Simulation::vehicle_size(ObjectId id) const {
    if (const VehicleBody* body = find_vehicle_body(id)) {
        return body->half * 2.0f;
    }
    const Mover* m = world_.mover(id);
    if (!m || world_.slot(id) == World::kNoSlot || world_.kind(m->slot) != ObjectKind::Vehicle) {
        return {};
    }
    return make_vehicle_body(*m, cmd::SetVehicleBody{id}).half * 2.0f;
}

const char* Simulation::set_vehicle_body(const cmd::SetVehicleBody& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    for (const float v : {c.length, c.width, c.height, c.mass, c.centre_height, c.crumple_ends, c.crumple_sides}) {
        if (!std::isfinite(v)) {
            return "bad vehicle body";
        }
    }
    if (vehicle_body_moving(c.object)) {
        return "the vehicle is moving";
    }
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{c.object}});
    Mover& m = *world_.mover(c.object);
    m.speed = 0;
    VehicleBody body = make_vehicle_body(m, c);
    if (VehicleBody* old = find_vehicle_body(c.object)) {
        body.grip_along = old->grip_along;
        body.grip_across = old->grip_across;
        *old = std::move(body);
    } else {
        const auto it = std::ranges::lower_bound(bodies_, c.object, {}, &VehicleBody::id);
        bodies_.insert(it, std::move(body));
    }
    return nullptr;
}

const char* Simulation::launch_vehicle(const cmd::LaunchVehicle& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    if (!std::isfinite(c.speed) || c.speed < 0 || c.speed > body_rules_.max_speed) {
        return "bad speed";
    }
    if (const VehicleBody* body = find_vehicle_body(c.object); body && body->state == VehicleBodyState::Dynamic) {
        return "the vehicle is still rolling";
    }
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{c.object}});
    Mover& m = *world_.mover(c.object);
    m.speed = c.speed;
    m.slide = 0;
    add_bridge_decks();
    VehicleBody& body = register_vehicle_body(c.object);
    body.state = VehicleBodyState::Launched;
    body.speed = c.speed;
    body.seconds = 0;
    return nullptr;
}

const char* Simulation::set_vehicle_grip(const cmd::SetVehicleGrip& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    if (!std::isfinite(c.along) || !std::isfinite(c.across) || c.along < 0 || c.across < 0) {
        return "bad grip";
    }
    VehicleBody& body = register_vehicle_body(c.object);
    body.grip_along = std::min(c.along, body_rules_.max_grip);
    body.grip_across = std::min(c.across, body_rules_.max_grip);
    return nullptr;
}

std::pair<float, float> Simulation::vehicle_grip(ObjectId vehicle) const {
    const VehicleBody* body = find_vehicle_body(vehicle);
    return body ? std::pair{body->grip_along, body->grip_across} : std::pair{0.0f, 0.0f};
}

void Simulation::release_vehicle_body(ObjectId id) {
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    if (it == bodies_.end() || it->id != id) {
        return;
    }
    if (it->state != VehicleBodyState::Registered) {
        if (Mover* m = world_.mover(id)) {
            m->speed = 0;
        }
    }
    if (it->state == VehicleBodyState::Dynamic) {
        physics_.set(world_, terrain_, id, PhysicsValue::Enabled, 0, {});
    }
    for (const std::uint32_t index : it->scenery) {
        const auto box = scenery_.find(index);
        if (box != scenery_.end() && --box->second.users == 0) {
            physics_.remove_static_boxes(box->second.handle);
            scenery_.erase(box);
        }
    }
    bodies_.erase(it);
}

void Simulation::make_body_dynamic(VehicleBody& body, Vec3 velocity) {
    add_bridge_decks();
    body.driving = body.state == VehicleBodyState::Registered && on_its_way(*world_.mover(body.id));
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{body.id}});
    world_.mover(body.id)->speed = 0;
    physics_.set(world_, terrain_, body.id, PhysicsValue::Enabled, 1, {});
    physics_.set_shape(world_, terrain_, body.id,
                       BodyShape{{body.half.x - body.crumple.x, body.half.y - body.crumple.y, body.half.z}, body.mass, body.centre_height});
    physics_.set(world_, terrain_, body.id, PhysicsValue::Friction, body_rules_.friction, {});
    physics_.set(world_, terrain_, body.id, PhysicsValue::Simulating, 1, {});
    // Also for a body a script had already made dynamic.
    physics_.set(world_, terrain_, body.id, PhysicsValue::Velocity, 0, velocity);
    body.state = VehicleBodyState::Dynamic;
    body.seconds = 0;
    body.still = 0;
    body.hit = false;
}

void Simulation::drop_bridge_decks() {
    if (bridge_decks_ && bridge_decks_->handle != 0) {
        physics_.remove_static_boxes(bridge_decks_->handle);
    }
    bridge_decks_.reset();
}

bool Simulation::deck_square(const BridgeDecks& decks, std::int64_t c, std::int64_t r) const {
    const std::int64_t w = grid_.width(), h = grid_.height();
    if (c < 0 || r < 0 || c + 1 >= w || r + 1 >= h) {
        return false;
    }
    const auto a = static_cast<std::size_t>(r * w + c), up = a + static_cast<std::size_t>(w);
    const std::array<std::size_t, 4> corners{a, a + 1, up + 1, up};
    float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
    bool raised = false;
    for (const std::size_t k : corners) {
        if (std::isnan(decks.top[k])) {
            return false;
        }
        raised = raised || decks.raised[k];
        low = std::min(low, decks.top[k]);
        high = std::max(high, decks.top[k]);
    }
    return raised && high - low <= grid_.cell_size(); // steeper: a street that passes beside or below
}

std::optional<float> Simulation::bridge_deck_at(float x, float y) const {
    if (!bridge_decks_ || bridge_decks_->handle == 0) {
        return std::nullopt;
    }
    const float fx = (x - grid_.origin().x) / grid_.cell_size() - 0.5f;
    const float fy = (y - grid_.origin().y) / grid_.cell_size() - 0.5f;
    if (!(fx >= 0 && fy >= 0 && fx < static_cast<float>(grid_.width()) && fy < static_cast<float>(grid_.height()))) {
        return std::nullopt;
    }
    const auto c = static_cast<std::int64_t>(fx), r = static_cast<std::int64_t>(fy);
    if (!deck_square(*bridge_decks_, c, r)) {
        return std::nullopt;
    }
    const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
    const auto a = static_cast<std::size_t>(r * std::int64_t{grid_.width()} + c), up = a + grid_.width();
    const std::vector<float>& top = bridge_decks_->top;
    return (top[a] * (1 - u) + top[a + 1] * u) * (1 - v) + (top[up] * (1 - u) + top[up + 1] * u) * v;
}

float Simulation::body_ground(Vec3 at) const {
    const float ground = bridge_deck_at(at.x, at.y).value_or(ground_height(at.x, at.y));
    return ground - at.z > kUnderDeck ? terrain_height(at.x, at.y) : ground;
}

// The physics' ground is the bare terrain. Where a street runs above it, its deck becomes a surface
// between the centres of the grid's cells, one cell wider than the street, with a rail along every
// edge that has a drop beside it. Maps draw some streets a little under the bridge one sees and the
// paths of the traffic on it: the deck is as high as the nearest path.
void Simulation::add_bridge_decks() {
    if (bridge_decks_) {
        return;
    }
    BridgeDecks& decks = bridge_decks_.emplace();
    const std::uint32_t w = grid_.width(), h = grid_.height();
    if (grid_.empty() || w < 2 || h < 2 || terrain_.width < 2) {
        return;
    }
    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    constexpr float kNo = std::numeric_limits<float>::quiet_NaN();
    std::vector<float>& top = decks.top;
    top.assign(std::size_t{w} * h, kNo);
    decks.raised.assign(top.size(), false);
    std::vector<std::uint32_t> raised;
    for (std::uint32_t cell = 0; cell < w * h; ++cell) {
        const Vec3 at = grid_.cell_center(cell);
        if (!grid_.deck_height(at.x, at.y)) {
            continue;
        }
        top[cell] = ground_height(at.x, at.y);
        if (top[cell] > terrain_height(at.x, at.y) + 1) {
            raised.push_back(cell);
            decks.raised[cell] = true;
        }
    }
    if (raised.empty()) {
        return;
    }
    constexpr float kPathAbove = 40; // units: a path higher than this over the street is another road
    std::vector<float> lift(top.size(), kNo);
    std::vector<std::uint32_t> spread;
    for (const MapPath& path : paths_) {
        for (std::size_t i = 0; i + 1 < path.points.size(); ++i) {
            const Vec3 a = path.points[i], b = path.points[i + 1];
            const float length = distance_xy(a, b);
            if (!(length < 100000)) {
                continue;
            }
            const int steps = 1 + static_cast<int>(length / (grid_.cell_size() * 0.5f));
            for (int k = 0; k <= steps; ++k) {
                const Vec3 p = a + (b - a) * (static_cast<float>(k) / static_cast<float>(steps));
                const auto cell = grid_.cell_at(p.x, p.y);
                if (!cell || !decks.raised[*cell]) {
                    continue;
                }
                const float above = p.z - top[*cell];
                if (above < 0 || above > kPathAbove) {
                    continue;
                }
                if (std::isnan(lift[*cell])) {
                    spread.push_back(*cell);
                    lift[*cell] = above;
                } else {
                    lift[*cell] = std::max(lift[*cell], above);
                }
            }
        }
    }
    // One cell more on every side: pavements are often outside the street.
    std::vector<std::pair<std::uint32_t, float>> beside;
    const auto around = [&](std::uint32_t cell, const auto& fn) {
        const std::uint32_t c = cell % w, r = cell / w;
        for (std::uint32_t y = r > 0 ? r - 1 : 0; y <= std::min(r + 1, h - 1); ++y) {
            for (std::uint32_t x = c > 0 ? c - 1 : 0; x <= std::min(c + 1, w - 1); ++x) {
                fn(y * w + x);
            }
        }
    };
    for (std::size_t i = 0; i < spread.size(); ++i) { // from the paths over the rest of the deck
        const float above = lift[spread[i]];
        around(spread[i], [&](std::uint32_t n) {
            if (decks.raised[n] && std::isnan(lift[n])) {
                lift[n] = above;
                spread.push_back(n);
            }
        });
    }
    for (const std::uint32_t cell : spread) {
        top[cell] += lift[cell];
    }
    // Streets are drawn with holes, often between a bridge and its bank: where the same height goes on
    // behind a short one, so does the deck.
    constexpr int kHole = 4; // cells
    std::vector<std::pair<std::uint32_t, float>> filled;
    for (const std::uint32_t cell : raised) {
        const auto c = static_cast<std::int64_t>(cell % w), r = static_cast<std::int64_t>(cell / w);
        for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
            for (int n = 1; n <= kHole + 1; ++n) {
                const std::int64_t x = c + dx * n, y = r + dy * n;
                if (x < 0 || y < 0 || x >= w || y >= h) {
                    break;
                }
                const auto far = static_cast<std::uint32_t>(y * w + x);
                const Vec3 at = grid_.cell_center(far);
                const float ground = std::isnan(top[far]) ? terrain_height(at.x, at.y) : top[far];
                if (std::abs(ground - top[cell]) < body_rules_.rail_drop) {
                    for (int k = 1; k < n; ++k) {
                        const float share = static_cast<float>(k) / static_cast<float>(n);
                        filled.emplace_back(static_cast<std::uint32_t>((r + dy * k) * w + c + dx * k),
                                            top[cell] + (ground - top[cell]) * share);
                    }
                    break;
                }
                if (!std::isnan(top[far])) {
                    break; // a street far above or below
                }
            }
        }
    }
    for (const auto& [cell, z] : filled) {
        if (std::isnan(top[cell])) {
            raised.push_back(cell);
        }
        top[cell] = std::isnan(top[cell]) ? z : std::max(top[cell], z);
        decks.raised[cell] = true;
    }
    for (const std::uint32_t cell : raised) {
        around(cell, [&](std::uint32_t n) {
            const Vec3 at = grid_.cell_center(n);
            if (std::isnan(top[n])) {
                beside.emplace_back(n, std::max(top[cell], terrain_height(at.x, at.y)));
            }
        });
    }
    for (const auto& [cell, z] : beside) {
        top[cell] = std::isnan(top[cell]) ? z : std::max(top[cell], z);
        const Vec3 at = grid_.cell_center(cell);
        decks.raised[cell] = top[cell] > terrain_height(at.x, at.y) + 1; // reaches on to the bank
    }
    std::vector<Vec3> points;
    std::vector<std::uint32_t> triangles, index(top.size(), kNone);
    const auto point = [&](std::uint32_t cell) {
        if (index[cell] == kNone) {
            Vec3 p = grid_.cell_center(cell);
            p.z = top[cell];
            index[cell] = static_cast<std::uint32_t>(points.size());
            points.push_back(p);
        }
        return index[cell];
    };
    const auto solid = [&](std::int64_t c, std::int64_t r) { return deck_square(decks, c, r); };
    // From `a` to `b` with the deck on the left; solid from the deck's side.
    const auto rail = [&](std::uint32_t a, std::uint32_t b) {
        const Vec3 pa = grid_.cell_center(a), pb = grid_.cell_center(b);
        if (top[a] - terrain_height(pa.x, pa.y) < body_rules_.rail_drop ||
            top[b] - terrain_height(pb.x, pb.y) < body_rules_.rail_drop) {
            return;
        }
        // The end of the bridge is no edge: there the bank or the street goes on, one cell further out.
        const float x = (pa.x + pb.x) * 0.5f + (pb.y - pa.y), y = (pa.y + pb.y) * 0.5f - (pb.x - pa.x);
        if (std::min(top[a], top[b]) - ground_height(x, y) < body_rules_.rail_drop) {
            return;
        }
        const std::uint32_t low_a = point(a), low_b = point(b);
        const auto high = static_cast<std::uint32_t>(points.size());
        points.push_back({pa.x, pa.y, top[a] + body_rules_.rail_height});
        points.push_back({pb.x, pb.y, top[b] + body_rules_.rail_height});
        triangles.insert(triangles.end(), {low_b, low_a, high, low_b, high, high + 1});
    };
    for (std::uint32_t r = 0; r + 1 < h; ++r) {
        for (std::uint32_t c = 0; c + 1 < w; ++c) {
            if (!solid(c, r)) {
                continue;
            }
            const std::uint32_t a = r * w + c, b = a + 1, d = a + w, e = d + 1;
            const std::uint32_t pa = point(a), pb = point(b), pd = point(d), pe = point(e);
            triangles.insert(triangles.end(), {pa, pb, pe, pa, pe, pd});
            if (!solid(c, std::int64_t{r} - 1)) rail(a, b);
            if (!solid(std::int64_t{c} + 1, r)) rail(b, e);
            if (!solid(c, std::int64_t{r} + 1)) rail(e, d);
            if (!solid(std::int64_t{c} - 1, r)) rail(d, a);
        }
    }
    decks.handle = physics_.add_static_mesh(points, triangles);
}

// Makes the scenery around a new body solid. A box is shared by all bodies near it and removed
// with the last of them.
void Simulation::add_body_scenery(VehicleBody& body) {
    const Vec3 at = world_.position(world_.slot(body.id));
    std::vector<const Obstacle*> near;
    static_obstacles_.near(at.x, at.y, body_rules_.scenery_radius, [&](const Obstacle& o) { near.push_back(&o); });
    std::ranges::sort(near); // one vector's elements: the order they were added in
    near.erase(std::unique(near.begin(), near.end()), near.end());
    for (const Obstacle* o : near) {
        const float half_height = (o->z_max - o->z_min) * 0.5f;
        if (!(half_height > 0) || is_vehicle(o->id)) {
            continue;
        }
        // Not where a body already stands: it would be thrown out of the box.
        const bool inside = std::ranges::any_of(bodies_, [&](const VehicleBody& b) {
            if (b.state != VehicleBodyState::Dynamic) {
                return false;
            }
            const Mover& m = *world_.mover(b.id);
            return overlaps(*o, footprint(world_, m, world_.position(m.slot), b.half.z * 2));
        });
        if (inside) {
            continue;
        }
        const auto index = static_cast<std::uint32_t>(o - static_obstacles_.items().data());
        auto box = scenery_.find(index);
        if (box == scenery_.end()) {
            const std::array<StaticBox, 1> solid{StaticBox{{o->x, o->y, o->z_min + half_height},
                                                           {o->half_length, o->half_width, half_height},
                                                           o->heading}};
            const std::uint32_t handle = physics_.add_static_boxes(solid);
            if (handle == 0) {
                continue;
            }
            box = scenery_.emplace(index, SceneryBox{handle, 0}).first;
        }
        ++box->second.users;
        body.scenery.push_back(index);
    }
}

// Each wheel pushes against the way it moves over the ground, more across than along, up to what the
// tyre holds. A car that comes out of a hit sideways therefore scrubs off its speed at once and
// turns, where a box with friction glides on the same in every direction.
void Simulation::apply_grip(const VehicleBody& body) {
    const Mover* m = world_.mover(body.id);
    Vec3 velocity{}, spin{};
    if (!m || !physics_.linear_velocity(body.id, velocity) || !physics_.angular_velocity(body.id, spin)) {
        return;
    }
    const Vec3 at = world_.position(m->slot);
    const Mat3 rotation = world_.rotation(m->slot);
    const bool upright = rotation.m[2][2] > kOnWheels;
    physics_.set(world_, terrain_, body.id, PhysicsValue::Friction,
                 upright ? body_rules_.friction : body_rules_.roof_friction, {});
    if (!upright || at.z - body_ground(at) > kOffGround ||
        (body.grip_along <= 0 && body.grip_across <= 0)) {
        return;
    }
    const float heading = heading_of(rotation);
    const Vec3 ahead{std::cos(heading), std::sin(heading), 0}, left{-ahead.y, ahead.x, 0};
    // Four wheels stop a turn harder than their share of the mass says: less than all of it a tick.
    constexpr float kShare = 0.6f;
    for (const float x : {-0.34f, 0.34f}) {
        for (const float y : {-0.4f, 0.4f}) {
            const Vec3 arm = ahead * (2 * x * body.half.x) + left * (2 * y * body.half.y);
            const Vec3 v{velocity.x - spin.z * arm.y, velocity.y + spin.z * arm.x, 0};
            float along = body.grip_along > 0 ? (v.x * ahead.x + v.y * ahead.y) * kShare : 0.0f;
            float across = body.grip_across > 0 ? (v.x * left.x + v.y * left.y) * kShare : 0.0f;
            const float share_a = body.grip_along > 0 ? along / (body.grip_along * dt_) : 0.0f;
            const float share_c = body.grip_across > 0 ? across / (body.grip_across * dt_) : 0.0f;
            const float used = std::sqrt(share_a * share_a + share_c * share_c);
            if (used > 1) {
                along /= used;
                across /= used;
            }
            // At the height of the centre of mass: the box has no springs to lean on.
            const Vec3 point = at + arm + Vec3{0, 0, body.centre_height};
            physics_.apply_force(world_, body.id, (ahead * along + left * across) * (-body.mass / 4), point,
                                 true);
        }
    }
}

// Whoever is trapped is where the vehicle is, so that removing it leaves them there.
void Simulation::carry_enclosed() {
    for (const VehicleBody& body : bodies_) {
        const Mover* v = body.state != VehicleBodyState::Registered ? world_.mover(body.id) : nullptr;
        if (v && v->enclosed_person) {
            if (const Mover* p = world_.mover(v->enclosed_person)) {
                world_.set_position(p->slot, world_.position(v->slot));
            }
        }
    }
}

// Vehicles are solid even without a body: those a launched or rolling one is about to touch get the
// default one, and are handed over with it. The bodywork of a struck one gives way where it is struck
// as far as that of the other, less if they meet more slowly than that one was sent off.
template <class Motion> void Simulation::register_struck_ahead(float horizon, const Motion& motion) {
    std::vector<ObjectId> near;
    for (const VehicleBody& body : bodies_) {
        if (body.state == VehicleBodyState::Registered) {
            continue;
        }
        const Vec3 at = world_.position(world_.slot(body.id));
        const float far = length_xy(body.half) + length_xy(motion(body)) * horizon +
                          world_.spatial().max_reach(SpatialGroup::Vehicle) + kParkedMargin;
        world_.spatial().for_box(SpatialGroup::Vehicle, at.x - far, at.y - far, at.x + far, at.y + far,
                                 [&](const SpatialIndex::Entry& e) {
                                     if (std::abs(e.x - at.x) <= far && std::abs(e.y - at.y) <= far) {
                                         near.push_back(world_.id(e.slot));
                                     }
                                 });
    }
    std::ranges::sort(near);
    near.erase(std::unique(near.begin(), near.end()), near.end());
    std::vector<VehicleBody> struck;
    for (const ObjectId id : near) {
        const Mover* m = world_.mover(id);
        if (!m || has_vehicle_body(id) || !can_be_struck(world_, *m)) {
            continue;
        }
        VehicleBody met = make_vehicle_body(*m, cmd::SetVehicleBody{id});
        const bool driving = on_its_way(*m);
        const Vec3 at = world_.position(m->slot), own = velocity_of(*m, m->speed);
        const auto by = std::ranges::find_if(bodies_, [&](const VehicleBody& body) {
            if (body.state == VehicleBodyState::Registered) {
                return false;
            }
            const Mover& other = *world_.mover(body.id);
            const Vec3 from = world_.position(other.slot), velocity = motion(body);
            const auto theirs = [&](float t) {
                return footprint(world_, other, from + velocity * t, body.half.z * 2);
            };
            const auto its = [&](float t) { return footprint(world_, *m, at + own * t, met.half.z * 2); };
            // Traffic that is touched gently drives on; nor is it torn out of a car set down on it.
            if (driving && (length_xy(velocity - own) < body_rules_.struck_speed || about_to_touch(0, theirs, its))) {
                return false;
            }
            return about_to_touch(horizon, theirs, its);
        });
        if (by == bodies_.end()) {
            continue;
        }
        met.speed = length_xy(motion(*by) - own);
        const float share = by->speed > 0 ? std::min(1.0f, met.speed / by->speed) : 1.0f;
        const float give = std::max(by->crumple.x, by->crumple.y) * share;
        const Vec3 side = to_local(world_.rotation(m->slot), world_.position(world_.slot(by->id)) - at);
        if (std::abs(side.x) * met.half.y > std::abs(side.y) * met.half.x) {
            met.crumple.x = std::min(give, 0.5f * met.half.x);
        } else {
            met.crumple.y = std::min(give, 0.5f * met.half.y);
        }
        struck.push_back(std::move(met));
    }
    for (VehicleBody& body : struck) {
        const auto it = std::ranges::lower_bound(bodies_, body.id, {}, &VehicleBody::id);
        bodies_.insert(it, std::move(body));
    }
}

void Simulation::update_vehicle_bodies() {
    std::erase_if(dents_, [&](const VehicleDents& d) { return world_.slot(d.id) == World::kNoSlot; });
    // Removed, hidden or loaded vehicles are let go; launched ones that met nothing too.
    std::vector<ObjectId> gone, expired;
    for (const VehicleBody& body : bodies_) {
        const Mover* m = world_.mover(body.id);
        if (!m || world_.slot(body.id) == World::kNoSlot || (world_.flags(m->slot) & (kHidden | kUnplaced)) ||
            m->loaded_on) {
            gone.push_back(body.id);
        } else if (body.state == VehicleBodyState::Launched && body.seconds >= body_rules_.launch_timeout) {
            expired.push_back(body.id);
        }
    }
    for (const ObjectId id : gone) {
        release_vehicle_body(id);
    }
    for (const ObjectId id : expired) {
        release_vehicle_body(id);
        events_.push_back(event::VehicleAtRest{id, false, false});
    }
    if (std::ranges::none_of(bodies_, [](const VehicleBody& b) { return b.state != VehicleBodyState::Registered; })) {
        return;
    }
    // Whatever ordered the moving ones since the last tick is dropped: they are not anybody's to drive.
    for (const VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Registered && !world_.mover(body.id)->actions.empty()) {
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{body.id}});
        }
    }

    const float horizon = dt_ * kLookaheadTicks;
    const auto motion = [&](const VehicleBody& body) {
        const Mover& m = *world_.mover(body.id);
        if (body.state != VehicleBodyState::Dynamic) {
            return velocity_of(m, body.state == VehicleBodyState::Launched ? body.speed : m.speed);
        }
        Vec3 v{};
        physics_.linear_velocity(body.id, v);
        return v;
    };
    register_struck_ahead(horizon, motion);

    // Who is about to touch what, from where everybody is now.
    const std::size_t count = bodies_.size();
    std::vector<Vec3> at(count), velocity(count);
    for (std::size_t i = 0; i < count; ++i) {
        const VehicleBody& body = bodies_[i];
        at[i] = world_.position(world_.slot(body.id));
        velocity[i] = motion(body);
    }
    const auto box_of = [&](std::size_t i, float t) {
        const VehicleBody& body = bodies_[i];
        return footprint(world_, *world_.mover(body.id), at[i] + velocity[i] * t, body.half.z * 2);
    };
    const auto reach = [&](std::size_t i) {
        return length_xy(bodies_[i].half) + length_xy(velocity[i]) * horizon;
    };
    std::vector<bool> wake(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (bodies_[i].state == VehicleBodyState::Registered) {
            continue;
        }
        for (std::size_t j = 0; j < count; ++j) {
            const bool both_dynamic = bodies_[i].state == VehicleBodyState::Dynamic &&
                                      bodies_[j].state == VehicleBodyState::Dynamic;
            if (i == j || both_dynamic || distance_xy(at[i], at[j]) > reach(i) + reach(j)) {
                continue;
            }
            if (about_to_touch(horizon, [&](float t) { return box_of(i, t); },
                               [&](float t) { return box_of(j, t); })) {
                wake[i] = wake[i] || bodies_[i].state != VehicleBodyState::Dynamic;
                wake[j] = wake[j] || bodies_[j].state != VehicleBodyState::Dynamic;
            }
        }
        if (bodies_[i].state != VehicleBodyState::Launched || wake[i]) {
            continue;
        }
        // A wall or anything else higher than a kerb that it is about to run into.
        const Obstacle now = box_of(i, 0);
        static_obstacles_.near(at[i].x, at[i].y, reach(i), [&](const Obstacle& o) {
            if (wake[i] || is_vehicle(o.id) || overlaps(o, now)) {
                return;
            }
            for (int k = 1; k <= kLookaheadSamples && !wake[i]; ++k) {
                const Obstacle box = box_of(i, horizon * static_cast<float>(k) / kLookaheadSamples);
                wake[i] = o.z_max > box.z_min + body_rules_.kerb && o.z_min < box.z_max && overlaps(box, o);
            }
        });
    }

    // Hand over to the bodies where they stand, with the speeds they have.
    std::vector<std::size_t> woken;
    for (std::size_t i = 0; i < count; ++i) {
        if (wake[i]) {
            make_body_dynamic(bodies_[i], velocity[i]);
            woken.push_back(i);
        }
    }
    for (const std::size_t i : woken) {
        add_body_scenery(bodies_[i]);
    }
    for (std::size_t i = 0; i < count; ++i) {
        VehicleBody& body = bodies_[i];
        if (body.state == VehicleBodyState::Launched) {
            Mover& m = *world_.mover(body.id);
            m.speed = body.speed;
            if (m.speed != 0) {
                const Vec3 to = at[i] + velocity_of(m, m.speed) * dt_;
                const Vec3 ahead = velocity_of(m, body.half.x);
                const float ground = body_ground(to);
                // The wheels find the height by themselves, but neither the deck nor what is under it.
                float road = std::numeric_limits<float>::quiet_NaN(), slope = 0;
                if (bridge_deck_at(to.x, to.y) || ground_height(to.x, to.y) - ground > kUnderDeck) {
                    road = ground;
                    slope = (body_ground(to + ahead) - ground) / body.half.x;
                }
                set_on_ground(m, to, m.heading, road, slope);
            }
            body.seconds += dt_;
        } else if (body.state == VehicleBodyState::Dynamic) {
            // Not before the blow: nobody brakes in the last moment, and a gentle bump must happen.
            if (body.hit || body.seconds > kGripSeconds) {
                apply_grip(body);
            }
            Vec3 v{};
            physics_.linear_velocity(body.id, v);
            body.velocity_before = v;
            const std::uint32_t slot = world_.slot(body.id);
            body.position_before = world_.position(slot);
            body.rotation_before = world_.rotation(slot);
        }
    }
    carry_enclosed();
}

// Where `impact` struck the body. The contact lies somewhere within the tick, in which a fast car
// goes a quarter of its length: the moment is the one at which the point touches the bodies.
void Simulation::report_impact(const VehicleBody& body, const Impact& impact, float delta_v) {
    const ObjectId other = impact.a == body.id ? impact.b : impact.a;
    const VehicleBody* partner = other ? find_vehicle_body(other) : nullptr;
    const auto touching = [&](const VehicleBody& b, float t) {
        return to_local(b.rotation_before, impact.point - (b.position_before + b.velocity_before * (dt_ * t)));
    };
    constexpr int kMoments = 10;
    float best = std::numeric_limits<float>::max(), when = 0;
    for (int k = 0; k <= kMoments; ++k) {
        const float t = static_cast<float>(k) / kMoments;
        const float off = off_the_sides(body, touching(body, t)) +
                          (partner ? off_the_sides(*partner, touching(*partner, t)) : 0.0f);
        if (off < best) {
            best = off;
            when = t;
        }
    }
    Vec3 point = touching(body, when);
    const Vec3 in = to_local(body.rotation_before, impact.a == body.id ? impact.normal * -1.0f : impact.normal);
    const float level = length_xy(in);
    Vec3 direction{};
    if (level > 0.1f) { // else from above or below
        direction = {in.x / level, in.y / level, 0};
        point = snap_to_side(point, direction, body.half);
    }
    const std::uint32_t slot = world_.slot(body.id);
    const Mat3 rotation = world_.rotation(slot);
    events_.push_back(event::VehicleImpact{body.id, other, world_.position(slot) + to_world(rotation, point),
                                           to_world(rotation, direction), delta_v, body.driving});
}

void Simulation::take_vehicle_impacts() {
    if (bodies_.empty()) {
        return;
    }
    for (VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Dynamic) {
            continue;
        }
        Mover& m = *world_.mover(body.id);
        // The body moved it: the driving code only hears where it points.
        m.heading = heading_of(world_.rotation(m.slot));
        m.speed = 0;
        Vec3 velocity{};
        physics_.linear_velocity(body.id, velocity);
        body.still = magnitude(velocity) < body_rules_.still_speed ? body.still + dt_ : 0;
        body.seconds += dt_;
        const float delta_v = magnitude(velocity - body.velocity_before);
        for (const Impact& impact : physics_events_.impacts) {
            if (impact.a != body.id && impact.b != body.id) {
                continue;
            }
            const ObjectId other = impact.a == body.id ? impact.b : impact.a;
            if (other) {
                const VehicleBody* partner = find_vehicle_body(other);
                if (!partner || partner->state != VehicleBodyState::Dynamic) {
                    continue;
                }
            } else if (std::abs(impact.normal.z) > kGroundNormal) {
                continue;
            }
            body.hit = true;
            if (delta_v >= body_rules_.impact_delta_v) {
                report_impact(body, impact, delta_v);
            }
        }
    }
    carry_enclosed();

    // Bodies close together are let go together.
    std::vector<event::VehicleAtRest> done;
    for (const VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Dynamic) {
            continue;
        }
        if (body.seconds >= body_rules_.dynamic_timeout) {
            done.push_back({body.id, false, body.driving});
            continue;
        }
        const Vec3 here = world_.position(world_.slot(body.id));
        const bool all_stand = std::ranges::all_of(bodies_, [&](const VehicleBody& b) {
            return b.state != VehicleBodyState::Dynamic || b.still >= body_rules_.still_seconds ||
                   distance_xy(here, world_.position(world_.slot(b.id))) > body_rules_.together;
        });
        if (all_stand) {
            done.push_back({body.id, true, body.driving});
        }
    }
    for (const event::VehicleAtRest& rest : done) {
        release_vehicle_body(rest.vehicle);
        events_.push_back(rest);
    }
}

bool Simulation::apply_vehicle(const CommandMessage& msg) {
    using VehicleCommands =
        CommandSet<cmd::SetVehicleBody, cmd::LaunchVehicle, cmd::SetVehicleGrip, cmd::SetVehicleHandling,
                   cmd::ReleaseVehicleBody,
                   cmd::DentVehicle, cmd::RepairVehicle, cmd::ThrowDebris, cmd::FreeEnclosedPerson>;
    return VehicleCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!VehicleCommands::contains<T>) {
                return false;
            } else {
                const char* why = nullptr;
                if (msg.issuer != kSystemPlayer) {
                    why = "only the game may do this";
                } else if constexpr (std::is_same_v<T, cmd::SetVehicleBody>) {
                    why = set_vehicle_body(c);
                } else if constexpr (std::is_same_v<T, cmd::LaunchVehicle>) {
                    why = launch_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::SetVehicleGrip>) {
                    why = set_vehicle_grip(c);
                } else if constexpr (std::is_same_v<T, cmd::SetVehicleHandling>) {
                    why = set_vehicle_handling(c);
                } else if constexpr (std::is_same_v<T, cmd::ReleaseVehicleBody>) {
                    why = vehicle_refusal(c.object, true);
                    if (!why && !has_vehicle_body(c.object)) {
                        why = "the vehicle has no body";
                    }
                    if (!why) {
                        release_vehicle_body(c.object);
                    }
                } else if constexpr (std::is_same_v<T, cmd::DentVehicle>) {
                    why = dent_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::RepairVehicle>) {
                    why = repair_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::ThrowDebris>) {
                    why = throw_debris(c);
                } else {
                    why = free_enclosed_person(c);
                }
                if (why) {
                    rejection_ = why;
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), why});
                }
                return true;
            }
        },
        msg.command, false);
}

} // namespace oe::sim
