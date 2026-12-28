// Joint scenes (scene.hpp, docs/sim.md "Joint scenes"): people walk to places around a vehicle,
// person, object or house (model::SceneDef::on; `vehicle` below is that object), start together and play timed phases while a part comes off. Runs and roles are walked in
// order and only simulation time is read: replays agree.
#include "vehicle_math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace oe::sim {
namespace {

constexpr float kAtPlace = 60;         // from a role's place: near enough (a shifted stand spot too)
constexpr float kVehicleMoved = 5;     // of the vehicle, from where the scene found it
constexpr float kVehicleTurned = 0.05f; // radians
constexpr float kPersonMoved = 30;     // of a person worked on: more is walking or being carried off
constexpr float kBesideThePart = 30;   // from a part's place outwards: where it falls to
constexpr float kDropSeconds = 0.5f;   // a part in the air falls
constexpr double kTimeSlack = 1e-4;    // a phase of n ticks ends after n of them

// Which way along the vehicle's y is away from it, for a door.
float outward(const model::UnitDoor& door) {
    return door.position.y > 0 ? 1.0f : -1.0f;
}

bool same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
               return low(x) == low(y);
           });
}

float fraction(const RemovedPart& part, double now) {
    return part.seconds > 0 ? std::clamp(static_cast<float>((now - part.start) / part.seconds), 0.0f, 1.0f)
                            : 1.0f;
}

} // namespace

void Simulation::set_scenes(std::vector<model::SceneDef> scenes) {
    scenes_ = std::move(scenes);
}

const model::SceneDef* Simulation::find_scene(std::string_view name) const {
    const auto it = std::ranges::find(scenes_, name, &model::SceneDef::name);
    return it != scenes_.end() ? &*it : nullptr;
}

const SceneRun* Simulation::scene_run(ObjectId vehicle) const {
    for (const SceneState& s : scene_runs_) {
        if (s.run.vehicle == vehicle) {
            return &s.run;
        }
    }
    return nullptr;
}

bool Simulation::scene_done(ObjectId vehicle, std::string_view scene) const {
    return std::ranges::any_of(scenes_done_, [&](const auto& d) { return d.first == vehicle && d.second == scene; });
}

const VehicleParts* Simulation::removed_parts(ObjectId vehicle) const {
    const auto it = std::ranges::lower_bound(scene_parts_, vehicle, {}, &VehicleParts::id);
    return it != scene_parts_.end() && it->id == vehicle ? &*it : nullptr;
}

// The first door a person uses.
const model::UnitDoor* Simulation::scene_door(ObjectId vehicle) const {
    if (const model::UnitPrototype* u = unit(vehicle)) {
        for (const model::UnitDoor& door : u->doors) {
            if (door.use == model::DoorUse::Person && child_active(vehicle, door.attachment)) {
                return &door;
            }
        }
    }
    return nullptr;
}

// A part's place on the vehicle, in its space; nothing if the vehicle has no such part.
std::optional<Vec3> Simulation::scene_part_place(ObjectId vehicle, model::ScenePart::Kind kind,
                                                 const std::string& child) const {
    switch (kind) {
    case model::ScenePart::Kind::Door:
        if (const model::UnitDoor* door = scene_door(vehicle)) {
            return door->position;
        }
        break;
    case model::ScenePart::Kind::Roof: return Vec3{};
    case model::ScenePart::Kind::Child:
        if (const model::UnitPrototype* u = unit(vehicle)) {
            for (const model::UnitChild& c : u->children) {
                if (same_name(c.name, child)) {
                    return c.position;
                }
            }
        }
        break;
    }
    return std::nullopt;
}

const RemovedPart* Simulation::scene_removed(ObjectId vehicle, const model::ScenePart& part) const {
    if (const VehicleParts* of = removed_parts(vehicle)) {
        for (const RemovedPart& r : of->parts) {
            if (r.kind == part.kind && (part.kind != model::ScenePart::Kind::Child || same_name(r.child, part.child))) {
                return &r;
            }
        }
    }
    return nullptr;
}

