#pragma once
// The messages between a client and a server (docs/multiplayer.md "Messages"). A client
// sends commands and requests; the server answers and replicates the game's state
// (replication.hpp). Nothing else crosses.

#include "oe/core/result.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/interface_state.hpp"
#include "oe/sim/path_trace.hpp"
#include "oe/sim/snapshot.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace oe::net {

// 20: police work (ballistics, arrests, animation, combat effects): ObjectState struggle,
// partner, sustained; MoveTo keep_action, Arrest fight, SetArrestValue; bleeding, vests;
// ObjectState::pose, SwitchAnim::duration; numbered combat events and the blood list.
// 26: Snapshot::freeplay and freeplay_tasks (the messages panel's Tasks), the ScriptLog message;
//     free play's fleet (Snapshot::fleet, SetFleet, BuyUnit, SellUnit, DeployUnit) and the crew of
//     CallUnit; Pointer::label (the status line names the command under the pointer),
//     CommandButton::possible.
//     sim::MessageKind::Supervisor (a clip for the supervisor window) in TextMessage.
// 27: FreeplayTask position and target (a task's row moves the camera there).
// 28: RequestPathDebug and PathDebug (the pathfinding debug view).
// 30: ChildStates includes timed door and object morphs.
// 31: Native water tanks and ports, hose profiles, nozzle cones and water actions.
// 32: Independent articulated joints and outrigger lift.
// 33: RotateTarget, path options, virtual actor targets and area metadata.
// 34: Wait kind, Release unfasten flag and DeleteOwner delay.
// 35: OrderDone can arm a command on a self-click.
// 36: pre-game lobby, ready, chat, kick and start.
// 37: freeze the roster before map load, including the recipient seat.
// 38: content fingerprints exclude local window layout and normalize script lines.
// 39: gameplay-only cross-platform content fingerprint and opt-in mismatch override.
// 40: remote camera markers in State.
// 41: camera up vector in reports and markers.
// 42: mission movies and tutorial interface state.
// 43: independent material videos.
// 44: lobby control teams, readiness revision and frozen teams in Welcome.
// 45: more of a traced vehicle's driving state in PathDebug (lane, stall, gear, refused steps).
// 46: PersonState::hunted (people out of a getaway run on while a unit is near).
// 47: current vehicle type for selecting visible peers.
// 48: host fire rules in Welcome and authored effect indices on fire emitters.
// 49: optional local navigation triangles in PathDebug.
// 51: ExtinguishAction::plain_order.
// 52: Click::door and ShowCeiling options.
// 53: DoorMotion::hold (vehicle doors that swing and shut).
// 54: selected vehicle seats and individual crew disembarkation.
// 55: contamination area command.
// 56: exposure, explicit area operations and the moving contamination emitter action.
// 57: scripted object animation clocks and loop controls on existing sound handles.
// 58: cutscene limits, mission timer clock selection and path speed increments.
// 59: message group commands can address an individual person.
// 60: a flash command can also end the current flash.
// 61: scripts hold light and colour settings (OELook, cmd::SetLook).
// 62: rotor dust at startup and touchdown in the recent effects stream.
// 63: EnteredHouse carries an ObjectId rather than a floating point setting.
// 64: scripts can invert a player's mouse wheel (cmd::InvertWheel, ScriptCamera::inverted_wheel).
// 65: vehicle bodies, dents, debris and joint scenes (cmd::LaunchVehicle, Snapshot::vehicle_dents,
//     vehicle_parts, scene_actors).
// 67: more control for mods: command numbers are 16 bits, Snapshot::effects, units out of service
//     in the fleet, the action of a mod (OEAction), and the interface parts of OEUI and OEInput.
// 68: HTML documents of mods: ScriptUiView::rows and notes, cmd::UiAction.
// 69: look and pieces of hoses (HoseLine::look, segments), only the changed points of a hose
//     (replication.cpp), cmd::HoseOrder.
// 70: contaminated people, decontamination vehicles at work and switched particle objects
//     (Snapshot::contaminated, decontaminating, particle_switches; cmd::SwitchParticles).
// 71: the parts of the new interface scripts show (Snapshot::interface_parts, cmd::SetInterface).
// 72: landing-stage orders and launch areas, liquid activation and water rescue state.
// 73: script-controlled transforms of model children.
// 74: script pickups, fire material changes and per-player held input.
inline constexpr std::uint32_t kProtocolVersion = 74;
inline constexpr std::uint8_t kMaxLobbySeats = 16;

