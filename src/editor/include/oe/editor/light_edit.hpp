#pragma once
// What the light editor does, as commands on a PrototypeDocument. Names stay whole: a rename is
// carried to everything that refers to it, and what is removed is taken out of the lists that
// name it, so that the sidecar reader (which drops names that lead nowhere) keeps all that is saved.
//
// Every change returns false (or no index) if it cannot be made or would change nothing.

#include "oe/editor/light_shapes.hpp"
#include "oe/editor/prototype_document.hpp"
#include "oe/model/light.hpp"

#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace oe::editor {

// What was copied: enough to make it again, on this vehicle or another.
struct LightClip {
    std::vector<model::SetupLight> lights; // placed, taking over no legacy lamps
    std::vector<model::Beacon> beacons;
    std::vector<model::LightGroupDef> groups; // that name any of the lights, naming only those
    // Patterns with a row of any of them: every row, holding only the copied lights, so that a row
    // keeps its place.
    std::vector<model::StepPattern> patterns;
    bool empty() const { return lights.empty() && beacons.empty(); }
    // Copied in edit mode, for another light; the rest stays as it was.
    std::vector<model::LitPolygon> polygons;
};

// Lights, beacons and lamps as they were when a move, turn or scaling of them began. The lamps a
// light stands for belong to it.
struct LightPose {
    struct Placed {
        model::SetupLight light;
        Vec3 place; // where it is shown
    };
    std::vector<Placed> lights;
    std::vector<model::Beacon> beacons;
    std::vector<std::pair<std::size_t, model::Light>> lamps; // with their places in the list
    bool empty() const { return lights.empty() && beacons.empty() && lamps.empty(); }
};

// What a transform does to a point and to a direction; `heading`: degrees about the vertical.
struct LightMotion {
    std::function<Vec3(Vec3)> point;
    std::function<Vec3(Vec3)> direction; // empty: they stay
    float heading = 0;
};

// What a new pattern starts as.
enum class PatternPreset : std::uint8_t { Blank, Flash, Alternate, DoubleFlash, TripleFlash, Chase };
inline constexpr std::size_t kPatternPresetCount = 6;
const char* pattern_preset_name(PatternPreset preset);

enum class RowChange : std::uint8_t { Invert, Earlier, Later, Fill, Clear, Duplicate, Up, Down };

class LightEdit {
  public:
    // The references must outlive it.
    LightEdit(PrototypeDocument& document, CommandStack& history) : document_(document), history_(history) {}

    const model::LightSetup& setup() const { return document_.setup(); }

    // Changes made with one gesture number are one step: a drag, a slider, painting cells.
    std::uint64_t new_gesture() { return ++gestures_; }

    // The prototype's lamps. They are the prototype's own, so taking one out really removes it.
    // `edit` is called on a copy of each; the step is one gesture (a drag) when `gesture` is given.
    bool change_lamps(std::span<const std::size_t> indices, const std::function<void(model::Light&)>& edit,
                      std::string_view label, std::uint64_t gesture = 0);
    // One step: the lamps go, lights that took them over lose them (and go if nothing is left of
    // them), and so do the rows that name those lights.
    bool remove_lamps(std::span<const std::size_t> indices);
    // Copies of lamps, each given an id no lamp has; returns the places of the copies.
    std::vector<std::size_t> duplicate_lamps(std::span<const std::size_t> indices);
    // Adds a lamp with an id no lamp has; returns its place.
    std::optional<std::size_t> add_lamp(model::Light lamp, std::string_view label = "Add lamp");
    // Mirrors lamps across the vehicle's centre (y = -y, swaps left/right blinkers); returns the places of the copies.
    std::vector<std::size_t> mirror_lamps(std::span<const std::size_t> indices);

    // A property of the tree: `path` is the node's child indexes, `index` the property's place in
    // it. A value of another type than the one there is refused.
    bool set_property(const std::vector<std::uint32_t>& path, std::size_t index, model::PropertyValue value,
                      std::uint64_t gesture = 0);
    bool add_property(const std::vector<std::uint32_t>& path, std::string key, model::PropertyValue value);
    bool remove_property(const std::vector<std::uint32_t>& path, std::size_t index);

    // Empty light unlinks the mesh. Intensity zero still switches visibility.
    bool set_mesh_light(const std::string& mesh, const std::string& light, float intensity,
                        std::uint64_t gesture = 0);
    bool set_light(std::size_t i, model::SetupLight light, std::uint64_t gesture = 0);
    // Gives a light that takes over lamps their lit polygons and radiation quad as its own, which
    // can then be edited; what it already has stays. `legacy`: the prototype's lamps, placed.
    bool own_surfaces(std::size_t i, std::span<const model::Light> legacy);
    // The polygons of the lamps it takes over are copied first, as its own replace them all.
    bool add_polygon(std::size_t i, model::LitPolygon polygon, std::span<const model::Light> legacy);

    // What edit mode works on: a light's own polygons and glow, or where it has none those of the
    // lamps it stands for; a lamp's are its own.
    LightShapes light_shapes(std::size_t light) const;
    LightShapes lamp_shapes(std::size_t lamp) const;
    // Makes them the light's own. What is taken away from lamps for good goes from the lamps too, or
    // it would show again.
    bool set_light_shapes(std::size_t light, const LightShapes& shapes, std::string_view label,
                          std::uint64_t gesture = 0);
    bool set_lamp_shapes(std::size_t lamp, const LightShapes& shapes, std::string_view label,
                         std::uint64_t gesture = 0);