bool Simulation::scene_person_fit(ObjectId person) const {
    const Mover* m = world_.mover(person);
    if (!m || world_.slot(person) == World::kNoSlot || world_.kind(m->slot) != ObjectKind::Person) {
        return false;
    }
    const PersonState* p = persons_.find(person);
    if (!p || p->dead || p->injured || p->carried_by || p->led_by || p->arrest_by || p->gave_up > 0) {
        return false;
    }
    return !m->vehicle && !m->house && !m->loaded_on &&
           !(world_.flags(m->slot) & (kHidden | kUnplaced | kInVehicle | kInHouse));
}

bool Simulation::scene_vehicle_fit(ObjectId vehicle) const {
    const Mover* m = world_.mover(vehicle);
    if (!m || world_.slot(vehicle) == World::kNoSlot || world_.kind(m->slot) != ObjectKind::Vehicle) {
        return false;
    }
    return m->speed == 0 && !m->airborne && !m->loaded_on &&
           !(world_.flags(m->slot) & (kHidden | kUnplaced | kAirborne)) && !vehicle_body_moving(vehicle) &&
           !fire_.is_burning(vehicle);
}

bool Simulation::scene_object_fit(const model::SceneDef& def, ObjectId object) const {
    if (def.on == model::SceneOn::Vehicle) {
        return scene_vehicle_fit(object);
    }
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || (world_.flags(s) & (kHidden | kUnplaced | kInVehicle | kInHouse | kCarried))) {
        return false;
    }
    const ObjectKind kind = world_.kind(s);
    const Mover* m = world_.mover(object);
    if (def.on == model::SceneOn::House) { // a burning house can be worked on
        return kind == ObjectKind::House || kind == ObjectKind::OpenHouse;
    }
    if ((m && (m->speed != 0 || m->loaded_on)) || fire_.is_burning(object)) {
        return false;
    }
    if (def.on == model::SceneOn::Object) {
        return kind == ObjectKind::Object;
    }
    if (kind != ObjectKind::Person || !m || m->vehicle || m->house) {
        return false;
    }
    const PersonState* p = persons_.find(object);
    return !p || (!p->dead && !p->carried_by && !p->led_by);
}

float Simulation::scene_heading(ObjectId object) const {
    const Mover* m = world_.mover(object);
    return m ? m->heading : heading_of(world_.rotation(world_.slot(object)));
}

