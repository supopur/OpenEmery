#pragma once
// What a player sees and hears of contamination besides the clouds (docs/presentation.md
// "Contamination"): the icon, the cough and the decontamination vehicle's sound.

#include "assets.hpp"
#include "oe/audio/script_sounds.hpp"
#include "oe/sim/snapshot.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

// The icon of the first contamination kind a person has (it is the one that spreads and hurts).
const char* contamination_icon(std::uint8_t kinds);
// The kinds of a person, 0 for a clean one.
std::uint8_t contamination_of(const sim::Snapshot& snapshot, sim::ObjectId person);

// A contaminated person on its feet coughs every eight to thirteen seconds. The clock alone decides
// when, so that the clip and the sound agree. `age`: seconds since the last cough began.
struct Cough {
    std::uint32_t number = 0;
    double age = 0;
};
Cough cough_at(sim::ObjectId person, double time);

class ContaminationSounds {
  public:
    // The prototype path of a person; empty if unknown.
    using PrototypeOf = std::function<std::string_view(sim::ObjectId)>;
    // The coughs and decontamination vehicles to be heard now, valid until the next call.
    std::span<const audio::ScriptSoundState> update(const sim::Snapshot& latest, const PrototypeOf& prototype_of,
                                                    AssetLoader& loader);

  private:
    const std::vector<std::string>& voices(std::string_view prototype, AssetLoader& loader);

    std::unordered_map<std::string, std::vector<std::string>> voices_; // by prototype: folders with coughs
    std::unordered_map<std::string, std::string> paths_;               // keeps the views of states_ alive
    std::vector<audio::ScriptSoundState> states_;
};

} // namespace oe::viewer