    // The start of a transform of these; then transform() from it, as often as the pointer moves.
    // Polygons, glow and the lamps a light stands for go along; with `origin_only` just the place the
    // light comes from.
    LightPose pose(std::span<const std::string> ids, std::span<const std::size_t> lamps) const;
    bool transform(const LightPose& from, const LightMotion& motion, bool origin_only, std::string_view label,
                   std::uint64_t gesture = 0);

    // A legacy lamp's corona, and the light it casts, at `position`. `index`: which of the lamps of
    // that id, in prototype order; none: all of them.
    bool set_move(std::uint32_t legacy, std::optional<std::uint32_t> index, Vec3 position,
                  std::uint64_t gesture = 0);
    // Takes back every move of the lamps of `legacy`.
    bool remove_moves(std::uint32_t legacy);
    // The lamps of these ids draw nothing, or show again: one step.
    bool hide_lamps(std::span<const std::uint32_t> legacy, bool hide);
    // Its id is made unique. It needs a position or legacy lamps.
    std::optional<std::size_t> add_light(model::SetupLight light, std::string_view label = "Add light");
    // An entry for every legacy lamp of these that none has yet; returns how many were made.
    std::size_t take_over(std::span<const model::Light> legacy);
    bool remove_light(std::size_t i);
    // A copy on the other side of the vehicle, in the same groups and pattern rows. `position`: of
    // the original (a taken over lamp may have none of its own).
    // `legacy`: the lamps whose polygons it takes along.
    std::optional<std::size_t> mirror_light(std::size_t i, Vec3 position, std::span<const model::Light> legacy = {});

    bool set_beacon(std::size_t i, model::Beacon beacon, std::uint64_t gesture = 0);
    std::optional<std::size_t> add_beacon(model::Beacon beacon, std::string_view label = "Add beacon");
    bool remove_beacon(std::size_t i);
    // The other side: the position, angles and turning direction mirrored.
    std::optional<std::size_t> mirror_beacon(std::size_t i);

    std::optional<std::size_t> add_pattern(std::uint32_t steps = 8, float bpm = 600);
    // A pattern that flashes these lights (beacons are passed over), played by `group`, which is made
    // if it is missing ("": by none). Left (y > 0) and right take turns; lights that are all on one side
    // by their order. One step.
    std::optional<std::size_t> make_pattern(PatternPreset preset, std::span<const std::string> ids,
                                            std::string_view group);
    // A copy that no group plays yet, to be changed.
    std::optional<std::size_t> duplicate_pattern(std::size_t i);
    // Returns where the row is afterwards (the copy, for Duplicate).
    std::optional<std::size_t> change_row(std::size_t pattern, std::size_t row, RowChange change);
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
    // With these lights and beacons in it, in one step.
    std::optional<std::size_t> add_group(std::string_view name, std::span<const std::string> ids);
    bool set_group(std::size_t i, model::LightGroupDef group, std::uint64_t gesture = 0);
    bool remove_group(std::size_t i);

    // Several lights and beacons at once, by id; ids of neither are passed over. Each is one step.
    bool change(std::span<const std::string> ids, const std::function<void(model::SetupLight&)>& light,
                const std::function<void(model::Beacon&)>& beacon, std::string_view label,
                std::uint64_t gesture = 0);
    bool remove(std::span<const std::string> ids);
    bool set_group_member(std::size_t group, std::span<const std::string> ids, bool member);
    // A row left without lights goes.
    bool set_row_member(std::size_t pattern, std::size_t row, std::span<const std::string> ids, bool member);
    // `legacy`: the prototype's lamps, placed. A light that takes over lamps is copied as a light of
    // its own that looks like the first of them.
    LightClip copy(std::span<const std::string> ids, std::span<const model::Light> legacy) const;
    // Into the same groups and pattern rows, made where missing; a copy does not land on another
    // light. Returns the new ids.
    std::vector<std::string> paste(const LightClip& clip, std::string_view label, bool in_place = false);
    // Their copies on the other side; returns the new ids.
    std::vector<std::string> mirror(std::span<const std::string> ids, std::span<const model::Light> legacy);

    bool set_settings(LightSettings settings);
    // Replaces the lights, patterns and groups by the legacy ones converted; beacons stay.
    bool convert(std::span<const model::Light> legacy);

    // `wanted`, or `wanted` with a number, that no light or beacon (pattern, group) has.
    std::string unique_light_id(std::string_view wanted) const;
    std::string unique_pattern_id(std::string_view wanted) const;
    std::string unique_group_name(std::string_view wanted) const;

  private:
    // `keep_unchanged`: entries that stay as they are stay in the step, so that the next frame of a
    // drag over several entries still merges with it.
    bool push(std::vector<LightChange> changes, std::string label, std::uint64_t gesture = 0,
              bool keep_unchanged = false);
    bool light_id_free(std::string_view id, std::size_t light, std::size_t beacon) const;

    PrototypeDocument& document_;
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
// Where a light is: its own position, else that of its first legacy lamp.
std::optional<Vec3> light_place(const model::LightSetup& setup, std::span<const model::Light> lamps,
                                const model::SetupLight& light);

// The light's colour, carried to its polygons and glow that had the same one (their opacity stays).
void set_light_color(model::SetupLight& light, std::optional<model::Color8> color);
bool same_rgb(model::Color8 a, model::Color8 b);

// The priority a group of this name gets (docs/presentation.md "Step 8 spec").
int default_group_priority(std::string_view name);

// What would keep lights dark or be lost, one line each; `legacy`: the prototype's lamps.
std::vector<std::string> light_problems(const model::LightSetup& setup, std::span<const model::Light> legacy);

} // namespace oe::editor
