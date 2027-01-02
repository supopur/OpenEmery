// Equipment and hoses: what people hold, what vehicles carry, hoses from hydrants and
// vehicle connectors to the people holding them (docs/sim.md, "Equipment and hoses").
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {
namespace {

// How close (world units) a person must be to what it takes equipment from or connects a
// hose to, beyond the object's own size.
constexpr float kHandReach = 250;
constexpr std::uint8_t kScriptedPickup = 1; // GetEquipment action mode
constexpr float kPadPickupPatience = 5; // seconds out of reach
constexpr float kPadPickupReach = 70; // measured from the two footprints
// From a vehicle's connector a hose drops to the ground this far beside the body.
constexpr float kHoseDrop = 40;
// A change of height worth its own point (stairs).
constexpr float kHoseStepHeight = 25;

Vec3 rotate_z(float heading, Vec3 v) {
    const float c = std::cos(heading), s = std::sin(heading);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

} // namespace

// --- Queries ------------------------------------------------------------------------

std::uint32_t Simulation::equipment(ObjectId person) const {
    const Mover* m = world_.mover(person);
    if (!m) return 0;
    // Keep ownership while the equipment is on the ground, including if the order is interrupted.
    if (!m->actions.empty() && m->actions.front().type == Action::Type::Order) {
        const auto& a = m->actions.front();
        const auto kind = static_cast<OrderKind>(a.mode);
        if (m->equipment == model::kEquipThwCase && kind == OrderKind::Repair &&
            a.phase >= 2 && a.phase <= 4) return 0;
        if (m->equipment == model::kEquipLaptop && kind == OrderKind::ScoutHouse && a.phase >= 2) return 0;
    }
    return m->equipment;
}

JumpPad& Simulation::ensure_jumppad(ObjectId object) {
    const auto it = std::ranges::find(jumppads_, object, &JumpPad::object);
    if (it != jumppads_.end()) return *it;
    return jumppads_.emplace_back(JumpPad{{}, object});
}

const JumpPad* Simulation::house_jumppad(ObjectId house) const {
    if (!house) return nullptr;
    const auto it = std::ranges::find(jumppads_, house, &JumpPad::house);
    return it == jumppads_.end() ? nullptr : &*it;
}

const JumpPad* Simulation::jumppad(ObjectId object) const {
    const auto it = std::ranges::find(jumppads_, object, &JumpPad::object);
    return it == jumppads_.end() ? nullptr : &*it;
}

void Simulation::update_jumppads() {
    for (JumpPad& pad : jumppads_) {
        if (pad.state == JumpPad::State::Deinstalling) {
            // A cancelled or replaced pickup leaves the pad available again.
            const Mover* picker = world_.mover(pad.picker);
            if (!picker || picker->actions.empty() || picker->actions.front().serial != pad.pickup_serial) {
                pad.state = JumpPad::State::Installed;
                pad.picker = {};
                pad.pickup_serial = 0;
                apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{pad.object, cmd::AnimOp::Stop, {}}});
            }
            continue;
        }
        const bool inflating = pad.state == JumpPad::State::Installing;
        if (!inflating && !pad.check_occupants) continue;
        const auto slot = world_.slot(pad.object);
        if (slot == World::kNoSlot) continue;
        if (inflating && pad.ready_at == 0) {
            if (time() < pad.retry_at) continue;
            if (!jumppad_clear(world_.position(slot), world_.rotation(slot), pad.object, pad.installer)) {
                pad.retry_at = time() + 0.25;
                continue;
            }
            pad.ready_at = time() + setup_.jump_pad.inflate;
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{pad.object, cmd::AnimOp::Play, "blowup"}});
        }
        if (inflating) {
            if (time() < pad.ready_at) continue;
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{pad.object, cmd::AnimOp::Stop, {}}});
            if (!setup_.jump_pad.packed_model.empty()) world_.set_model(slot, {});
            pad.state = JumpPad::State::Installed;
        }
        pad.check_occupants = false;
        if (!pad.house) continue;
        // Scripts may assign virtual upper floors. For map residents, use a
        // full person's height above the pad to distinguish the upper storey.
        const auto landing = world_.position(slot);
        for (const Mover& occupant : world_.movers()) {
            if (occupant.house != pad.house || occupant.house_entry == HouseEntry::Door || occupant.vehicle ||
                (world_.flags(occupant.slot) & (kHidden | kUnplaced))) continue;
            if (occupant.house_entry == HouseEntry::Placed &&
                world_.position(occupant.slot).z < landing.z + setup_.jump_pad.person_height) continue;
            const auto* p = persons_.find(occupant.id);
            if (!p || p->role != PersonRole::Civilian || p->injured || p->dead || p->carried_by ||
                p->led_by || p->arrested) continue;
            cmd::SetPersonBehaviour outside;
            outside.person = occupant.id;
            outside.what = cmd::BehaviourSetting::EnteredHouse;
            apply(CommandMessage{kSystemPlayer, outside});
            cmd::PushOrder jump;
            jump.object = occupant.id;
            jump.kind = OrderKind::Jump;
            jump.point = landing;
            apply(CommandMessage{kSystemPlayer, jump});
        }
        if (inflating && mission_running()) {
            MissionCall call;
            call.kind = MissionCall::Kind::PostAction;
            call.object = pad.object;
            call.name = "EActionJumppadBlowup";
            call.params[0] = static_cast<std::int32_t>(pad.house.value);
            queue_mission_call(std::move(call));
        }
    }
}