// The role a person takes: one that wants what it holds before one anybody can have. -1: none.
int Simulation::scene_free_role(const model::SceneDef& def, const SceneRun* run, std::uint32_t equipment) const {
    for (const bool wanted : {true, false}) {
        for (std::size_t i = 0; i < def.roles.size(); ++i) {
            const std::uint32_t need = def.roles[i].equipment;
            if ((need != 0) == wanted && (equipment & need) == need && !(run && run->actors[i])) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

const char* Simulation::scene_refusal(std::string_view scene, ObjectId vehicle, ObjectId person) const {
    const model::SceneDef* def = find_scene(scene);
    if (!def) {
        return "no such scene";
    }
    if (!scene_person_fit(person)) {
        return "the person cannot help";
    }
    if (person == vehicle) {
        return "nobody works on themselves";
    }
    if (def->on != model::SceneOn::Vehicle && !def->parts.empty()) {
        return "only a vehicle has parts to take off";
    }
    if (!scene_object_fit(*def, vehicle)) {
        switch (def->on) {
        case model::SceneOn::Vehicle: return "no vehicle standing there";
        case model::SceneOn::Person: return "no person alive and staying there";
        case model::SceneOn::Object: return "no such object standing there";
        case model::SceneOn::House: return "no house there";
        }
    }
    if (scene_done(vehicle, def->name)) {
        return "the scene is already done";
    }
    for (const model::ScenePart& part : def->parts) {
        if (!scene_part_place(vehicle, part.kind, part.child)) {
            return "the vehicle has no such part";
        }
    }
    const SceneRun* run = scene_run(vehicle);
    if (run && run->scene != def->name) {
        return "another scene is running on the vehicle";
    }
    if (run && std::ranges::find(run->actors, person) != run->actors.end()) {
        return "the person is taking part already";
    }
    if (scene_free_role(*def, run, world_.mover(person)->equipment) < 0) {
        return "no free role for this person";
    }
    return nullptr;
}

bool Simulation::apply_scene(const CommandMessage& msg) {
    const auto* join = msg.command.get_if<cmd::JoinScene>();
    const auto* cancel = msg.command.get_if<cmd::CancelScene>();
    if (!join && !cancel) {
        return false;
    }
    const auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    std::string reason;
    if (cancel) {
        for (std::size_t i = 0; i < scene_runs_.size(); ++i) {
            const SceneRun& run = scene_runs_[i].run;
            if (run.vehicle != cancel->vehicle) {
                continue;
            }
            // Whoever commands one of those helping may call it off.
            const bool may = msg.issuer == kSystemPlayer ||
                             std::ranges::any_of(run.actors, [&](ObjectId id) {
                                 return id && allowed(msg.issuer, id, reason);
                             });
            if (may) {
                cancel_scene(i);
            } else {
                reject("not yours to cancel");
            }
            return true;
        }
        reject("no scene is running there");
        return true;
    }

    if (!allowed(msg.issuer, join->object, reason)) {
        reject(reason);
        return true;
    }
    if (const char* why = scene_refusal(join->scene, join->vehicle, join->object)) {
        reject(why);
        return true;
    }
    const model::SceneDef& def = *find_scene(join->scene);
    const std::uint32_t vehicle_slot = world_.slot(join->vehicle);
    const Vec3 at = world_.position(vehicle_slot);
    const SceneRun* running = scene_run(join->vehicle);
    const int role = scene_free_role(def, running, world_.mover(join->object)->equipment);
    const model::SceneRole& wanted = def.roles[static_cast<std::size_t>(role)];
    const std::optional<Vec3> spot = scene_spot(join->vehicle, wanted, wanted.at);
    if (!spot) {
        reject("the vehicle has no door");
        return true;
    }
    const Vec3 place = *spot;

    // Walk there, turn to the vehicle, wait. The three serials follow each other, which is how
    // a later order is told from these.
    const std::uint64_t before = action_serial_;
    Action walk_there;
    walk_there.type = Action::Type::Move;
    walk_there.target = place;
    prepare_move(*world_.mover(join->object), false, ActionInsert::NewList);
    push_action(join->object, walk_there, ActionInsert::NewList);
    if (action_serial_ == before) {
        reject("the person is busy"); // what it does now cannot be replaced
        return true;
    }
    Action turn;
    turn.type = Action::Type::TurnTo;
    turn.target = at;
    push_action(join->object, turn, ActionInsert::Append);
    Action wait;
    wait.type = Action::Type::Scene;
    wait.other = join->vehicle;
    push_action(join->object, wait, ActionInsert::Append);

    auto it = std::ranges::find_if(scene_runs_, [&](const SceneState& s) { return s.run.vehicle == join->vehicle; });
    if (it == scene_runs_.end()) {
        SceneState state;
        state.run.vehicle = join->vehicle;
        state.run.scene = def.name;
        state.run.actors.assign(def.roles.size(), kNoObject);
        state.run.stations.assign(def.roles.size(), Vec3{});
        state.run.origin = at;
        state.run.heading = scene_heading(join->vehicle);
        state.serials.assign(def.roles.size(), 0);
        state.clips.assign(def.roles.size(), 0);
        it = scene_runs_.insert(scene_runs_.end(), std::move(state));
    }
    const auto r = static_cast<std::size_t>(role);
    it->run.actors[r] = join->object;
    it->run.stations[r] = place; // while walking: where the role is to stand
    it->serials[r] = action_serial_;
    return true;
}

std::optional<Vec3> Simulation::scene_spot(ObjectId vehicle, const model::SceneRole& role, Vec3 local) const {
    if (role.from_door) {
        const model::UnitDoor* door = scene_door(vehicle);
        if (!door) {
            return std::nullopt;
        }
        local = door->position + Vec3{local.x, local.y * outward(*door), local.z};
    }
    const std::uint32_t slot = world_.slot(vehicle);
    Vec3 place = world_.position(slot) + to_world(world_.rotation(slot), local);
    place.z = ground_height(place.x, place.y);
    return place;
}

// Whether everybody still does this scene and the vehicle is as it was.
bool Simulation::scene_holds(const model::SceneDef& def, const SceneState& s) const {
    const SceneRun& run = s.run;
    if (!scene_object_fit(def, run.vehicle)) {
        return false;
    }
    // A person may turn where it lies or stands; the role places stay where they were given.
    const bool person = def.on == model::SceneOn::Person;
    if (distance_xy(world_.position(world_.slot(run.vehicle)), run.origin) >
            (person ? kPersonMoved : kVehicleMoved) ||
        (!person && std::abs(wrap_angle(scene_heading(run.vehicle) - run.heading)) > kVehicleTurned)) {
        return false;
    }
    for (std::size_t i = 0; i < run.actors.size(); ++i) {
        const ObjectId id = run.actors[i];
        if (!id) {
            continue;
        }
        if (!scene_person_fit(id)) {
            return false;
        }
        const Mover& m = *world_.mover(id);
        const std::uint32_t need = def.roles[i].equipment;
        if ((m.equipment & need) != need) {
            return false;
        }
        // The wait is still queued, with nothing before it but the way there.
        const std::uint64_t serial = s.serials[i];
        std::size_t k = 0;
        while (k < m.actions.size() && m.actions[k].serial != serial && m.actions[k].serial < serial &&
               m.actions[k].serial + 2 >= serial) {
            ++k;
        }
        if (k == m.actions.size() || m.actions[k].serial != serial) {
            return false;
        }
        // It could not get there.
        if (run.walking && k == 0 && distance_xy(world_.position(m.slot), run.stations[i]) > kAtPlace) {
            return false;
        }
    }
    return true;
}

// Takes what the scene queued out of its actors' lists.
void Simulation::drop_scene_actions(const SceneState& s, bool success) {
    for (std::size_t i = 0; i < s.run.actors.size(); ++i) {
        Mover* m = s.run.actors[i] ? world_.mover(s.run.actors[i]) : nullptr;
        if (!m) {
            continue;
        }
        const std::uint64_t serial = s.serials[i];
        for (std::size_t k = m->actions.size(); k-- > 0;) {
            const std::uint64_t n = m->actions[k].serial;
            if (n <= serial && n + 2 >= serial) {
                remove_finished_action(*m, k, success);
            }
        }
    }
}

// Whatever of a vehicle's parts is not on the ground falls flat where it is.
void Simulation::drop_scene_parts(ObjectId vehicle) {
    const auto it = std::ranges::lower_bound(scene_parts_, vehicle, {}, &VehicleParts::id);
    if (it == scene_parts_.end() || it->id != vehicle) {
        return;
    }
    const double now = time();
    for (RemovedPart& r : it->parts) {
        const float u = fraction(r, now);
        if (r.fall || (r.lay && u >= 1)) { // fallen or falling: it lands by itself
            continue;
        }
        r.from_offset = r.to_offset = lerp(r.from_offset, r.to_offset, u);
        r.from_heading = r.to_heading = r.from_heading + (r.to_heading - r.from_heading) * u;
        const auto place = scene_part_place(vehicle, r.kind, r.child);
        const Vec3 end = r.base_position + to_world(r.base_rotation, place.value_or(Vec3{})) + r.to_offset;
        r.ground = ground_height(end.x, end.y);
        r.start = now;
        r.seconds = kDropSeconds;
        r.lay = true;
    }
}

void Simulation::cancel_scene(std::size_t index) {
    const SceneState state = std::move(scene_runs_[index]);
    scene_runs_.erase(scene_runs_.begin() + static_cast<std::ptrdiff_t>(index));
    drop_scene_parts(state.run.vehicle);
    drop_scene_actions(state, false);
    world_.events().raise({"SceneCancelled", state.run.vehicle, {}, state.run.phase, 0, 0.0f, state.run.scene, 0});
}

// The vehicle is removed or becomes something else: nothing of its scenes stays.
void Simulation::forget_scene_vehicle(ObjectId vehicle) {
    for (std::size_t i = 0; i < scene_runs_.size();) {
        if (scene_runs_[i].run.vehicle == vehicle) {
            cancel_scene(i);
        } else {
            ++i;
        }
    }
    std::erase_if(scene_parts_, [&](const VehicleParts& p) { return p.id == vehicle; });
    std::erase_if(scenes_done_, [&](const auto& d) { return d.first == vehicle; });
}

bool Simulation::scene_other_end(const model::SceneDef& def, ObjectId vehicle, std::size_t part) const {
    const auto place = scene_part_place(vehicle, def.parts[part].kind, def.parts[part].child);
    std::optional<Vec3> to;
    for (const model::ScenePhase& phase : def.phases) {
        if (phase.part == static_cast<int>(part) && phase.has_to) {
            to = phase.to;
        }
    }
    if (def.parts[part].kind == model::ScenePart::Kind::Door || !place || !to || std::abs(to->x) < 1) {
        return false;
    }
    const Mover& v = *world_.mover(vehicle);
    const auto free = [&](float x) { // about as much room as the vehicle takes
        const Vec3 at = world_.position(v.slot) + to_world(world_.rotation(v.slot), *place + Vec3{x, to->y, 0});
        return place_free(vehicle, at, v.heading);
    };
    return !free(to->x) && free(-to->x);
}

// A phase starts to move a part: from where the last one left it.
void Simulation::move_scene_part(ObjectId vehicle, const model::ScenePart& part, const model::ScenePhase& phase,
                                 double start) {
    const auto place = scene_part_place(vehicle, part.kind, part.child);
    if (!place) {
        return;
    }
    const std::uint32_t s = world_.slot(vehicle);
    const model::UnitDoor* door = part.kind == model::ScenePart::Kind::Door ? scene_door(vehicle) : nullptr;
    auto of = std::ranges::lower_bound(scene_parts_, vehicle, {}, &VehicleParts::id);
    if (of == scene_parts_.end() || of->id != vehicle) {
        of = scene_parts_.insert(of, VehicleParts{vehicle, {}});
    }
    const RemovedPart* known = scene_removed(vehicle, part);
    if (known && known->fall) {
        return; // it lies where it fell
    }
    std::size_t index = known ? static_cast<std::size_t>(known - of->parts.data()) : of->parts.size();
    if (!known) {
        RemovedPart fresh;
        fresh.kind = part.kind;
        fresh.door = door ? door->id : 0;
        fresh.child = part.child;
        fresh.height = part.height;
        fresh.base_position = world_.position(s);
        fresh.base_rotation = world_.rotation(s);
        of->parts.push_back(std::move(fresh));
    }
    RemovedPart& r = of->parts[index];
    r.name = part.name;
    r.from_offset = r.to_offset;
    r.from_heading = r.to_heading;
    r.fall = phase.fall;
    if (phase.fall) {
        r.to_offset = r.from_offset;
        r.to_heading = r.from_heading;
    } else if (phase.has_to) {
        const float side = door ? outward(*door) : 1.0f;
        r.to_offset = to_world(r.base_rotation, {phase.to.x, phase.to.y * side, phase.to.z});
        if (phase.lay) {
            r.to_offset.z = r.from_offset.z; // the ground decides
        }
    }
    r.start = start;
    r.seconds = phase.seconds;
    r.lay = phase.lay && !phase.fall;
    Vec3 lands = *place;
    if (phase.fall) {
        lands.y += door ? kBesideThePart * outward(*door) : std::copysign(kBesideThePart, place->y);
    }
    const Vec3 end = r.base_position + to_world(r.base_rotation, lands) + r.to_offset;
    r.ground = ground_height(end.x, end.y);
}

// Tells scripts that the current phase, which names an event, is over (or was passed over).
void Simulation::raise_scene_event(const model::ScenePhase& phase, const SceneRun& run) {
    if (!phase.event.empty()) {
        world_.events().raise({"SceneEvent", run.vehicle, {}, run.phase, 0, 0.0f, phase.event, 0});
    }
}

// Starts the run's current phase, passing over those that are about a part already off. False:
// there is none left.
bool Simulation::begin_scene_phase(const model::SceneDef& def, SceneState& s, double start) {
    SceneRun& run = s.run;
    while (run.phase < def.phases.size()) {
        // A phase without a part of its own prepares the next one that has one.
        int part = -1;
        for (std::size_t i = run.phase; i < def.phases.size() && part < 0; ++i) {
            part = def.phases[i].part;
        }
        if (part < 0 || !(s.skipped & (1u << part))) {
            break;
        }
        raise_scene_event(def.phases[run.phase], run);
        ++run.phase;
    }
    if (run.phase >= def.phases.size()) {
        return false;
    }
    const model::ScenePhase& phase = def.phases[run.phase];
    run.phase_start = start;
    s.goals.assign(run.actors.size(), std::nullopt);
    for (std::size_t i = 0; i < run.actors.size(); ++i) {
        run.stations[i] = world_.position(world_.slot(run.actors[i]));
        if (i < phase.stand.size() && phase.stand[i]) {
            s.goals[i] = scene_spot(run.vehicle, def.roles[i], *phase.stand[i]);
        }
    }
    bool carried = false;
    if (phase.part >= 0 && static_cast<std::size_t>(phase.part) < def.parts.size()) {
        const model::ScenePart& part = def.parts[static_cast<std::size_t>(phase.part)];
        model::ScenePhase move = phase;
        if (s.mirrored & (1u << phase.part)) {
            move.to.x = -move.to.x;
        }
        move_scene_part(run.vehicle, part, move, start);
        const RemovedPart* r = scene_removed(run.vehicle, part);
        carried = r && length_xy(r->to_offset - r->from_offset) > 1;
    }
    const Vec3 middle = world_.position(world_.slot(run.vehicle));
    std::uint32_t moving = 0;
    for (std::size_t i = 0; i < run.actors.size(); ++i) {
        if (carried) {
            s.goals[i].reset(); // carrying wins over a place of its own
        }
        const bool walks = s.goals[i] && distance_xy(run.stations[i], *s.goals[i]) > 1;
        if (carried || walks) {
            moving |= 1u << i;
        } else if (s.moved & (1u << i)) {
            turn_scene_actor(run.actors[i], heading_to(run.stations[i], middle));
        }
        std::string clip = i < phase.clips.size() ? phase.clips[i] : std::string{};
        if (walks && clip.empty()) {
            clip = "walk";
        }
        s.clips[i] = animation_index(clip);
    }
    s.moved = moving;
    world_.events().raise({"ScenePhase", run.vehicle, {}, run.phase, 0, 0.0f, run.scene, 0});
    return true;
}

// Those carrying go where the part goes.
void Simulation::carry_scene_actors(const model::SceneDef& def, const SceneState& s, double now) {
    const model::ScenePhase& phase = def.phases[s.run.phase];
    if (phase.part < 0 || static_cast<std::size_t>(phase.part) >= def.parts.size()) {
        return;
    }
    const RemovedPart* r = scene_removed(s.run.vehicle, def.parts[static_cast<std::size_t>(phase.part)]);
    if (!r) {
        return;
    }
    const Vec3 way = r->to_offset - r->from_offset;
    if (length_xy(way) <= 1) {
        return;
    }
    const Vec3 gone = way * fraction(*r, now);
    const float heading = std::atan2(way.y, way.x);
    for (std::size_t i = 0; i < s.run.actors.size(); ++i) {
        Mover& m = *world_.mover(s.run.actors[i]);
        Vec3 at = s.run.stations[i] + Vec3{gone.x, gone.y, 0};
        at.z = ground_height(at.x, at.y);
        world_.set_position(m.slot, at);
        turn_scene_actor(s.run.actors[i], heading);
    }
}

void Simulation::turn_scene_actor(ObjectId person, float heading) {
    Mover& m = *world_.mover(person);
    m.heading = heading;
    world_.set_rotation(m.slot, rotation_z(heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
}

// Those walking to a place of their own (ScenePhase::stand), in a straight line.
void Simulation::walk_scene_actors(const model::SceneDef& def, const SceneState& s, double now) {
    const float seconds = def.phases[s.run.phase].seconds;
    const bool there = now - s.run.phase_start >= seconds - kTimeSlack;
    const float u = there ? 1.0f : std::clamp(static_cast<float>((now - s.run.phase_start) / seconds), 0.0f, 1.0f);
    const Vec3 middle = world_.position(world_.slot(s.run.vehicle));
    for (std::size_t i = 0; i < s.goals.size(); ++i) {
        if (!(s.moved & (1u << i)) || !s.goals[i]) {
            continue; // stands, or carries
        }
        Vec3 at = lerp(s.run.stations[i], *s.goals[i], u);
        at.z = ground_height(at.x, at.y);
        world_.set_position(world_.mover(s.run.actors[i])->slot, at);
        turn_scene_actor(s.run.actors[i],
                         there ? heading_to(at, middle) : heading_to(s.run.stations[i], *s.goals[i]));
    }
}

void Simulation::update_scenes() {
    // The time the snapshot after this tick carries.
    const double now = static_cast<double>(tick_ + 1) * base_dt_;
    for (std::size_t i = 0; i < scene_runs_.size();) {
        SceneState& s = scene_runs_[i];
        const model::SceneDef* def = find_scene(s.run.scene);
        if (!def || !scene_holds(*def, s)) {
            cancel_scene(i);
            continue;
        }
        bool more = true;
        if (s.run.walking) {
            const bool ready = std::ranges::all_of(s.run.actors, [&](ObjectId id) {
                const Mover* m = id ? world_.mover(id) : nullptr;
                return m && !m->actions.empty() && m->actions.front().type == Action::Type::Scene;
            });
            if (ready) {
                s.run.walking = false;
                for (std::size_t p = 0; p < def->parts.size(); ++p) {
                    if (scene_removed(s.run.vehicle, def->parts[p])) {
                        s.skipped |= 1u << p;
                    } else if (scene_other_end(*def, s.run.vehicle, p)) {
                        s.mirrored |= 1u << p;
                    }
                }
                more = begin_scene_phase(*def, s, now);
            }
        } else {
            carry_scene_actors(*def, s, now);
            walk_scene_actors(*def, s, now);
            const model::ScenePhase& phase = def->phases[s.run.phase];
            if (now - s.run.phase_start >= phase.seconds - kTimeSlack) {
                raise_scene_event(phase, s.run);
                ++s.run.phase;
                more = begin_scene_phase(*def, s, s.run.phase_start + phase.seconds);
            }
        }
        if (more) {
            ++i;
            continue;
        }
        const SceneState done = std::move(s);
        scene_runs_.erase(scene_runs_.begin() + static_cast<std::ptrdiff_t>(i));
        drop_scene_actions(done, true);
        scenes_done_.emplace_back(done.run.vehicle, done.run.scene);
        world_.events().raise({"SceneDone", done.run.vehicle, {}, 0, 0, 0.0f, done.run.scene, 0});
    }
}

void Simulation::write_scenes(Snapshot& out) const {
    out.vehicle_parts = scene_parts_;
    out.scene_actors.clear();
    for (const SceneState& s : scene_runs_) {
        if (s.run.walking) {
            continue;
        }
        for (std::size_t i = 0; i < s.run.actors.size(); ++i) {
            out.scene_actors.push_back({s.run.actors[i], s.clips[i], s.run.phase_start});
        }
    }
    std::ranges::stable_sort(out.scene_actors, {}, &SceneActor::id);
    // Paused, a person just ordered to another vehicle can still be in the old run too.
    const auto twice = std::ranges::unique(out.scene_actors, {}, &SceneActor::id);
    out.scene_actors.erase(twice.begin(), twice.end());
}

} // namespace oe::sim