// One team per frozen seat. Zero is private, including between two zeroes.
inline bool shares_control(const std::vector<std::uint8_t>& teams, sim::PlayerId player,
                           sim::PlayerId owner) {
    if (!player.value || !owner.value || player.value > teams.size() || owner.value > teams.size())
        return false;
    const auto team = teams[player.value - 1];
    return team != 0 && team <= kMaxLobbySeats && team == teams[owner.value - 1];
}

enum class LobbyAction : std::uint8_t { Ready, Wait, Chat, Kick, Start };
struct LobbyRequest {
    LobbyAction action = LobbyAction::Wait;
    sim::PlayerId target = sim::kNoPlayer;
    std::string text;
    std::uint32_t team_revision = 0;
};
// --- Client to server ------------------------------------------------------------

// Asks to join. The server answers with Welcome and the whole state, or with Refused.
struct Hello {
    std::uint32_t protocol = kProtocolVersion;
    std::string name;
    bool lobby = false; // request admission before loading the map
};
// A command. The server sets the issuer from the connection, whatever the message says.
// `as_game`: as the game itself (cheats and debug tools); only the host may.
struct SendCommand {
    bool as_game = false;
    sim::CommandMessage message;
};
inline constexpr std::size_t kMaxClickBehind = 31;
// What the pointer was on.
struct Click {
    sim::ObjectId target; // none: the ground at `position`
    Vec3 position;
    bool scenery = false; // resolve candidates and fall back to the ground
    Vec3 floor;           // scenery: the ground behind it
    // Contextual targeting: the further objects the pointer's ray meets, nearest first (a hydrant under
    // the bush that is `target`); the server takes the first a command takes
    // (script::scenery_click).
    std::vector<sim::ObjectId> behind;
    std::int32_t door = 0; // door child of the foreground house, validated by the server
};
// Keys that command scripts read while they answer.
inline constexpr auto kLeftShift = sim::cmd::SetHeldInput::left_shift;
inline constexpr auto kRightShift = sim::cmd::SetHeldInput::right_shift;
inline constexpr auto kLeftCtrl = sim::cmd::SetHeldInput::left_ctrl;
inline constexpr auto kRightCtrl = sim::cmd::SetHeldInput::right_ctrl;
// Runs `command` (empty: the selection's default action) with `units` on what was clicked;
// on the ground several units spread out. `on_self`: every unit is its own target.
struct Order {
    std::vector<sim::ObjectId> units;
    std::string command;
    Click click;
    bool on_self = false;
    std::uint8_t keys = 0;
};
// The command bar of these units, as the scripts answer with `keys` held (KH shows its
// debug commands only while Ctrl is held).
struct RequestCommandBar {
    std::vector<sim::ObjectId> units;
    std::uint8_t keys = 0;
};
struct RequestPointer {
    std::vector<sim::ObjectId> units;
    std::string command; // the picked command; empty: the unit's default action
    Click click;
    std::uint8_t keys = 0;
};
// The command the player picked on the command bar ("" for none): scripts ask for it.
struct PickCommand {
    std::string name;
};
// Sends a unit of the server's catalogue (by its id) in, paying its deployment costs (its price
// and its crew's): from the map's entry it drives in, or to `target` (the purchase panel's "send
// to target"). In free play with a fleet (docs/sim.md "Purchase") a vehicle must be owned and not
// on the map yet. Buying one for the fleet is sim::cmd::BuyUnit, sent as a command.
struct CallUnit {
    std::string unit;
    std::uint8_t service = 0; // model::Service of the catalogue's entry
    bool free = false;        // costs nothing and needs no owned vehicle (a debug tool; the host only)
    bool to_target = false;
    Vec3 target;
    // The persons in its seats (person unit ids) as the player chose them on the panel; refused
    // when they do not fit the vehicle (model::UnitCatalog::crew_fits). Not chosen: the default
    // crew (<defaultcount>).
    bool crew_chosen = false;
    std::vector<std::string> crew;
};
// The most persons a CallUnit may seat.
inline constexpr std::size_t kMaxCallCrew = 32;
// The server's own clock; the host only.
enum class ControlKind : std::uint8_t { Pause, Resume, Step, TimeScale };
struct Control {
    ControlKind kind = ControlKind::Pause;
    double value = 1;
};
// The object whose route and fires this client's snapshots carry (debug drawing).
struct Watch {
    sim::ObjectId object;
};
struct RequestFireParams {};
// A test squad at the roads nearest to `centre` (--squad); the host only.
struct SpawnSquad {
    Vec3 centre;
    bool searchlight = false; // the helicopter lights its firefighters
    bool hose_demo = false;   // a firefighter lays a hose from the engine
    bool fight_demo = false;  // police against a gunman, a fist fight and an arrest
    std::string fight_cop;    // the officers' prototype (empty: the base game's policeman)
};
// Starts one of the mod's callouts (Welcome::callouts); the host only.
struct StartCallout {
    std::int32_t id = 0;
};
// The state of these objects for the debug HUD; the host only.
struct RequestDetails {
    std::vector<sim::ObjectId> objects;
};
// The pathfinding debug view of one unit (none: stop recording); the host only. The answer
// holds the unit now and the plans recorded after serial `have`.
struct RequestPathDebug {
    sim::ObjectId object;
    std::uint32_t have = 0;
    bool polygons = false;
};
// What scripts may ask about this player's interface.
struct NavigatorReport {
    bool window_open = false, fire_window_open = false;
    std::string selected_vehicle;
    bool ambulance_window_open = false;
    std::uint32_t answered_notice = 0;
    bool accepted = false;
    bool objectives_open = false, equipment_open = false, targeting = false;
    int crew_count = 0;
    bool ticker_open = false;
    float mouse_x = 0, mouse_y = 0;
    std::uint32_t finished_screen = 0;
    bool jump_to_entry = false;
    bool police_window_open = false, technical_window_open = false;
    bool operator==(const NavigatorReport&) const = default;
};
// The target highlight (D-131, docs/multiplayer.md "Target highlight"): which objects near where
// the player looks the picked command could be used on. The server looks at the objects nearest
// `centre` within `radius`, at most kMaxTargetCandidates of them and never further than
// kMaxTargetRadius, and asks the command's CheckTarget for the first kMaxTargetUnits of `units` it
// may command. It answers with Targets, also when there is nothing (an empty list).
inline constexpr std::uint32_t kMaxTargetCandidates = 256;
inline constexpr float kMaxTargetRadius = 12000; // world units (about 120 m)
inline constexpr std::uint32_t kMaxTargetUnits = 4;
struct RequestTargets {
    std::uint32_t serial = 0; // echoed in the answer, so a client knows its latest
    std::vector<sim::ObjectId> units;
    std::string command; // the picked command
    Vec3 centre;         // where the view looks, on the ground
    float radius = 0;
    std::uint8_t keys = 0; // as for RequestPointer
};