void Simulation::pickup_jumppad(Mover& m, Action& a, JumpPad& pad) {
    const auto slot = world_.slot(pad.object);
    const auto* target = world_.mover(pad.object);
    const bool packed = pad.state == JumpPad::State::Installing && pad.ready_at == 0;
    if (slot == World::kNoSlot || world_.kind(m.slot) != ObjectKind::Person || m.equipment || hose_of(m.id) ||
        (target && !target->actions.empty()) || (world_.flags(slot) & (kHidden | kUnplaced)) ||
        (!packed && pad.state != JumpPad::State::Installed && (pad.picker != m.id || pad.pickup_serial != a.serial))) {
        finish_action(m, false);
        return;
    }
    const auto& profile = setup_.jump_pad;
    const auto at = world_.position(slot);
    const auto centre = at + rotate_z(heading_of(world_.rotation(slot)), profile.centre);
    const auto person = world_.position(m.slot);
    const auto height = [&](std::uint32_t s, float fallback) {
        const float r = world_.radius(s), xy = world_.radius_xy(s);
        return r > xy ? 2 * std::sqrt(r * r - xy * xy) : fallback;
    };
    const float reach = kPadPickupReach + world_.radius_xy(m.slot) +
                        (profile.pad_radius > 0 ? profile.pad_radius : world_.radius_xy(slot));
    if (distance_xy(person, centre) >= reach ||
        std::abs(person.z - at.z) >= height(m.slot, profile.person_height) + height(slot, profile.pad_height)) {
        // Nothing here walks closer: wait a little, then give the order up.
        if ((a.timer += dt_) > kPadPickupPatience) finish_action(m, false);
        return;
    }

    if (packed) {
        m.equipment = model::kEquipJumppad;
        pad.state = JumpPad::State::Deinstalling;
        doomed_.push_back(pad.object);
        finish_action(m, true);
        return;
    }
    if (pad.state == JumpPad::State::Installed) {
        a.phase = 1;
        pad.state = JumpPad::State::Deinstalling;
        pad.picker = m.id;
        pad.pickup_serial = a.serial;
        pad.ready_at = time() + profile.pack;
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{pad.object, cmd::AnimOp::Play, "packup"}});
    } else if (time() >= pad.ready_at && a.phase == 1) {
        a.phase = 2;
        a.path = animation_index("putobj03");
        ++m.anim_serial;
        pad.ready_at = time() + profile.put_down;
    } else if (time() >= pad.ready_at) {
        m.equipment = model::kEquipJumppad;
        doomed_.push_back(pad.object);
        a.phase = 3;
        a.path = animation_index("putobj03_b");
        ++m.anim_serial;
        a.timer = static_cast<float>(profile.lift);
    }
}

bool Simulation::child_active(ObjectId object, std::string_view attachment) const {
    if (attachment.empty()) {
        return true;
    }
    std::string key(attachment);
    for (char& c : key) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    const auto& anim = world_.anim_state(object);
    if (const auto it = anim.children.find(key); it != anim.children.end()) {
        return it->second;
    }
    if (const model::UnitPrototype* u = unit(object)) {
        for (const model::UnitChild& ch : u->children) {
            std::string cname = ch.name;
            for (char& c : cname) {
                if (c >= 'A' && c <= 'Z') {
                    c = static_cast<char>(c - 'A' + 'a');
                }
            }
            if (cname == key) {
                return ch.instantiate;
            }
        }
    }
    return false;
}

std::uint32_t Simulation::carried_equipment(ObjectId object) const {
    const model::UnitPrototype* u = unit(object);
    if (!u) {
        return 0;
    }
    std::uint32_t carries = u->carries;
    for (const model::UnitChild& ch : u->children) {
        if (ch.carries != 0 && !ch.name.empty() && child_active(object, ch.name)) {
            carries |= ch.carries;
        }
    }
    return carries;
}

std::string Simulation::siren_sound(ObjectId object) const {
    const model::UnitPrototype* u = unit(object);
    if (!u) {
        return {};
    }
    for (const model::UnitChild& ch : u->children) {
        if (!ch.siren.empty() && !ch.name.empty() && child_active(object, ch.name)) {
            return ch.siren;
        }
    }
    return u->siren;
}

std::uint32_t Simulation::object_flags(ObjectId object) const {
    if (const auto it = object_flags_.find(object); it != object_flags_.end()) {
        return it->second;
    }
    const model::UnitPrototype* u = unit(object);
    return u ? u->object_flags : 0;
}

bool Simulation::is_hydrant(ObjectId object) const {
    const model::UnitPrototype* u = unit(object);
    return u && u->hydrant;
}

bool Simulation::hydrant_in_use(ObjectId hydrant) const {
    return is_hydrant(hydrant) && hose_at(hydrant) != nullptr;
}

const Hose* Simulation::hose_of(ObjectId holder) const {
    if (!holder) return nullptr; // loose hoses have none
    for (const Hose& h : hoses_) {
        if (h.holder == holder) {
            return &h;
        }
    }
    return nullptr;
}

const Hose* Simulation::hose_at(ObjectId source) const {
    if (!source) return nullptr;
    for (const Hose& h : hoses_) {
        if (h.source == source) {
            return &h;
        }
    }
    return nullptr;
}

std::size_t Simulation::connector_count(ObjectId vehicle) const {
    const model::UnitPrototype* u = unit(vehicle);
    return u && world_.exists(vehicle) && world_.kind(world_.slot(vehicle)) == ObjectKind::Vehicle
               ? u->connectors.size()
               : 0;
}

std::size_t Simulation::used_connectors(ObjectId vehicle) const {
    return static_cast<std::size_t>(
        std::count_if(hoses_.begin(), hoses_.end(), [&](const Hose& h) { return h.source == vehicle; }));
}

bool Simulation::connector_free(ObjectId vehicle, std::int32_t connector) const {
    if (connector < 0 || static_cast<std::size_t>(connector) >= connector_count(vehicle)) {
        return false;
    }
    return std::none_of(hoses_.begin(), hoses_.end(),
                        [&](const Hose& h) { return h.source == vehicle && h.connector == connector; });
}

std::int32_t Simulation::free_connector(ObjectId vehicle, Vec3 near) const {
    std::int32_t best = -1;
    float best_d = 0;
    const auto n = static_cast<std::int32_t>(connector_count(vehicle));
    for (std::int32_t k = 0; k < n; ++k) {
        if (!connector_free(vehicle, k)) {
            continue;
        }
        const float d = distance_sq_xy(*connector_position(vehicle, k), near);
        if (best < 0 || d < best_d) {
            best = k;
            best_d = d;
        }
    }
    return best;
}

