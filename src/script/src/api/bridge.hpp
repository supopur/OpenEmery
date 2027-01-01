#pragma once
// Internal bridge between oe::legacy_api implementations (src/script/src/api/) and the
// active oe::sim::Simulation attached to LegacyScriptHost.

#include "legacy_api.hpp"
#include "oe/sim/simulation.hpp"

#include <atomic>
#include <unordered_map>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace oe::legacy_api::bridge {

// Speeds scripts pass and read are metres per second (**likely**: the base game lands
// its plane at 80, people walk at 1.7-2.0, cars drive 6-9, BFERF and KH set 6-13); the
// simulation works in world units per second. docs/sim.md "Script speeds".
inline constexpr float kUnitsPerScriptSpeed = 50.0f; // route distance per speed unit per second
// World units per metre of a script's shooting range (**likely**).
inline constexpr float kShootRangeScale = 50.0f;

enum HandleKind : std::uint32_t {
    kNone = 0,
    kObject = 1,
    kFire = 2,
    kPath = 3, // map path index + 1
    kArea = 4, // a virtual object of the map: id is its index + 1
    // The Target of a player's click on bare ground: invalid (IsValid false, GetID 0), of type
    // ACTOR_FLOOR (BFERF's station buttons accept `Target->GetType()==ACTOR_FLOOR`).
    kGround = 8,
    kTrigger = 32, // map trigger index + 1
    kSpawn = 16, // a spawn point of the map: id is its index + 1
};

inline constexpr std::uint32_t kTriggerIdBase = 0x30000000;
// Actor::GetID of a virtual object is this plus its index plus 1.
inline constexpr std::uint32_t kAreaIdBase = 0x40000000;
// Actor::GetID of a spawn point is this plus its index plus 1.
inline constexpr std::uint32_t kSpawnIdBase = 0x50000000;
// Fires have their own counter starting at 1, just like world objects.
inline constexpr std::uint32_t kFireIdBase = 0x60000000;
inline constexpr std::uint32_t kPathIdBase = 0x70000000;

struct HandleItem {
    std::uint32_t kind = kNone;
    std::uint32_t id = 0;
};

sim::Simulation* simulation();

// Sends a command to the simulation as the system player. The command lives on the caller's
// stack and is handed over by its index in sim::CommandTypes, so that only command_box.cpp
// has to know every alternative (zero heap allocation).
void execute_boxed(std::size_t index, void* stack_cmd);

template <class C> constexpr std::size_t command_index() {
    return sim::Command::index_of<C>();
}

template <class C> void execute(C cmd) {
    static_assert(sim::Command::is_alternative<C>, "not a sim::Command alternative");
    execute_boxed(command_index<C>(), &cmd);
}

// Whether the simulation took the last command given to execute().
bool last_accepted();

// execute(), saying whether the simulation took the command.
template <class C> bool try_execute(C cmd) {
    execute(std::move(cmd));
    return last_accepted();
}

// True, with a line in the script report, while a hook's script runs: for the writes that are
// no commands (commands are refused in command_box.cpp).
bool refused_in_hook(const char* what);

bool valid_ptr(const void* p);
sim::ObjectId as_object(const Actor& a);
sim::FireId as_fire(const Actor& a);
// The index of a virtual-object actor, or nullopt.
std::optional<std::size_t> as_area(const Actor& a);
bool is_kind(const Actor& a, sim::ObjectKind expected);
// Whether the actor is an object in the world of another kind. Typed handles (Vehicle v(Target)) made
// of one stay invalid, GameObject's functions included (docs/legacy/scripts.md "Arguments").
bool is_other_kind(const Actor& a, sim::ObjectKind expected);
// The index of a spawn-point actor, or nullopt.
std::optional<std::size_t> as_spawn(const Actor& a);
std::optional<std::size_t> as_trigger(const Actor& a);
std::optional<std::size_t> as_path(const Actor& a);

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
// Prefer the exact virtual object, then try a name without outer whitespace.
std::string_view area_query_name(const sim::Simulation& sim, std::string_view name);

FireObject make_fire_object(sim::FireId id);
std::pair<std::uint32_t, std::uint32_t> alloc_list(std::vector<HandleItem> items);
const std::vector<HandleItem>* read_list(std::uint32_t id, std::uint32_t gen);

Actor* borrow_actor(std::uint32_t kind, std::uint32_t id);
GameObject* borrow_game_object(sim::ObjectId id);
Person* borrow_person(sim::ObjectId id);
Vehicle* borrow_vehicle(sim::ObjectId id);

sim::WeatherControls& legacy_weather();
// Vehicle::SetParking by object id; unset vehicles retain the map placement flag.
std::unordered_map<std::uint32_t, bool>& parking();
// GameObject::SetPlacement by object id: the FloorPlacement value, none if unset.
std::unordered_map<std::uint32_t, int>& placement();
// Moves an object as SetPosition does, onto the floor if its placement asks for that.
void set_position(sim::ObjectId id, oe::Vec3 position);

// What the command being dispatched clicked (oe/script/legacy_dispatch.hpp).
oe::Vec3 command_pos();
// The unit a player's order is running for (oe::script::set_order_unit), none otherwise. Its own
// MoveTo / MoveWithHose then carry keep_action (docs/sim.md "Move keeps the action").
sim::ObjectId order_unit();
// The mover executing a queued script action, distinct from a synchronous player order.
sim::ObjectId action_caller();
bool priority_key();
bool input_held(std::uint8_t mask);
// Only the leaving person sees the old house, only inside its post-action callback.
int leaving_house(sim::ObjectId person);
// Standalone hosts can also supply modifiers without a connected client.
std::atomic<bool>& left_shift();
std::atomic<bool>& right_shift();
std::atomic<bool>& left_ctrl();
std::atomic<bool>& right_ctrl();
FireObject* borrow_fire_object(sim::FireId id);
const char* intern_name(std::string_view name);

} // namespace oe::legacy_api::bridge