struct Disembark {
    sim::ObjectId vehicle, person;
};

// The order of the alternatives is part of the encoded form.
using ClientMessage =
    std::variant<Hello, SendCommand, Order, RequestCommandBar, RequestPointer, PickCommand, CallUnit, Control,
                 Watch, RequestFireParams, SpawnSquad, StartCallout, RequestDetails, NavigatorReport,
                 RequestTargets, RequestPathDebug, LobbyRequest, Disembark>;

// --- Server to client ------------------------------------------------------------

struct Callout {
    std::int32_t id = 0;
    std::int32_t service = 0; // 0 fire and technical, 1 rescue, 2 police
    std::string name;
};
// Something that can burn, for views that mark it: where it is and where its fires are.
struct FirePoint {
    sim::FireId fire;
    Vec3 position;
    float inner_radius = 0;
};
struct Burnable {
    sim::ObjectId object; // none: a FireObject of the map (one point)
    sim::ObjectKind kind = sim::ObjectKind::Object;
    bool moves = false;
    Vec3 position;
    float radius = 0;             // the largest flame radius of its fires
    float radius_xy = 0;          // its footprint
    std::vector<FirePoint> fires; // of what stands still
};
struct Welcome {
    std::uint32_t protocol = kProtocolVersion;
    sim::PlayerId player;
    bool host = false; // may run the server's clock, use game commands and debug tools
    std::uint32_t tick_rate = 20;
    std::string map;
    std::vector<std::string> notes;
    std::vector<Callout> callouts;
    std::vector<Burnable> burnables;
    std::vector<std::uint8_t> teams{};

    bool original_fire = true;

