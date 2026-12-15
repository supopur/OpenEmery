#pragma once
// Internal bridge between oe::legacy_api implementations (src/script/src/api/) and the
// active oe::sim::Simulation attached to LegacyScriptHost.

#include "legacy_api.hpp"
#include "oe/sim/simulation.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::legacy_api::bridge {

enum HandleKind : std::uint32_t {
    kNone = 0,
    kObject = 1,
    kFire = 2,
};

struct HandleItem {
    std::uint32_t kind = kNone;
    std::uint32_t id = 0;
};

sim::Simulation* simulation();

inline void execute(sim::Command cmd) {
    if (sim::Simulation* s = simulation()) {
        s->execute(sim::CommandMessage{sim::kSystemPlayer, std::move(cmd)});
    }
}

bool valid_ptr(const void* p);
sim::ObjectId as_object(const Actor& a);
sim::FireId as_fire(const Actor& a);
bool is_kind(const Actor& a, sim::ObjectKind expected);

Vector vec_to_legacy(oe::Vec3 v);
oe::Vec3 vec_from_legacy(const Vector& v);
sim::ActionInsert insert_mode(ActionInsertMode m);

bool equal_ci(std::string_view a, std::string_view b);
bool starts_with_ci(std::string_view s, std::string_view prefix);
ActorType actor_type_of(sim::ObjectKind k);
GameObjectType object_type_of(sim::ObjectKind k);
std::optional<sim::ObjectKind> kind_from_actor_type(ActorType t);
std::optional<sim::ObjectKind> kind_from_object_type(GameObjectType t);

Vector position_of(const Actor& a);
std::string_view name_of(const Actor& a);

FireObject make_fire_object(sim::FireId id);
std::pair<std::uint32_t, std::uint32_t> alloc_list(std::vector<HandleItem> items);
const std::vector<HandleItem>* read_list(std::uint32_t id, std::uint32_t gen);

Actor* borrow_actor(std::uint32_t kind, std::uint32_t id);
GameObject* borrow_game_object(sim::ObjectId id);
Person* borrow_person(sim::ObjectId id);
Vehicle* borrow_vehicle(sim::ObjectId id);

// What the command being dispatched clicked (oe/script/legacy_dispatch.hpp).
oe::Vec3 command_pos();
bool priority_key();
// Input::LShiftPressed/RShiftPressed/LCtrlPressed/RCtrlPressed: set by the window thread,
// read by scripts on the simulation thread.
std::atomic<bool>& left_shift();
std::atomic<bool>& right_shift();
std::atomic<bool>& left_ctrl();
std::atomic<bool>& right_ctrl();
FireObject* borrow_fire_object(sim::FireId id);
const char* intern_name(std::string_view name);

} // namespace oe::legacy_api::bridge
