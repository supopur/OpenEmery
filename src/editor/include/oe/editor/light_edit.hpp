#pragma once
// What the light editor does, as commands on a LightDocument. Names stay whole: a rename is
// carried to everything that refers to it, and what is removed is taken out of the lists that
// name it, so that the sidecar reader (which drops names that lead nowhere) keeps all that is saved.
//
// Every change returns false (or no index) if it cannot be made or would change nothing.

#include "oe/editor/light_document.hpp"
#include "oe/model/light.hpp"

#include <span>
#include <string>
#include <string_view>

namespace oe::editor {

class LightEdit {
  public:
    // The references must outlive it.
    LightEdit(LightDocument& document, CommandStack& history) : document_(document), history_(history) {}

    const model::LightSetup& setup() const { return document_.setup(); }

    // Changes made with one gesture number are one step: a drag, a slider, painting cells.
    std::uint64_t new_gesture() { return ++gestures_; }

    bool set_light(std::size_t i, model::SetupLight light, std::uint64_t gesture = 0);
    // Gives a light that takes over lamps their lit polygons and radiation quad as its own, which
    // can then be edited; what it already has stays. `legacy`: the prototype's lamps, placed.
    bool own_surfaces(std::size_t i, std::span<const model::Light> legacy);
    // The polygons of the lamps it takes over are copied first, as its own replace them all.
    bool add_polygon(std::size_t i, model::LitPolygon polygon, std::span<const model::Light> legacy);

    // A legacy lamp's corona, and the light it casts, at `position`. `index`: which of the lamps of
    // that id, in prototype order; none: all of them.
    bool set_move(std::uint32_t legacy, std::optional<std::uint32_t> index, Vec3 position,
                  std::uint64_t gesture = 0);
    // Takes back every move of the lamps of `legacy`.
    bool remove_moves(std::uint32_t legacy);
    // Its id is made unique. It needs a position or legacy lamps.
    std::optional<std::size_t> add_light(model::SetupLight light, std::string_view label = "Add light");
    // An entry for every legacy lamp of these that none has yet; returns how many were made.
    std::size_t take_over(std::span<const model::Light> legacy);
    bool remove_light(std::size_t i);
    // A copy on the other side of the vehicle, in the same groups and pattern rows. `position`: of
    // the original (a taken over lamp may have none of its own).
    std::optional<std::size_t> mirror_light(std::size_t i, Vec3 position);

    bool set_beacon(std::size_t i, model::Beacon beacon, std::uint64_t gesture = 0);
    std::optional<std::size_t> add_beacon(model::Beacon beacon, std::string_view label = "Add beacon");
    bool remove_beacon(std::size_t i);
    // The other side: the position, angles and turning direction mirrored.
    std::optional<std::size_t> mirror_beacon(std::size_t i);

    std::optional<std::size_t> add_pattern(std::uint32_t steps = 8, float bpm = 600);
    bool set_pattern(std::size_t i, model::StepPattern pattern, std::uint64_t gesture = 0);
    bool remove_pattern(std::size_t i);
    // Longer patterns gain dark steps, shorter ones lose their end.
    bool set_steps(std::size_t pattern, std::uint32_t steps);
    bool set_cell(std::size_t pattern, std::size_t row, std::uint32_t step, bool on,
                  std::uint64_t gesture = 0);
    // A row drives at least one light.
    bool add_row(std::size_t pattern, model::PatternRow row);
    bool remove_row(std::size_t pattern, std::size_t row);

    // Two rows that drive the head lamps (`tail`: the brake lamps) of the two sides in turn, the
    // lamps taken over if they were not. False if no lamp of its own is on each side: lamps of one
    // id share a switch.
    bool add_wigwag(std::size_t pattern, std::span<const model::Light> legacy, bool tail);

    std::optional<std::size_t> add_group(std::string_view name);
    bool set_group(std::size_t i, model::LightGroupDef group, std::uint64_t gesture = 0);
    bool remove_group(std::size_t i);

    bool set_settings(LightSettings settings);
    // Replaces the lights, patterns and groups by the legacy ones converted; beacons stay.
    bool convert(std::span<const model::Light> legacy);

    // `wanted`, or `wanted` with a number, that no light or beacon (pattern, group) has.
    std::string unique_light_id(std::string_view wanted) const;
    std::string unique_pattern_id(std::string_view wanted) const;
    std::string unique_group_name(std::string_view wanted) const;

  private:
    bool push(std::vector<LightChange> changes, std::string label, std::uint64_t gesture = 0);
    bool light_id_free(std::string_view id, std::size_t light, std::size_t beacon) const;

    LightDocument& document_;
    CommandStack& history_;
    std::uint64_t gestures_ = 0;
};

// Where a lamp is: its corona's place, or the middle of its lit polygons.
Vec3 lamp_position(const model::Light& lamp);

// Which lamp of its id `lamps[at]` is, and how many of that id there are.
std::uint32_t lamp_instance(std::span<const model::Light> lamps, std::size_t at);
std::uint32_t lamp_count(std::span<const model::Light> lamps, std::uint32_t id);
// lamp_position(), or where the sidecar moves that lamp.
Vec3 lamp_place(const model::LightSetup& setup, std::span<const model::Light> lamps, std::size_t at);

// The priority a group of this name gets (docs/presentation.md "Step 8 spec").
int default_group_priority(std::string_view name);

// What would keep lights dark or be lost, one line each; `legacy`: the prototype's lamps.
std::vector<std::string> light_problems(const model::LightSetup& setup, std::span<const model::Light> legacy);

} // namespace oe::editor
