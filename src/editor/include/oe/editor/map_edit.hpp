#pragma once
// What the user does to a map's objects, as commands on its history: every method that changes
// the document pushes exactly one step (or one per gesture), and returns whether it did.
//
// Operations on "the selection" take the placed objects in it that are not locked.

#include "oe/editor/command_stack.hpp"
#include "oe/editor/map_commands.hpp"
#include "oe/editor/transform.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

class MapEdit {
  public:
    // The box of an object's model in its own space, if known (for exact bounds after turning).
    using LocalBoxes = std::function<std::optional<Aabb>(ElementId)>;

    // The references must outlive this.
    MapEdit(MapDocument& document, CommandStack& history, LocalBoxes boxes = {});

    // The height of the ground at a point, if moved objects should keep their height above it
    // (none from it: they move level). Unset: never.
    std::function<std::optional<float>(float x, float y)> follow;

    MapDocument& document() { return document_; }
    CommandStack& history() { return history_; }

    // The selected placed objects that may be changed.
    std::vector<ElementId> movable() const;
    // Where gizmos sit: the primary object's place, or the middle of the movable ones' places.
    // None if nothing may be moved.
    std::optional<Vec3> pivot() const;

    // --- Moving, turning, scaling ---------------------------------------------------------------
    // One gesture (a drag, a run of a numeric field): any number of apply() relative to where
    // things were at begin(), all one undo step.
    bool begin_gesture(std::string label);
    void apply_gesture(const Motion& motion);
    void end_gesture();
    void cancel_gesture(); // everything back, and no step
    bool in_gesture() const { return !start_.empty(); }
    const std::vector<PlacementChange>& gesture_objects() const { return start_; }
    // One motion about the pivot, as a step of its own; calls with the same `gesture` (a held key)
    // make one step together.
    bool transform(const Motion& motion, const std::string& label, std::uint64_t gesture = 0);
    // Sets one object's placement (numeric fields). `gesture` as in set_placements().
    bool set_placement(ElementId id, const Placement& placement, std::uint64_t gesture);
    std::uint64_t new_gesture() { return ++gesture_; }

    // Each selected object's place goes to the height `ground` gives for it, if it gives one.
    bool drop(const std::function<std::optional<float>(ElementId, const Placement&)>& ground);
    bool align(int axis, Align how);         // to the primary object, or to the selection's box
    bool distribute(int axis, bool by_gaps); // needs three

    // --- Objects -----------------------------------------------------------------------------------
    // Adds a new object; its id and map id are given here. The id, or none.
    ElementId place(ObjectState object, const std::string& label);
    // Removes the selected objects that are not locked, and the selected entities.
    bool remove_selected();
    // The selection as text for the clipboard ("" if nothing to copy).
    std::string copy() const;
    // Adds copies of what copy() made, their middle at `at` (the lowest at its height), or where
    // they were. New ids, map ids and groups; a name already on the map gets a number.
    Result<std::size_t> paste(std::string_view text, std::optional<Vec3> at,
                              const std::string& label = "Paste");
    bool duplicate(Vec3 offset);

    // --- Groups, hiding, locking ----------------------------------------------------------------
    bool group_selected(); // needs two
    bool ungroup_selected();
    // All objects of the groups that `ids` are in, and `ids` themselves.
    std::vector<ElementId> with_groups(std::vector<ElementId> ids) const;
    bool hide_selected(); // and deselects them
    bool unhide_all();
    bool toggle_locked_selected(); // locks unless all are locked
    bool set_flag(ElementId id, bool hidden, bool locked);

    // Per-instance values of one or several objects: `change` alters each record.
    bool set_objects(const std::vector<ElementId>& ids, const std::function<void(model::MapObject&)>& change,
                     const std::string& label, std::uint64_t gesture = 0);

    // --- Entities: areas, lines and points ------------------------------------------------------
    // A new element of `kind` through `points` (on the ground if `on_ground`), named and numbered;
    // it is selected. Its id, or none.
    ElementId create_entity(model::MapEntityKind kind, std::vector<Vec3> points, bool on_ground,
                            const std::string& label);
    // The selected entities.
    std::vector<ElementId> selected_entities() const;
    // `change` alters each record; what is derived from it is brought up to date (finish_entity).
    // One step; with the same non-zero `gesture` as the step before, the same step.
    bool edit_entities(const std::vector<ElementId>& ids, const std::function<void(model::MapEntity&)>& change,
                       const std::string& label, std::uint64_t gesture = 0);
    // Moves whole entities (their points and the rest follow).
    bool move_entities(const std::vector<ElementId>& ids, Vec3 by, std::uint64_t gesture = 0);

    // --- The header: entry points, exits, cameras -----------------------------------------------
    // `change` alters the header's lists; one step, or the same as the one before with the same
    // non-zero `gesture`. False if nothing differs.
    bool edit_header(const std::function<void(HeaderState&)>& change, const std::string& label,
                     std::uint64_t gesture = 0);
    // A new entry (`distance` > 0) or exit (0) at `at` for `kind` (0 land, 1 air, 2 water), looking
    // along `direction`; it is selected.
    ElementId add_entry_point(Vec3 at, Vec3 direction, float distance, std::uint32_t kind = 0);
    // A camera as given; `start` makes it the one the map starts with (replacing that one).
    ElementId add_camera(model::MapCameraView camera, bool start);
    // The selected header elements (entry points, exits, cameras).
    std::vector<ElementId> selected_header() const;
    bool move_header(const std::vector<ElementId>& ids, Vec3 by, std::uint64_t gesture = 0);

    // --- The map's properties ---------------------------------------------------------------------
    // `change` alters the weather, boundaries, scoring or conditions; one step, or the same as the
    // one before with the same non-zero `gesture`. False if nothing differs.
    bool edit_settings(const std::function<void(MapSettings&)>& change, const std::string& label,
                       std::uint64_t gesture = 0);

    // `change` alters the roads; the same steps as edit_settings.
    bool edit_roads(const std::function<void(model::RoadNetwork&)>& change, const std::string& label,
                    std::uint64_t gesture = 0);

    // The map picture: a PNG of 256 x 256, or empty to remove it. One step.
    bool set_picture(Bytes png, const std::string& label);

  private:
    std::vector<ElementId> selected_objects() const; // locked ones too
    std::vector<ObjectState> selected_states() const;
    // Adds these as new objects (new ids and names, their groups and attachments among themselves).
    std::size_t add_copies(std::vector<ObjectState> objects, Vec3 offset, const std::string& label);
    bool push_placements(std::vector<PlacementChange> changes, const std::string& label,
                         std::uint64_t gesture);
    std::optional<Aabb> local_box(ElementId id) const;
    Placement moved_object(ElementId id, const Placement& from, const Motion& motion, Vec3 pivot) const;

    MapDocument& document_;
    CommandStack& history_;
    LocalBoxes boxes_;
    std::vector<PlacementChange> start_; // of the running gesture: before == after == where it began
    Vec3 start_pivot_;
    std::string gesture_label_;
    std::uint64_t gesture_ = 0, running_ = 0;
    bool pushed_ = false;
};

// The clipboard form of objects, and back (none of bytes that are not a whole list).
std::string encode_objects(const std::vector<ObjectState>& objects);
std::optional<std::vector<ObjectState>> decode_objects(std::string_view text);

} // namespace oe::editor