    bool can_select_owner(sim::PlayerId owner) const {
        return player.value > 0 && player.value <= sim::kMaxPlayerId &&
               (owner == player || shares_control(teams, player, owner));
    }
};
// The last roster releases everyone to load. An empty final roster is
// a returning member loading a game that has already started.
struct LobbyRoster {
    std::vector<std::string> names;
    bool start = false;
    bool challenge = false;
    std::uint8_t seat = 1;
    std::vector<std::uint8_t> ready;
    std::vector<std::string> chat;
    std::vector<std::uint8_t> teams{};
    std::uint32_t team_revision = 0;
};
struct Refused {
    std::string reason;
};
struct CameraMarker {
    sim::PlayerId player;
    std::string name;
    Vec3 eye, forward, up;
};
// The game's state: a header, then what replication.hpp encodes. `full`: from nothing.
struct State {
    bool full = false;
    bool paused = false;
    double time_scale = 1;
    sim::TickStats stats;
    Bytes payload;
    std::vector<CameraMarker> cameras;
};
// A right click inside the displayed disc targets the stage's water-side point.
// The server checks the normal script against this point again at order time.
struct LaunchArea {
    Vec3 centre{}, target{};
    float radius = 0;
    bool operator==(const LaunchArea&) const = default;
    bool hit(Vec3 eye, Vec3 ray) const {
        if (!(ray.z < 0 && eye.z > centre.z && radius > 0)) return false;
        const float t = (centre.z - eye.z) / ray.z;
        const float x = eye.x + t * ray.x - centre.x, y = eye.y + t * ray.y - centre.y;
        return x * x + y * y <= radius * radius;
    }
};
struct CommandBar {
    std::vector<sim::ObjectId> units;
    std::vector<sim::CommandButton> buttons;
    std::vector<LaunchArea> launch_areas;
    std::vector<sim::ObjectId> passengers, transports; // first selected vehicle, empty seats are kNoObject
};
struct Pointer {
    sim::ObjectId target; // first object accepted by a selected unit, or ground
    std::string cursor; // "" for the normal pointer
    bool valid = false;
    std::string label;  // the command's text key for the status line (SetCommandName, else its name)
};
struct OrderDone {
    std::vector<sim::ObjectId> deselect; // units the commands deselected
    bool drop_current = false;           // the picked command is used up
    std::string activate;                // self-click picked a command instead of running it
    bool left_click = false;
    std::vector<sim::ObjectId> selection; // ignore stale activation after selection changes
};
struct SquadSpawned {
    std::vector<std::pair<std::string, sim::ObjectId>> labels; // "squad_ff1" and so on
};
// One object as the debug HUD shows it.
struct ObjectDetails {
    sim::ObjectId id;
    bool exists = false;
    sim::ObjectKind kind = sim::ObjectKind::Object;
    std::string name;
    std::string prototype;
    Vec3 position;
    Mat3 rotation;
    std::uint32_t flags = 0;
    sim::PlayerId owner = sim::kNoPlayer;
    std::int32_t user_data = 0;
    std::vector<sim::ObjectCommand> raw_commands;

    bool has_mover = false;
    float heading = 0;
    float speed = 0;
    float max_speed = 0;
    sim::Response response = sim::Response::None;
    std::vector<sim::Action> actions;
    std::uint32_t route_next = 0;
    std::uint32_t route_size = 0;
    std::uint32_t equipment = 0;
    sim::ObjectId vehicle;
    sim::ObjectId house;
    sim::ObjectId linked;
    sim::ObjectId pulling;
    sim::ObjectId loaded_on;
    sim::ObjectId enclosed_person;
    std::vector<sim::ObjectId> passengers;
    std::uint32_t max_passengers = 0;
    std::vector<sim::ObjectId> transports;
    std::uint32_t max_transports = 0;
    std::vector<sim::ObjectId> carried_objects;
    std::vector<sim::ObjectId> waggons;

    bool has_person = false;
    sim::PersonState person;

    float energy = 0;
    float max_energy = 0;

    bool has_unit_proto = false;
    std::int32_t unit_type = 0;
    std::int32_t proto_passengers = -1;
    std::int32_t proto_transports = -1;
    std::uint32_t door_count = 0;
    std::uint32_t equip_doors = 0;
    std::uint32_t person_doors = 0;
    std::uint32_t special_doors = 0;
    std::uint32_t connector_count = 0;
    std::uint32_t carries = 0;
    bool hydrant = false;
};
struct Details {
    std::vector<ObjectDetails> objects;
};
// The answer to RequestPathDebug.
struct PathDebug {
    sim::ObjectId object;
    sim::PathLive live;
    std::vector<sim::PathPlan> plans;
};
// The answer to RequestTargets: the objects the command accepts, nearest to the centre first. The
// units themselves are never among them.
struct Targets {
    std::uint32_t serial = 0;
    std::string command;
    std::vector<sim::ObjectId> objects;
};
// The newest line the scripts wrote with System::Log (or Print, LogFile), sent when it changed:
// the original's debug overlay shows it (docs/legacy/ui.md "Screen layout"). Not game state.
struct ScriptLog {
    std::string text;
};

using ServerMessage = std::variant<Welcome, Refused, State, CommandBar, Pointer, OrderDone, SquadSpawned,
                                   Details, Targets, ScriptLog, PathDebug, LobbyRoster>;

// One message as bytes: a u8 type, then its fields.
Bytes encode(const ClientMessage& message);
Bytes encode(const ServerMessage& message);
// Fail on unknown types, truncated or trailing bytes and values out of range; from a
// client also on numbers that are not finite.
Result<ClientMessage> decode_client(ByteView data);
Result<ServerMessage> decode_server(ByteView data);

} // namespace oe::net