std::optional<Vec3> Simulation::connector_position(ObjectId vehicle, std::int32_t connector) const {
    const model::UnitPrototype* u = unit(vehicle);
    const std::uint32_t s = world_.slot(vehicle);
    if (!u || s == World::kNoSlot || connector < 0 || static_cast<std::size_t>(connector) >= u->connectors.size()) {
        return std::nullopt;
    }
    const Vec3 local = u->connectors[static_cast<std::size_t>(connector)];
    const Mover* m = world_.mover(vehicle);
    const float heading = m ? m->heading : heading_of(world_.rotation(s));
    return world_.position(s) + rotate_z(heading, local);
}

std::optional<Vec3> Simulation::connector_stand_point(ObjectId vehicle, std::int32_t connector, float gap) const {
    const model::UnitPrototype* u = unit(vehicle);
    const auto at = connector_position(vehicle, connector);
    if (!u || !at) {
        return std::nullopt;
    }
    const Vec3 local = u->connectors[static_cast<std::size_t>(connector)];
    const Mover* m = world_.mover(vehicle);
    const float half_width = m && m->vehicle_like() ? m->params.width * 0.5f : std::abs(local.y);
    const float side = local.y < 0 ? -1.0f : 1.0f;
    const Vec3 stand{local.x, side * (std::max(half_width, std::abs(local.y)) + gap), 0};
    const std::uint32_t s = world_.slot(vehicle);
    const float heading = m ? m->heading : heading_of(world_.rotation(s));
    Vec3 p = world_.position(s) + rotate_z(heading, stand);
    p.z = ground_height_near({p.x, p.y, world_.position(s).z});
    return p;
}

std::optional<Vec3> Simulation::hose_start(const Hose& hose) const {
    if (hose.loose) {
        const HoseEnd& end = hose.ends[0];
        if (!end.object) return end.offset;
        const std::uint32_t s = world_.slot(end.object);
        if (s == World::kNoSlot) return std::nullopt;
        const Mover* m = world_.mover(end.object);
        return world_.position(s) + rotate_z(m ? m->heading : heading_of(world_.rotation(s)), end.offset);
    }
    if (hose.size != HoseSize::None) {
        const auto* tank = water_tank(hose.source);
        auto* vehicle = world_.mover(hose.source);
        if (!tank || !vehicle || hose.connector < 0 ||
            static_cast<std::size_t>(hose.connector) >= tank->ports.size())
            return std::nullopt;
        return world_.position(vehicle->slot) + rotate_z(vehicle->heading, tank->ports[hose.connector].local);
    }
    if (hose.connector >= 0) {
        return connector_position(hose.source, hose.connector);
    }
    const std::uint32_t s = world_.slot(hose.source);
    return s == World::kNoSlot ? std::nullopt : std::optional<Vec3>(world_.position(s));
}

bool Simulation::can_auto_extinguish(const Mover& m) const {
    if (m.auto_spray_held || m.vehicle || m.house || (world_.flags(m.slot) & (kHidden | kUnplaced))) {
        return false;
    }
    if (m.vehicle_like()) {
        // Mods also spawn commandless TLF/LPF vehicles just for the roof monitor.
        namespace vt = model::vehicle_type;
        const int type = vehicle_type(m.id);
        if (type != vt::kTlf && type != vt::kFlb && type != vt::kLpf && !world_.ladder(m.id).water_on) {
            return false;
        }
        const auto* u = unit(m.id);
        const auto* command = world_.find_command(m.slot, "Extinguish");
        return !(u && u->aerial) && (!command || command->enabled) && !fire_.destroyed(m.id) &&
               world_.combat(m.id).auto_fire_target;
    }
    if (!(m.equipment & (model::kEquipFireHose | model::kEquipFireExtinguisher)) ||
        !world_.combat(m.id).auto_fire_target) {
        return false;
    }
    const auto* p = persons_.find(m.id);
    if (!p || p->dead || p->injured || p->carried_by || p->carrying || p->arrested || p->led_by) {
        return false;
    }
    if (m.equipment & model::kEquipFireHose) {
        const auto* line = hose_of(m.id);
        return line && water_available(*line) && hose_ready(*line);
    }
    return setup_.hoses.extinguisher_seconds <= 0 || m.equipment_used < setup_.hoses.extinguisher_seconds;
}

void Simulation::auto_extinguish(Mover& m) {
    if (!can_auto_extinguish(m)) {
        return;
    }
    const Vec3 at = world_.position(m.slot);
    const auto& params = fire_.params();
    const auto* hose = m.vehicle_like() ? nullptr : hose_of(m.id);
    float best = m.vehicle_like() ? params.cannon_range
                 : hose && hose->size != HoseSize::None ? nozzle_reach(*hose) : hand_reach(params, hose);
    cmd::ExtinguishAction spray;
    spray.object = m.id;
    fire_.for_each_burning([&](FireId id, ObjectId owner, Vec3 point) {
        const float distance = distance_xy(at, point);
        if (distance > best || (distance == best && spray.fire && id >= spray.fire) || owner == m.id ||
            !world_.exists(owner) || (world_.flags(world_.slot(owner)) & kHidden) ||
            !line_of_sight(world_, at, point) || !can_extinguish_at(m, at, owner, id)) {
            return;
        }
        best = distance;
        spray.target = owner;
        spray.fire = id;
        spray.point = point;
    });
    if (!spray.fire) {
        return;
    }
    // A mod's Extinguish command chooses the agent energy and reports the
    // action its pump controller consumes. Execute it at the usual safe script
    // boundary, outside the mover loop. Typed OE hoses have their own solver.
    if (command_loaded_ && (!hose || hose->size == HoseSize::None) && command_loaded_("Extinguish")) {
        // A commandless monitor is driven by scripts on its parent vehicle.
        const auto* command = world_.find_command(m.slot, "Extinguish");
        if (command && !command->enabled) return;
        Action request;
        request.type = Action::Type::ExecuteCommand;
        request.command = "Extinguish";
        request.other = spray.target;
        request.check_target = true;
        request.auto_extinguish = true;
        request.fire = spray.fire;
        push_action(m.id, std::move(request), ActionInsert::NewList);
        return;
    }
    const bool cannon = m.vehicle_like();
    spray.mode = cannon ? ExtinguishMode::Cannon : ExtinguishMode::Hand;
    const float agent = std::round(cannon ? params.cannon_agent : params.hand_agent);
    spray.agent = agent >= 0 && agent < kAgentCount ? static_cast<Agent>(static_cast<int>(agent))
                                                   : (cannon ? Agent::WaterJet : Agent::WaterSpray);
    apply({kSystemPlayer, spray});
    if (!m.actions.empty()) {
        m.actions.front().auto_extinguish = true;
    }
}

