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
inline constexpr float kUnitsPerScriptSpeed = 62.5f; // world units per metre (**likely**)

enum HandleKind : std::uint32_t {
    kNone = 0,
    kObject = 1,
    kFire = 2,
    kArea = 4, // a virtual object of the map: id is its index + 1 (3 is a path)
    // The Target of a player's click on bare ground: invalid (IsValid false, GetID 0), of type
    // ACTOR_FLOOR (BFERF's station buttons accept `Target->GetType()==ACTOR_FLOOR`).
    kGround = 8,
    kSpawn = 16, // a spawn point of the map: id is its index + 1
};

// Actor::GetID of a virtual object is this plus its index plus 1.
inline constexpr std::uint32_t kAreaIdBase = 0x40000000;
// Actor::GetID of a spawn point is this plus its index plus 1.
inline constexpr std::uint32_t kSpawnIdBase = 0x50000000;
// Fires have their own counter starting at 1, just like world objects.
inline constexpr std::uint32_t kFireIdBase = 0x60000000;

struct HandleItem {
    std::uint32_t kind = kNone;
    std::uint32_t id = 0;
};

sim::Simulation* simulation();

// Sends a command to the simulation as the system player. The command is boxed and handed over
// by its index in sim::CommandTypes, so that only command_box.cpp has to know every alternative
// (it also queues a second ACTION_NEWLIST for a unit within one call). Before D-115 this also
// kept the huge std::variant out of the 25 API files; sim::Command is cheap now.
void execute_boxed(std::size_t index, void* owned);

// One script call from the engine. With `queue` (a command's PushActions), a unit that the
// call has already given a new action list gets further ACTION_NEWLIST actions appended.
class CallLists {
public:
    explicit CallLists(bool queue);
    ~CallLists();
    CallLists(const CallLists&) = delete;
    CallLists& operator=(const CallLists&) = delete;

private:
    std::vector<std::uint32_t> units_;
    std::vector<std::uint32_t>* outer_;
};

template <class C> constexpr std::size_t command_index() {
    return sim::Command::index_of<C>();
}

template <class C> void execute(C cmd) {
    static_assert(sim::Command::is_alternative<C>, "not a sim::Command alternative");
    execute_boxed(command_index<C>(), new C(std::move(cmd)));
}

bool valid_ptr(const void* p);
sim::ObjectId as_object(const Actor& a);
sim::FireId as_fire(const Actor& a);
// The index of a virtual-object actor, or nullopt.
std::optional<std::size_t> as_area(const Actor& a);
bool is_kind(const Actor& a, sim::ObjectKind expected);
// The index of a spawn-point actor, or nullopt.
std::optional<std::size_t> as_spawn(const Actor& a);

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

// The legacy Weather namespace's own values: intensity and visibility are apart there, and
// fog and cloud ("storm") have no counterpart in the simulation's weather.
struct LegacyWeather {
    float rain = 0, snow = 0, fog = 0, storm = 0, flash = 0, storm_speed = 0;
    bool rain_on = false, snow_on = false, fog_on = false, storm_on = false, flash_on = false;
};
LegacyWeather& legacy_weather();
// Vehicle::SetParking by object id; unset vehicles park while they stand.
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
