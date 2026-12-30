#include "contamination_view.hpp"

#include "oe/codec/legacy/units.hpp"
#include "oe/sim/persons.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace oe::viewer {
namespace {

constexpr double kCoughSeconds = 4; // longer than any cough: when its sound is let go
// Above the ids of the simulation's own sounds, which count up from 1.
constexpr std::uint32_t kCoughIds = 0x80000000u, kDekonIds = 0xC0000000u, kIdMask = 0x3fffffffu;

std::uint32_t mix(std::uint32_t v) {
    v ^= v >> 16;
    v *= 0x45d9f3bu;
    return v ^ (v >> 16);
}

} // namespace

const char* contamination_icon(std::uint8_t kinds) {
    static constexpr const char* kIcons[] = {"mod:Textures/contam_atomic.dds", "mod:Textures/contam_chemical.dds",
                                             "mod:Textures/contam_biologic.dds"};
    const auto kind = static_cast<std::size_t>(std::countr_zero(kinds));
    return kind < std::size(kIcons) ? kIcons[kind] : nullptr;
}

std::uint8_t contamination_of(const sim::Snapshot& snapshot, sim::ObjectId person) {
    const auto at = std::ranges::lower_bound(snapshot.contaminated, person, {}, &sim::ContaminationState::id);
    return at != snapshot.contaminated.end() && at->id == person ? at->kinds : std::uint8_t{0};
}

Cough cough_at(sim::ObjectId person, double time) {
    const std::uint32_t hash = mix(person.value);
    const double period = 8.0 + hash % 6;
    const double t = std::max(0.0, time) + static_cast<double>(hash >> 8 & 0xfff) / 4096.0 * period;
    const double n = std::floor(t / period);
    return {static_cast<std::uint32_t>(n), t - n * period};
}

const std::vector<std::string>& ContaminationSounds::voices(std::string_view prototype, AssetLoader& loader) {
    const auto [it, fresh] = voices_.try_emplace(std::string(prototype));
    if (fresh) {
        const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
        const auto data = codec::legacy::prototype_data(read, it->first, {});
        const int gender = data.unit && data.unit->person ? data.unit->person->gender : 0;
        const std::string sex = gender == 1 ? "woman" : gender == 2 ? "child" : "man";
        for (int n = 0; n < 8; ++n) {
            const std::string folder = "mod:Audio/FX/voices/" + sex + "/" + std::to_string(n) + "/";
            if (loader.vfs().exists(folder + "contamination01.wav")) {
                it->second.push_back(folder);
            }
        }
    }
    return it->second;
}

std::span<const audio::ScriptSoundState> ContaminationSounds::update(const sim::Snapshot& latest,
                                                                     const PrototypeOf& prototype_of,
                                                                     AssetLoader& loader) {
    states_.clear();
    for (const sim::ContaminationState& c : latest.contaminated) {
        const sim::ObjectState* person = latest.find(c.id);
        if (!person || (person->flags & (sim::kInjured | sim::kDead | sim::kHidden | sim::kInVehicle |
                                         sim::kCarried))) {
            continue;
        }
        const Cough cough = cough_at(c.id, latest.time);
        if (cough.age > kCoughSeconds) {
            continue;
        }
        const std::string_view prototype = prototype_of(c.id);
        if (prototype.empty()) {
            continue;
        }
        const auto& folders = voices(prototype, loader);
        if (folders.empty()) {
            continue;
        }
        const std::uint32_t pick = mix(c.id.value * 31 + cough.number);
        std::string path = folders[c.id.value % folders.size()] + (pick & 1 ? "contamination02.wav" : "contamination01.wav");
        const auto kept = paths_.try_emplace(path, path).first;
        audio::ScriptSoundState s;
        s.id = kCoughIds | (pick & kIdMask);
        s.path = kept->second;
        s.position = person->position;
        s.bus = audio::Bus::Voice;
        states_.push_back(s);
    }
    for (const sim::DecontaminationState& d : latest.decontaminating) {
        if (const sim::ObjectState* vehicle = latest.find(d.vehicle)) {
            audio::ScriptSoundState s;
            s.id = kDekonIds | (d.vehicle.value & kIdMask);
            s.path = "mod:Audio/FX/Vehicles/decontaminate.wav";
            s.position = vehicle->position;
            s.loop = true;
            states_.push_back(s);
        }
    }
    return states_;
}

} // namespace oe::viewer