bool Simulation::draw_water(Mover& m) {
    // Dry aerial monitors must go through the pump worker, even if a script
    // issues the general vehicle extinguish command.
    if (m.vehicle_like()) {
        const auto* u = unit(m.id);
        if (u && u->aerial) return false;
    }
    // A hose gives water only while connected; an extinguisher until it is empty
    // (HoseRules::extinguisher_seconds); a unit without equipment (a vehicle's cannon,
    // OEFire scripts) is not limited here.
    if (m.equipment & model::kEquipFireHose) {
        return hose_of(m.id) != nullptr;
    }
    if ((m.equipment & model::kEquipFireExtinguisher) && setup_.hoses.extinguisher_seconds > 0) {
        if (m.equipment_used >= setup_.hoses.extinguisher_seconds) {
            return false;
        }
        m.equipment_used += dt_;
    }
    return true;
}

// --- Changing hoses -----------------------------------------------------------------

bool Simulation::connect_hose(ObjectId person, ObjectId source, std::int32_t connector) {
    const Mover* p = world_.mover(person);
    const std::uint32_t ps = world_.slot(person), ss = world_.slot(source);
    if (!p || ps == World::kNoSlot || ss == World::kNoSlot || world_.kind(ps) != ObjectKind::Person || p->vehicle ||
        (p->equipment & model::kEquipFireHose) == 0 || hose_of(person)) {
        return false;
    }
    Hose h;
    h.holder = person;
    h.source = source;
    if (is_hydrant(source)) {
        if (hydrant_in_use(source)) {
            return false;
        }
    } else {
        h.connector = connector >= 0 ? connector : free_connector(source, world_.position(ps));
        if (!connector_free(source, h.connector)) {
            return false;
        }
    }
    h.id = next_hose_++;
    if (next_hose_ == 0) {
        next_hose_ = 1;
    }
    // From a connector the hose first drops to the ground beside the vehicle.
    if (h.connector >= 0) {
        if (const auto beside = connector_stand_point(source, h.connector, kHoseDrop)) {
            h.path.push_back(*beside);
        }
    }
    tune_hose(h);
    hoses_.push_back(std::move(h));
    world_.mover(person)->auto_spray_held = false;
    return true;
}

void Simulation::disconnect_hose(ObjectId person) {
    if (const auto* line = hose_of(person)) release_port(*line);
    std::erase_if(hoses_, [&](const Hose& h) { return h.holder == person; });
}

std::size_t Simulation::lay_hose(Hose& hose, Vec3 start, Vec3 holder, float length) {
    if (hose.manual) {
        return kNoHosePoint; // scripts place the points
    }
    const HoseTuning& tune = hose.tuning;
    std::size_t changed = kNoHosePoint;
    std::vector<Vec3>& path = hose.path;
    sync_segments(hose);
    // What a script pinned stays, and all before it.
    std::size_t free = path.size();
    while (free > 0 && !hose.segments[free - 1].pinned) {
        --free;
    }
    // Walked back over it: the loop is taken up.
    float from_end = path.empty() ? 0 : distance_xy(holder, path.back());
    std::size_t cut = path.size();
    for (std::size_t i = path.size(); i-- > free;) {
        if (i + 1 < path.size()) {
            from_end += distance_xy(path[i], path[i + 1]);
        }
        // Points that lie close together (hose.shaped) are no loop yet.
        if (i + 2 < path.size() && distance_xy(holder, path[i]) < tune.point_spacing * 0.6f &&
            (!hose.shaped || from_end > tune.point_spacing * 1.2f)) {
            cut = i;
        }
    }
    if (cut < path.size()) {
        changed = cut;
        path.resize(cut);
        sync_segments(hose);
    }
    const Vec3 laid = path.empty() ? start : path.back();
    if ((distance_xy(holder, laid) >= tune.point_spacing ||
         (!path.empty() && std::abs(holder.z - laid.z) >= kHoseStepHeight)) &&
        path.size() < static_cast<std::size_t>(tune.max_points)) {
        changed = std::min(changed, path.size());
        path.push_back(holder);
        sync_segments(hose);
        if (const std::size_t n = path.size(); tune.smoothing > 0 && n > 1 && !hose.segments[n - 2].pinned) {
            const Vec3 was = path[n - 2];
            Vec3 to = lerp(was, lerp(n > 2 ? path[n - 3] : start, holder, 0.5f), tune.smoothing);
            to.z = was.z;
            path[n - 2] = settle_hose(was, to);
            changed = std::min(changed, n - 2);
        }
    }
    if (path.empty()) {
        return changed;
    }
    // Longer along the points than the hose: pull every point towards the straight line,
    // just far enough (bisection).
    float along = 0;
    Vec3 last = start;
    for (const Vec3& p : path) {
        along += distance_xy(last, p);
        last = p;
    }
    const float total = along + distance_xy(last, holder);
    if (total <= length) {
        return changed;
    }
    const auto blended = [&](float t, bool apply) {
        float walked = 0, result = 0;
        Vec3 before = start, placed = start;
        for (std::size_t i = 0; i < path.size(); ++i) {
            Vec3& p = path[i];
            walked += distance_xy(before, p);
            before = p;
            const Vec3 chord = start + (holder - start) * (walked / total);
            Vec3 q = hose.segments[i].pinned ? p : p + (chord - p) * t;
            q.z = p.z;
            result += distance_xy(placed, q);
            placed = q;
            if (apply && !hose.segments[i].pinned) {
                p = settle_hose(p, q);
            }
        }
        return result + distance_xy(placed, holder);
    };
    float low = 0, high = 1;
    for (int i = 0; i < 8; ++i) {
        const float middle = (low + high) * 0.5f;
        (blended(middle, false) > length ? low : high) = middle;
    }
    blended(high, true);
    return 0;
}

