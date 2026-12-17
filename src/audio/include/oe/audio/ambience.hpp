#pragma once
// AmbientField: looping sounds that belong to ground areas (a river, a forest, a
// town square), as the original game's map Sound entities are (docs/formats/audio.md).
//
// Each area plays one looping voice. Inside the area the sound surrounds the
// listener at full volume; outside it comes from the nearest point of the area
// and fades with distance, turning from all-around into a point as the listener
// moves away. Distant areas are virtual voices and cost almost nothing.

#include "oe/audio/engine.hpp"
#include "oe/core/math.hpp"
#include "oe/model/sound.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace oe::audio {

struct AmbientArea {
    std::string name;          // for messages
    std::vector<Vec2> polygon; // ground outline (X, Y), closed implicitly
    float height = 0;          // ground height of the area
    std::shared_ptr<const model::SoundClip> clip;
    float volume = 1;
    std::string file; // the sound's file name, for scripts that name it
};

struct AmbienceSettings {
    Attenuation attenuation{300, 6000, 1};
    // Outside an area, the distance over which the sound narrows from all around
    // the listener (at the edge) to a point.
    float surround_distance = 1500;
    std::uint8_t priority = 64; // below effects (128): ambience yields first
    float fade_in_seconds = 1;
};

class AmbientField {
public:
    explicit AmbientField(Engine& engine, AmbienceSettings settings = {});
    ~AmbientField(); // fades its voices out
    AmbientField(const AmbientField&) = delete;
    AmbientField& operator=(const AmbientField&) = delete;

    // Starts the area's loop (at a different point of the loop for each area, so
    // areas that share a sound do not play in unison). Areas without a sound or
    // with fewer than 3 points are ignored.
    void add(AmbientArea area);
    void clear(float fade_seconds = 0.5f);

    // The volume (0 to 1) of the areas with this name, or with this file (`by_file`;
    // folders do not count), case ignored. It also holds for areas added later.
    void set_volume(std::string_view name, bool by_file, float volume);

    // Call once per frame with the listener (also passed to Engine::set_listener).
    void update(const Listener& listener);

    std::size_t size() const noexcept { return items_.size(); }
    std::size_t areas_around_listener() const noexcept { return inside_; }

    struct AreaInfo {
        std::string name;
        Vec3 position;
        float spread = 0;
        float volume = 1;
        float distance = 0;
        bool inside = false;
        VoiceId voice;
    };
    void areas(std::vector<AreaInfo>& out) const;

private:
    struct Item {
        AmbientArea area;
        VoiceId voice;
        Vec3 sent_position;
        float sent_spread = -1;
        float distance = 0;
        bool inside = false;
    };

    void start(Item& item);

    Engine& engine_;
    AmbienceSettings settings_;
    struct Volume {
        std::string name;
        bool by_file = false;
        float volume = 1;
    };
    std::vector<Volume> volumes_; // as set_volume asked
    std::vector<Item> items_;
    std::size_t inside_ = 0;
    std::uint32_t seed_ = 0x9E3779B9u;
};

} // namespace oe::audio
