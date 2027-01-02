#pragma once
// AmbientField: looping sounds that belong to ground areas (a river, a forest, a
// town square), as the original game's map Sound entities are (docs/formats/audio.md).
//
// Map sounds share a loop by clip. Gain is stable inside the polygon and
// blends to distance-weighted camera coverage outside it.
// Separately added spatial areas use the nearest edge and listener distance.

#include "oe/audio/engine.hpp"
#include "oe/core/math.hpp"
#include "oe/model/sound.hpp"
#include "oe/model/map.hpp"
#include <span>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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

// Shared by every polygon referencing a map sound. Cells are sampled once
// at load time. The viewer supplies visibility, keeping camera code out of audio.
class SoundLibrary;
struct AmbientMap {
    struct Region {
        std::vector<Vec2> polygon;
        std::vector<std::uint32_t> cells;
        float distance = 0;
    };
    struct Slot {
        AmbientArea area;
        std::vector<std::string> names;
        std::vector<std::uint32_t> cells;
        std::vector<Region> regions; // only needed when multiple polygons share the clip
    };
    std::vector<Vec3> centres;
    std::vector<Slot> slots;
    static AmbientMap load(const model::Map& map, SoundLibrary& library);
    static AmbientMap build(const model::Map& map, std::vector<AmbientArea> areas);
};

float ambient_gain(std::size_t hits, std::size_t visible, float multiplier);

struct AmbienceSettings {
    Attenuation attenuation{300, 6000, 1};
    // Outside an area, distance to blend to visible coverage (map sounds)
    // or narrow the sound from all around the listener to a point (spatial areas).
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
    void add_map(AmbientMap map);
    std::span<const Vec3> map_cells() const { return centres_; }
    // Focus is the ground point being viewed, not the height of the camera.
    // Without a focus, use the unattenuated coverage mix.
    void update_map(std::span<const std::uint8_t> visible, std::optional<Vec2> focus = std::nullopt);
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
        float gain = 0;
        std::vector<std::string> names;
        std::vector<std::uint32_t> cells;
        std::vector<AmbientMap::Region> regions;
        bool mapped = false;
        float distance = 0;
        bool inside = false;
    };

    void start(Item& item);
    float map_gain(Item& item, std::span<const std::uint8_t> visible, std::size_t total, Vec2 focus);
    void add_item(Item item);
    static bool matches(const Item& item, bool by_file, std::string_view key);
    std::vector<Vec3> centres_;
    std::vector<std::uint8_t> counted_; // scratch for shared clips, reused across camera changes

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