void Simulation::update_hoses() {
    const HoseRules& rules = setup_.hoses;
    refresh_hose_vehicles();
    for (std::size_t k = 0; k < hoses_.size();) {
        Hose& h = hoses_[k];
        if (h.loose) {
            if (update_loose_hose(h)) {
                ++k;
            } else {
                hoses_.erase(hoses_.begin() + static_cast<std::ptrdiff_t>(k));
            }
            continue;
        }
        const float length = hose_reach(h);
        Mover* p = world_.mover(h.holder);
        const auto start = hose_start(h);
        if (const auto* receiver = aerial(h.holder); receiver && h.size == HoseSize::B) {
            if (start && receiver->active() && distance_xy(*start, receiver->inlet) <= length) {
                shape_hose(h, *start, receiver->inlet, length);
                hose_pressure(h);
                surge_hose(h);
                ++k;
            } else {
                release_port(h);
                hoses_.erase(hoses_.begin() + static_cast<std::ptrdiff_t>(k));
            }
            continue;
        }
        bool off = !p || !start || p->vehicle || (p->equipment & model::kEquipFireHose) == 0;
        if (h.size != HoseSize::None) {
            const auto* state = persons_.find(h.holder);
            off = off || !state || state->injured || state->dead || state->dying != 0;
        }
        if (!off) {
            const Vec3 at = world_.position(p->slot);
            const float d = distance_xy(at, *start);
            if (d > length) {
                const bool walking = p->speed != 0 || p->next < p->route.size();
                if (walking && (rules.hose_stops_walk || h.size != HoseSize::None)) {
                    // The holder stops at the end of the hose; what it was walking for fails.
                    Vec3 to = *start + (at - *start) * (length / d);
                    to.z = ground_height_near({to.x, to.y, at.z});
                    world_.set_position(p->slot, to);
                    p->speed = 0;
                    p->route.clear();
                    p->next = 0;
                    if (!p->actions.empty() && p->actions.front().started) {
                        finish_action(*p, false);
                    }
                } else {
                    // The source went away, or the holder walked on without stopping.
                    off = walking || d > length * rules.hose_pull_off;
                }
            }
        }
        if (!off) {
            // Indoors or in a vehicle it lies to the door. For a hidden stand-in
            // measure and lay the line to the same fitting the snapshot draws.
            if ((world_.flags(p->slot) & (kInHouse | kInVehicle)) == 0) {
                if (const auto end = hose_end(h)) shape_hose(h, *start, *end, length);
            }
            hose_pressure(h);
            surge_hose(h);
        }
        if (off) {
            release_port(h);
            hoses_.erase(hoses_.begin() + static_cast<std::ptrdiff_t>(k));
        } else {
            ++k;
        }
    }
}

void Simulation::write_hoses(SnapshotList<Snapshot::HoseLine>& out) const {
    // The list is shared with earlier snapshots while no hose changes, and only the points of
    // hoses that did are copied.
    std::size_t n = 0;
    bool fresh = false;
    for (const Hose& h : hoses_) {
        const auto start = hose_start(h), end = hose_end(h);
        if (!start || !end) {
            continue;
        }
        const std::uint32_t ps = world_.slot(h.holder);
        Snapshot::HoseLine head;
        head.id = h.id;
        head.version = h.version;
        head.holder = h.holder;
        head.source = h.source;
        head.connector = h.connector;
        head.from = *start;
        head.to = *end;
        head.in_hand = !h.loose && ps != World::kNoSlot &&
                       (world_.flags(ps) & (kHidden | kInHouse | kInVehicle)) == 0 &&
                       !(h.size == HoseSize::B && aerial(h.holder));
        head.size = h.size;
        head.color = h.color;
        const auto& known = hose_lines_.read();
        if (n >= known.size() || !known[n].same(head)) {
            auto& lines = hose_lines_.write();
            if (n >= lines.size()) {
                lines.emplace_back();
            }
            Snapshot::HoseLine& line = lines[n];
            if (line.id != h.id || line.version != h.version) {
                line.path = h.path;
                line.look = h.look;
                line.segments = h.looks;
            }
            head.path = std::move(line.path);
            head.look = line.look;
            head.segments = std::move(line.segments);
            line = std::move(head);
            fresh = true;
        }
        ++n;
    }
    if (n < hose_lines_.size()) {
        hose_lines_.write().resize(n);
        fresh = true;
    }
    if (fresh && !std::ranges::is_sorted(hose_lines_.read(), {}, &Snapshot::HoseLine::id)) {
        std::ranges::sort(hose_lines_.write(), {}, &Snapshot::HoseLine::id);
    }
    out = hose_lines_;
}

// --- Commands -----------------------------------------------------------------------

