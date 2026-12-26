#pragma once
// What scripts play and write: sounds (legacy Audio::PlaySample and PlaySample3D) and
// text for the players (ticker and hint window). Both are state of the simulation, so
// that scripts can ask about them without a sound device and every view shows the same
// (docs/sim.md, "Script sounds and messages"; D-089).

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace oe::sim {

inline constexpr auto kRotorPrefix = "mod:Audio/FX/Vehicles/Rotor";
inline constexpr auto kTechnicalRotorPrefix = "mod:Audio/FX/Vehicles/Thwrotor";
inline constexpr auto kCrossingBell = "mod:Audio/FX/misc/railcrossing01.wav";
inline constexpr auto kScoutLaptop = "mod:Audio/FX/misc/scoutlaptop.wav";
inline constexpr auto kGateMotor = "mod:Audio/FX/misc/gate01.wav";

// Durations in seconds, read once when mounting the session's sound assets.
// Zero marks an absent or undecodable clip.
struct RotorSamples {
    float start, loop, stop;
};

struct ScriptSound {
    std::uint32_t id = 0;   // the handle scripts keep; never 0, never used again
    std::string path;       // the file as the script gave it ("mod:Audio/...")
    Vec3 position;          // where it is heard; an attached sound follows its object
    ObjectId object;        // what it is attached to, or none
    bool positional = true; // false: PlaySample (heard the same everywhere)
    bool loop = false;
    float volume = 1;       // 0..1
    float length = 0;       // seconds of one pass through the file
    std::uint64_t start_tick = 0;
    bool operator==(const ScriptSound&) const = default;
};

inline constexpr std::size_t kMaxScriptSounds = 512;
// A one-shot that has ended stays in the table this long (seconds), so that a view lets
// it finish by itself instead of cutting it off. It no longer counts as playing.
inline constexpr float kScriptSoundLinger = 0.5f;

enum class MessageKind : std::uint8_t {
    Ticker,     // ScriptInterface::ShowMessageTickerText…
    HintWindow, // Game::ShowHelpTextWindow
    // A clip for the supervisor window (docs/presentation.md "In-game interface"): `text` is its key
    // ("ID_SUPERV_EVENT09") or file ("mod:Lang/de/Melder/EVENT_FEU1", a picture: OEUI::ShowSupervisor);
    // `duration` how long a picture stays (negative: the default). Free-play events, Mission::PlayComment.
    Supervisor,
    Video, // Audio::PlayVideo, a mounted movie path
};

struct TextMessage {
    std::uint64_t seq = 0; // grows with every message
    MessageKind kind = MessageKind::Ticker;
    ObjectId object;       // the message is for this object's player; none: for everyone
    std::string text;
    float duration = -1;   // HintWindow, Supervisor (a picture): seconds; negative: the default
    Vec3 color{1, 1, 1};   // Ticker: red, green, blue
    bool operator==(const TextMessage&) const = default;
};

inline constexpr std::size_t kKeptMessages = 32;

} // namespace oe::sim