bool Simulation::apply_equipment(const CommandMessage& msg) {
    using EquipmentCommands =
        CommandSet<cmd::GetEquipment, cmd::RemoveEquipment, cmd::SetEquipment, cmd::UseEquipment,
                   cmd::CheckFreeConnector, cmd::ConnectHose, cmd::DisconnectHose, cmd::MoveWithHose,
                   cmd::CoolAction, cmd::TurnBase, cmd::SetObjectFlags>;
    return EquipmentCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!EquipmentCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](std::string why) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
                };
                auto check_mover = [&](ObjectId id) {
                    std::string reason;
                    if (!allowed(msg.issuer, id, reason)) {
                        reject(reason);
                        return false;
                    }
                    if (!world_.mover(id)) {
                        reject("the object cannot act");
                        return false;
                    }
                    return true;
                };
                auto check_person = [&](ObjectId id) {
                    if (!check_mover(id)) {
                        return false;
                    }
                    if (world_.kind(world_.slot(id)) != ObjectKind::Person) {
                        reject("only a person holds equipment");
                        return false;
                    }
                    return true;
                };
                auto system_only = [&] {
                    if (msg.issuer != kSystemPlayer) {
                        reject("only the game may do this");
                        return false;
                    }
                    return true;
                };
                auto action = [](Action::Type t) {
                    Action a;
                    a.type = t;
                    return a;
                };
                if constexpr (std::is_same_v<T, cmd::GetEquipment>) {
                    if ((!c.legacy_script || system_only()) && check_person(c.person)) {
                        Action a = action(Action::Type::GetEquipment);
                        a.other = c.source;
                        a.path = c.equipment;
                        a.mode = c.legacy_script ? kScriptedPickup : 0;
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::RemoveEquipment>) {
                    if (check_person(c.person)) {
                        push_action(c.person, action(Action::Type::RemoveEquipment), c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetEquipment>) {
                    if (system_only() && check_person(c.person)) {
                        world_.mover(c.person)->equipment = c.equipment;
                        world_.mover(c.person)->crowd_sign = false;
                        world_.mover(c.person)->auto_spray_held = false;
                        if ((c.equipment & model::kEquipFireHose) == 0) {
                            disconnect_hose(c.person);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::UseEquipment>) {
                    if (check_person(c.person)) {
                        Action a = action(Action::Type::UseEquipment);
                        a.child_id = c.child;
                        a.other = c.target;
                        a.target = c.point;
                        a.value = std::max(0.0f, c.seconds);
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::CheckFreeConnector>) {
                    if (check_mover(c.person)) {
                        Action a = action(Action::Type::CheckFreeConnector);
                        a.other = c.vehicle;
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::ConnectHose>) {
                    if (system_only() && check_person(c.person) && !connect_hose(c.person, c.source, c.connector)) {
                        reject("no hose to connect, or nothing free to connect it to");
                    }
                } else if constexpr (std::is_same_v<T, cmd::DisconnectHose>) {
                    if (system_only() && check_person(c.person)) {
                        disconnect_hose(c.person);
                    }
                } else if constexpr (std::is_same_v<T, cmd::MoveWithHose>) {
                    if (!std::isfinite(c.target.x) || !std::isfinite(c.target.y) || !std::isfinite(c.target.z)) {
                        reject("invalid target");
                    } else if (check_person(c.object)) {
                        Action a = action(Action::Type::MoveWithHose);
                        a.target = c.target;
                        prepare_move(*world_.mover(c.object), c.keep_action, c.insert);
                        push_action(c.object, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::CoolAction>) {
                    if (check_mover(c.object)) {
                        Action a = action(Action::Type::Cool);
                        a.plain_order = true;
                        a.other = c.target;
                        a.value = std::max(0.0f, c.rate);
                        a.agent = static_cast<std::uint8_t>(c.agent);
                        a.mode = static_cast<std::uint8_t>(c.mode);
                        push_action(c.object, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetObjectFlags>) {
                    std::string reason;
                    if (system_only()) {
                        if (!allowed(msg.issuer, c.object, reason)) {
                            reject(reason);
                        } else {
                            constexpr std::uint32_t locked = 1u << 1;
                            if (((object_flags(c.object) ^ c.flags) & locked) &&
                                world_.kind(world_.slot(c.object)) == ObjectKind::OpenHouse) {
                                if (const auto* u = unit(c.object); u && u->entrance_door())
                                    set_house_door(c.object, u->entrance_door()->id, false, (c.flags & locked) != 0);
                            }
                            const bool visibility_changed = ((object_flags(c.object) ^ c.flags) & kObjectHidden) != 0;
                            object_flags_[c.object] = c.flags;
                            if (visibility_changed) refresh_visibility(c.object);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::TurnBase>) {
                    if (check_mover(c.object)) {
                        Action a = action(Action::Type::TurnBase);
                        a.target = c.target;
                        push_action(c.object, a, c.insert);
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

// --- Actions ------------------------------------------------------------------------

bool Simulation::start_equipment(Mover& m, Action& a) {
    switch (a.type) {
    case Action::Type::GetEquipment:
    case Action::Type::RemoveEquipment:
    case Action::Type::UseEquipment: {
        if (m.vehicle || m.vehicle_like()) {
            return false;
        }
        if (a.type == Action::Type::UseEquipment && m.equipment == model::kEquipRoadblock && !a.other) {
            const Vec3 pos = world_.position(m.slot);
            if (distance_xy(pos, a.target) > kHandReach && !plan_walk(m, pos, a.target)) {
                return false;
            }
        }
        return true;
    }
    case Action::Type::CheckFreeConnector:
    case Action::Type::TurnBase:
        return true;
    default:
        return false;
    }
}

void Simulation::equipment_step(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    // Within reach of `object`: its size plus a hand's reach.
    auto in_reach = [&](ObjectId object, Vec3 point) {
        const Mover* o = world_.mover(object);
        const float size = o && o->vehicle_like() ? std::max(o->params.length, o->params.width) * 0.5f : 0.0f;
        return distance_xy(pos, point) <= size + kHandReach;
    };
    switch (a.type) {
    case Action::Type::GetEquipment: {
        const std::uint32_t ss = world_.slot(a.other);
        const std::uint32_t item = a.path;
        if (ss == World::kNoSlot || item == 0 || (item & (item - 1)) != 0 ||
            !in_reach(a.other, world_.position(ss))) {
            finish_action(m, false);
            break;
        }
        // Only items with an OF_HAS_* flag can be missing: the emergency case, pistol and
        // rifle have none, and mods take them from any vehicle.
        constexpr std::uint32_t kFlagged = model::kEquipFireExtinguisher | model::kEquipShears |
                                           model::kEquipChainsaw | model::kEquipFireHose | model::kEquipJumppad |
                                           model::kEquipRoadblock | model::kEquipFlashGrenade | model::kEquipFireAxe;
        if ((item & kFlagged) != 0 && (carried_equipment(a.other) & item) == 0) {
            // Legacy scripts use self for dropped gear and track their own vehicle stock.
            // A disabled locker is different from an item absent from the prototype.
            const bool script_source = a.mode == kScriptedPickup &&
                                       (a.other == m.id || world_.kind(ss) == ObjectKind::Vehicle) &&
                                       (world_.flags(ss) & (kHidden | kUnplaced)) == 0;
            const auto* u = script_source ? unit(a.other) : nullptr;
            const bool inactive_child = u && std::ranges::any_of(u->children, [item](const auto& ch) {
                return !ch.name.empty() && (ch.carries & item) != 0;
            });
            if (!script_source || inactive_child) {
                finish_action(m, false);
                break;
            }
        }
        const std::int32_t stock = setup_.hoses.vehicle_stock;
        const std::uint64_t key = (std::uint64_t{a.other.value} << 32) | item;
        if (stock > 0 && handed_out_[key] >= stock) {
            finish_action(m, false); // none left
            break;
        }
        ++handed_out_[key];
        disconnect_hose(m.id);
        m.equipment = item;
        m.equipment_used = 0;
        finish_action(m, true);
        break;
    }
    case Action::Type::RemoveEquipment:
        disconnect_hose(m.id);
        m.equipment = 0;
        finish_action(m, true);
        break;
    case Action::Type::UseEquipment: {
        if (m.next < m.route.size()) {
            if (!walk(m, 1)) {
                break;
            }
            m.route.clear();
            m.next = 0;
        }
        m.speed = 0;
        if (m.equipment == model::kEquipJumppad || a.phase == 1) {
            const auto target = jumppad_target(a.other);
            if (m.equipment != model::kEquipJumppad || !target || !in_reach(a.other, *target) ||
                house_jumppad(a.other) || (world_.flags(world_.slot(a.other)) & (kHidden | kUnplaced))) {
                a.path = 0;
                finish_action(m, false);
                break;
            }
            const float heading = heading_of(world_.rotation(world_.slot(a.other))) +
                                  unit(a.other)->jumppad_heading;
            if (a.phase == 0) {
                if (!jumppad_clear(pos, rotation_z(heading), m.id)) {
                    finish_action(m, false);
                    break;
                }
                a.phase = 1;
                a.path = animation_index("putobj03");
                ++m.anim_serial;
                a.value = static_cast<float>(setup_.jump_pad.put_down);
                break;
            }
            a.value -= dt_;
            if (a.value > 0.00001f) break;
            a.phase = 2; // The callback needs the item ID after handoff.
            a.path = m.equipment;
            const ObjectId object = world_.next_id();
            cmd::Spawn spawn;
            spawn.prototype = setup_.compat.deployed_jumppad;
            spawn.position = pos;
            spawn.heading = heading;
            apply(CommandMessage{kSystemPlayer, spawn});
            if (!world_.exists(object)) {
                finish_action(m, false);
                break;
            }
            // Inflation belongs to the pad. The firefighter can already walk away.
            JumpPad& pad = ensure_jumppad(object);
            pad.house = a.other;
            pad.installer = m.id;
            pad.state = JumpPad::State::Installing;
            if (!setup_.jump_pad.packed_model.empty())
                world_.set_model(world_.slot(object), setup_.jump_pad.packed_model);
            m.equipment = 0;
            finish_action(m, true);
            break;
        }
        // The hose coupling is a single action after the walk. The duration
        // belongs to timed tools, even when a hose command supplies it too.
        if (m.equipment == model::kEquipFireHose) {
            const auto source = world_.slot(a.other);
            bool ok = false;
            if (source != World::kNoSlot && (is_hydrant(a.other) || connector_count(a.other) > 0)) {
                if (const Hose* hose = hose_of(m.id)) {
                    const float radius = world_.radius_xy(m.slot) + world_.radius_xy(source);
                    ok = hose->source == a.other && distance_xy(pos, world_.position(source)) <= 500 + radius;
                    if (ok) {
                        disconnect_hose(m.id);
                        if (!setup_.hoses.keep_hose_after_disconnect) m.equipment = 0;
                    }
                } else {
                    ok = in_reach(a.other, world_.position(source)) && connect_hose(m.id, a.other, -1);
                }
            }
            finish_action(m, ok);
            break;
        }
        a.value -= dt_;
        if (a.value > 0) {
            break;
        }
        bool ok = true;
        if (m.equipment == model::kEquipRoadblock && !a.other) {
            Vec3 at = a.target;
            at.z = ground_height_near(at);
            if (distance_xy(pos, at) <= kHandReach * 1.5f) {
                const ObjectId rb = world_.next_id();
                std::string proto = "base:Prototypes/Objects/Equipment/roadblock.e4p";
                ensure_prototype(proto);
                if (!setup_.units.contains("base:prototypes/objects/equipment/roadblock.e4p")) {
                    proto = "roadblock.e4p";
                }
                cmd::Spawn sp;
                sp.kind = ObjectKind::Object;
                sp.prototype = std::move(proto);
                sp.position = at;
                sp.heading = m.heading + kPi * 0.5f;
                sp.owner = kNoPlayer;
                apply(CommandMessage{kSystemPlayer, sp});
                if (world_.exists(rb)) {
                    roadblocks_.push_back(rb);
                    m.equipment = 0;
                } else {
                    ok = false;
                }
            } else {
                ok = false;
            }
        }
        if (m.equipment == model::kEquipFireAxe && world_.exists(a.other) &&
            world_.kind(world_.slot(a.other)) == ObjectKind::OpenHouse) {
            const auto* u = unit(a.other);
            const auto& doors = world_.house_state(a.other).doors;
            const auto locked = [&](int id) {
                const auto it = doors.find(id);
                return it != doors.end() && it->second.second;
            };
            const auto* entrance = u ? u->entrance_door() : nullptr;
            const int child = entrance && locked(entrance->id) ? entrance->id : a.child_id;
            // With nothing locked the axe work still succeeds: mods lock houses with commands of
            // their own (KH's DummyIsLocked) and cut open houses with it.
            if (locked(child)) {
                const auto point = house_door_point(a.other, child, 0);
                ok = point && in_reach(a.other, *point);
                if (ok) set_house_door(a.other, child, true, false);
            }
        }
        // The script supplies the cutting time. Recheck the wreck when the cut finishes:
        // it may have moved, or a second firefighter may already have freed the driver.
        if (m.equipment == model::kEquipShears) {
            const Mover* wreck = world_.mover(a.other);
            if (wreck && wreck->enclosed_person) {
                const ObjectId patient = wreck->enclosed_person;
                ok = world_.exists(patient) && !wreck->loaded_on && !(world_.flags(wreck->slot) & kHidden) &&
                     in_reach(a.other, world_.position(wreck->slot));
                if (ok) {
                    a.subject = patient; // EActionUseEquipment reports the freed person after cutting
                    release_enclosed(a.other, pos);
                }
            }
        }
        finish_action(m, ok);
        break;
    }
    case Action::Type::CheckFreeConnector:
        if (free_connector(a.other, pos) >= 0) {
            finish_action(m, true);
        } else {
            finish_action(m, false);
            m.actions.clear(); // the hose is not connected: the rest of the order is void
        }
        break;
    case Action::Type::TurnBase: {
        // From the basket it turns the ladder.
        Mover* base = in_basket(m) ? world_.mover(m.vehicle) : &m;
        if (base) {
            base->base_heading = heading_to(world_.position(base->slot), a.target);
            if (base != &m) aim_ladder(base->id, a.target);
        }
        finish_action(m, true);
        break;
    }
    default:
        finish_action(m, false);
        break;
    }
}

void Simulation::cool_step(Mover& m, Action& a) {
    if (in_basket(m) && !aim_ladder(m.vehicle, a.target)) return; // the ladder is still turning
    if (!can_extinguish_at(m, world_.position(m.slot), a.other, a.fire)) {
        finish_action(m, false);
        return;
    }
    if (water_attack(m, a)) return;
    // On the way into reach, as an extinguishing action.
    if (m.next < m.route.size()) {
        const bool there = m.vehicle_like() ? drive(m) : walk(m, 1);
        if (!there) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const std::uint32_t ts = world_.slot(a.other);
    const float limit = setup_.hoses.cool_seconds;
    if (limit > 0 && static_cast<float>(a.path) * dt_ >= limit) {
        finish_action(m, true); // cooled long enough
        return;
    }
    if (ts == World::kNoSlot || !draw_water(m)) {
        finish_action(m, false);
        return;
    }
    if (!nozzle_ready(m)) { // the water is still on its way through the hose
        m.speed = 0;
        return;
    }
    const Vec3 pos = world_.position(m.slot);
    const auto point = a.fire ? fire_.fire(a.fire) : std::nullopt;
    if (a.fire && !point) {
        finish_action(m, false);
        return;
    }
    const Vec3 goal = point ? point->position : world_.position(ts);
    const auto mode = static_cast<ExtinguishMode>(a.mode);
    const float reach = mode == ExtinguishMode::Cannon ? fire_.params().cannon_range
                                                       : hand_reach(fire_.params(), hose_of(m.id));
    if (distance_xy(pos, goal) > reach * 1.05f) {
        finish_action(m, false); // could not get there
        return;
    }
    if (!m.vehicle_like()) {
        m.heading = heading_to(pos, goal);
        world_.set_rotation(m.slot, rotation_z(m.heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    }
    m.speed = 0;
    const auto agent = static_cast<Agent>(std::min<std::uint8_t>(a.agent, kAgentCount - 1));
    const float rate = (a.value > 0.0f ? a.value : 20.0f * fire_.params().legacy_flow_per_energy) * nozzle_share(m);
    add_jet(m, mode, agent, rate, goal, fire_.is_burning(a.other));
    // The dedicated legacy monitor boosts cooling energy, never the jet flow.
    const float energy = !a.plain_order && mode == ExtinguishMode::Cannon && fire_.original() ? 10.f : 1.f;
    fire_.cool(a.other, a.fire, agent, rate * dt_ * energy, &pos, m.id, fire_events_);
    ++a.path;
}

void Simulation::add_jet(const Mover& m, ExtinguishMode mode, Agent agent, float flow, Vec3 target, bool hits_fire) {
    const Vec3 at = world_.position(m.slot);
    // A hand line leaves at the hands (a person in a basket works from the basket); a vehicle's
    // monitor at its roof.
    const bool vehicle = m.vehicle_like();
    const float h = vehicle ? 190.0f : 75.0f;
    Vec3 aim = target - at;
    aim.z = 0;
    const float len = std::sqrt(aim.x * aim.x + aim.y * aim.y);
    const Vec3 out = len > 1.0f ? aim * (std::min(len, 60.0f) / len) : Vec3{};
    jets_.push_back({m.id, at + out + Vec3{0, 0, h}, target + Vec3{0, 0, 30}, agent, mode, flow, hits_fire, {},
                     (m.equipment & model::kEquipFireExtinguisher) != 0});
    if (mode == ExtinguishMode::Cannon && vehicle) {
        const auto& water = world_.water_air(m.id);
        jets_.back().start_width = water.stream_start_width;
        jets_.back().end_width = water.stream_end_width;
    }
}

void Simulation::add_idle_cannons() {
    for (const auto& entry : world_.ladders()) {
        if (!entry.second.water_on) {
            continue;
        }
        const Mover* v = world_.mover(entry.first);
        if (!v || std::any_of(jets_.begin(), jets_.end(), [&](const AgentJet& j) { return j.source == entry.first; })) {
            continue;
        }
        const float h = entry.second.installed ? v->base_heading : v->heading;
        const Vec3 at = world_.position(v->slot);
        const Vec3 target = at + Vec3{std::cos(h), std::sin(h), 0} * (fire_.params().cannon_range * 0.5f);
        add_jet(*v, ExtinguishMode::Cannon, Agent::WaterJet, fire_.params().legacy_cannon_flow, target, false);
    }
}

} // namespace oe::sim
