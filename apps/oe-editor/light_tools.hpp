#pragma once
// The light editor (docs/editor.md "Lights"): of the prototype the viewport shows, its light
// sidecar (<name>.oelights.toml) as a document with history and recovery, the panels and viewport
// handles that edit it, and the preview, which draws exactly what the viewer draws from the file.
//
// Replaced with the view: destroy it before its MapView.

#include "keymap.hpp"
#include "livery_picker.hpp"
#include "log.hpp"
#include "map_view.hpp"
#include "workspace.hpp"
#include "modal_input.hpp"
#include "view_lights.hpp"

#include "oe/model/fire_data.hpp"
#include "oe/editor/gizmo.hpp"
#include "oe/editor/vehicle_edit.hpp"
#include "oe/editor/light_edit.hpp"
#include "oe/editor/light_shapes.hpp"
#include "oe/editor/pick_list.hpp"
#include "oe/editor/open_document.hpp"
#include "oe/editor/project.hpp"

#include "imgui.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct ImDrawList;

namespace oe::editor_app {

// What a new beacon can start as.
struct BeaconPreset {
    const char* name;
    model::Beacon beacon;
};
std::span<const BeaconPreset> beacon_presets();

// What a new lamp can start as.
struct LampPreset {
    const char* name;
    model::Light lamp;
};
std::span<const LampPreset> lamp_presets();

// The names of all command scripts of the mounted files, sorted. Reads every script: once is enough.
std::vector<std::string> script_commands(assets::AssetLoader& loader);

class LightTools {
  public:
    struct Setup {
        std::string prototype;                         // as the view shows it
        const editor::Project* project = nullptr;      // where the sidecar is saved; null: nowhere
        std::filesystem::path cache_root;              // for recovery outside the project
        editor::LightClip* clip = nullptr;             // what was copied, kept between vehicles
        Workspace* workspace = nullptr;                // for the pictures of what is chosen from
        drivers::Renderer* renderer = nullptr;         // for the liveries; null: they are not offered
        const std::string* scripted_file = nullptr;    // the answer to file dialogs, for UI scripts
    };
    // `view` shows the prototype and outlives this.
    static Result<std::unique_ptr<LightTools>> open(MapView& view, const Setup& setup, Log& log);

    editor::CommandStack& history() { return file_ ? file_->history() : *loose_history_; }
    // With a file behind it: saving, recovery and autosave. Null if it cannot be saved.
    editor::OpenDocument* file() { return file_.get(); }
    const editor::PrototypeDocument& doc() const { return *document_; }
    bool dirty() const { return file_ ? file_->dirty() : loose_history_->dirty(); }
    std::string name() const { return name_; } // of the prototype file
    // Why it cannot be saved; "" if it can.
    const std::string& read_only_reason() const { return reason_; }
    // Saving would convert a prototype into a legacy mod folder (the file is new there): ask first.
    bool adds_to_legacy_mod() const;
    Result<void> save();
    // A new prototype next to this one that only says "extends this" (docs/formats/native-prototype.md
    // "Variants"): what it changes later is saved as the difference. The file must be saved first, so
    // the variant has a base to read. Returns the new file's name.
    Result<std::string> create_variant(const std::string& name);

    // Once: a file was written into the mod besides the prototype.
    bool take_added_files() { return liveries_ && liveries_->take_added(); }
    bool vehicle() const { return vehicle_; }
    void vehicle_mode(bool enabled);
    bool sync_vehicle_slots(int seat_count, std::uint32_t equip_flags);
    double animation_time(double dt);
    void restore_model();

    // The panels, each inside its window.
    void outliner(const std::function<void()>& marker_group);
    void select_marker() {
        clear_selection();
        part_group_.clear();
        place_part_ = false;
        placing_ = Placing::None;
        marker_selected_ = true;
    }
    void deselect_marker() { marker_selected_ = false; }
    bool marker_selected() const { return marker_selected_; }
    bool placing() const { return place_part_ || placing_ != Placing::None; }
    editor::Tool marker_tool() const { return part_tool_; }
    bool marker_local() const { return part_local_; }
    bool marker_tool_action(Action action) { return transform_action(action, part_tool_, part_local_); }
    void inspector();
    void sequencer(double time);
    // The preview's switches, above the picture.
    void shelf(float size); // the tools over the picture: of a prototype's parts
    void header();          // what the preview shows
    // The handles: after the viewport's item, then over the picture.
    void viewport(Vec2 from, Vec2 size);
    bool owns_left() const { return owns_left_; }
    // The middle of what is selected, for scripts.
    std::optional<Vec3> position() const { return pivot(); }
    // A G, R or S transform is running: the keys and buttons are its own.
    bool modal() const { return modal_.has_value() || (vehicle_ && drag_); }
    void draw(ImDrawList& draw, Vec2 from, Vec2 size, double time);
    // The previewed lights, into the frame.
    void light(render::FrameParams& params, float aspect, std::uint32_t height, double time, double dt);
    bool run(Action action);
    std::string hint() const;
    // What the Edit menu can do now.
    bool can(Action action) const;

  private:
    bool marker_selected_ = false;
    bool vehicle_ = false, place_part_ = false;
    editor::Tool part_tool_ = editor::Tool::Move;
    bool part_local_ = false;
    editor::Tool active_tool() const { return vehicle_ ? part_tool_ : light_tool_; }
    editor::Gizmo part_gizmo(const editor::PickView& view, Vec3 point) const;
    std::string part_group_;
    std::size_t part_index_ = 0;
    std::array<char, 128> part_search_{}, command_name_{};
    bool show_model_ = true, show_fire_ = false, show_parts_ = false;
    bool show_collision_ = false, playing_ = true, backwards_ = false, hide_children_ = false;
    // The door preview, by folded name: how far each is open, and where it is on its way to.
    std::map<std::string, float> door_phase_, door_goal_;
    std::vector<std::string> door_names() const; // of the prototype's "Doors" list, folded
    bool doors_open() const; // all of them are, or are about to be
    void set_doors(bool open);
    void move_doors(double dt);
    void redraw_model() { shown_tree_.reset(), preview_revision_ = ~std::uint64_t{0}; }
    double elapsed_ms_ = 0;
    float playback_rate_ = 1;
    std::map<std::string, float> motion_preview_;
    int burn_preview_ = 0;
    std::vector<std::string> command_choices_;
    bool commands_loaded_ = false;
    enum class Choices { Model, Prototype, Material, Terrain, Emitter, Dirt, Smut, Corona, Lightmap, Clip };
    void choices(Choices source);
    bool selector(const char* label, std::string& value, Choices source);
    // The model field: a row with its picture, which opens the models to choose from.
    bool model_selector(const char* label, std::string& value);
    Workspace* workspace_ = nullptr;
    std::unique_ptr<LiveryPicker> liveries_;
    std::array<char, 128> model_query_{};
    std::vector<std::uint32_t> model_rows_;
    std::shared_ptr<const editor::AssetIndex> model_index_; // what model_rows_ indexes
    void prototype_fields(editor::VehicleEdit& edit, editor::PrototypeKind kind);
    void animation_fields(editor::VehicleEdit& edit);
    void physics_fields(editor::VehicleEdit& edit);
    void fire_fields(editor::VehicleEdit& edit);
    void draw_overlays(ImDrawList& draw, Vec2 from, const editor::PickView& view);
    void overlay_label(ImDrawList& draw, Vec2 from, const editor::PickView& view, Vec3 point,
                       const std::string& text, std::uint32_t color);
    std::vector<Vec2> label_positions_;
    std::vector<model::CollisionShape> collision_preview_;
    std::vector<model::FireChildSpec> fire_preview_;
    std::string physics_reference_;
    std::vector<model::CollisionShape> referenced_shapes_;
    void refresh_overlays();
    std::string choose_command();
    float turn_degrees_ = 15;
    std::vector<std::string> candidates_;
    std::map<std::string, std::vector<std::string>> child_refs_; // of prototype files, for the cycle check
    std::vector<std::size_t> filtered_;
    std::string last_filter_;
    void load_commands();
    std::optional<model::PropertyDocument> shown_tree_;
    std::shared_ptr<viewer::Prototype> assembled_;
    // Temporary transform, kept off the undo stack until confirmation.
    std::optional<model::PropertyNode> moving_part_;
    const model::PropertyNode* selected_part() const;
    std::optional<Vec3> part_pivot() const;
    void preview_part(const editor::Motion& motion);
    void finish_part(bool keep);
    void assemble(model::LightSetup merged_setup);
    void draw_handles(ImDrawList& draw, Vec2 from, const editor::PickView& view) const;
    void vehicle_outliner(const std::function<void()>& marker_group);
    void vehicle_root();
    void vehicle_inspector();
    bool vehicle_action(Action action);
    void vehicle_viewport(Vec2 from, Vec2 size);
    void vehicle_draw(ImDrawList& draw, Vec2 from, Vec2 size);
    std::string choose_prototype();
    void list_parts(); // every prototype but this one, without reading any
    editor::PickList parts_;
    std::shared_ptr<const editor::AssetIndex> parts_index_; // what parts_ lists
    bool parts_listed_ = false;
    std::string loop_part_; // chosen and refused: it would attach this prototype to itself

    enum class Kind : std::uint8_t { None, Light, Lamp, Beacon, Pattern, Group };
    // What is selected, by name: places in the lists change with undo.
    struct Pick {
        Kind kind = Kind::None;
        std::string name;
        std::uint32_t lamp = 0; // a legacy lamp's id (Kind::Lamp)
        std::size_t at = 0;     // Lamp: which of lamps()
        bool operator==(const Pick&) const = default;
    };

    LightTools(MapView& view, Log& log) : view_(view), log_(log) {}
    editor::PrototypeDocument& document() { return *document_; }
    const model::LightSetup& setup() const { return document_->setup(); }
    std::optional<std::size_t> light_index(const std::string& id) const;
    std::optional<std::size_t> beacon_index(const std::string& id) const;
    std::optional<std::size_t> pattern_index(const std::string& id) const;
    std::optional<std::size_t> group_index(const std::string& name) const;
    // Lights, beacons and lamps can be selected several at once; `picked_` is the last of them,
    // or a pattern or group.
    void select(Kind kind, const std::string& name); // that one; a group or pattern: also its lights
    void select_lamp(std::size_t at) { select_one(lamp_pick(at)); }
    Pick lamp_pick(std::size_t at) const { return {Kind::Lamp, {}, lamps()[at].id, at}; }
    // The prototype's own lamps: part of the document, so they can be changed and taken out.
    const std::vector<model::Light>& lamps() const { return document_->lamps(); }
    void select_one(const Pick& pick);
    // A click: plain, with Ctrl (adds or takes out) or with Shift (from the last one, by the list).
    void click(const Pick& pick, bool toggle, bool range);
    void select_all();
    void clear_selection();
    void prune_selection(); // of what undo or a removal took away
    bool selected(const Pick& pick) const;
    std::vector<std::string> selected_ids() const; // the lights and beacons
    void select_ids(const std::vector<std::string>& ids);

    // --- Edit mode (light_shape_mode.cpp): the corners of one light's or lamp's polygons and glow.
    bool editing() const { return editing_.kind != Kind::None; }
    // The light or lamp whose shapes are drawn, and that Tab would edit: the only one selected.
    Pick shape_owner() const;
    editor::LightShapes shapes_of(const Pick& owner) const;
    editor::LightShapes shapes() const { return shapes_of(editing_); }
    bool set_shapes(const editor::LightShapes& next, const char* label, std::uint64_t gesture = 0);
    void enter_shapes(const Pick& owner);
    void leave_shapes();
    Mat3 motion_axes() const; // that a transform is held to
    // Makes `next` with the corners `made` selected and lets the pointer carry them; `in_plane`: on
    // the plane of their polygon.
    void grab_made(const editor::LightShapes& next, const editor::ShapePoints& made, const char* label,
                   bool in_plane);
    void extrude_shapes();
    void duplicate_shapes(bool grab);
    void delete_shapes();
    void project_shapes(); // onto the model, as seen
    bool shape_action(Action action);
    bool can_shape(Action action) const;
    void shape_menu();
    void shape_viewport(const editor::PickView& view, bool hovered, bool pressed, bool right_clicked);
    void place_polygon(const editor::PickView& view, bool pressed, bool clicked);
    void draw_shapes(ImDrawList& draw, Vec2 from, const editor::PickView& view);
    void shape_rows(const Pick& owner); // the list of polygons and the glow, with what adds one
    void shape_fields();                // the inspector in edit mode
    void start_polygon(const Pick& owner);
    Pick editing_, points_owner_; // points_owner_: whose polygon is being placed
    editor::ShapePoints points_on_, points_before_;
    std::optional<editor::ShapeHit> shape_hover_, press_hit_;
    std::optional<Vec2> press_; // where the button went down
    editor::LightShapes start_shapes_;
    bool release_confirms_ = false; // a grab by dragging
    bool own_color_ = false, shape_local_ = false;
    std::optional<Vec3> rect_from_; // a rectangle being dragged out on the model
    Vec3 rect_normal_;

    // --- Transforms, by the arrows, the keys and the fields
    // `gesture`: of the field that moves it; 0: a new one, of a drag or a key.
    bool begin_motion(std::uint64_t gesture = 0);
    void apply_motion(const editor::Motion& motion, Vec3 pivot, const char* label);
    bool duplicate_selected(bool in_place);
    editor::Tool light_tool_ = editor::Tool::Move;
    bool origin_only_ = false; // moving a light leaves its shapes where they are
    editor::LightPose pose_;
    Mat3 axes_;

    bool taken(std::uint32_t lamp) const;
    // The places in lamps() of the selected lamps.
    std::vector<std::size_t> selected_lamps() const;
    // Where a light is shown: its own position, else its first lamp's.
    std::optional<Vec3> light_position(const model::SetupLight& light) const;
    std::optional<Vec3> pivot() const; // of the selected light or beacon
    void set_position(Vec3 position, std::uint64_t gesture);
    // New things at a place; a light or beacon goes into a group, so that it can be seen.
    void add_light_at(Vec3 position);
    void add_lamp_at(Vec3 position, const model::Light& preset);
    void add_beacon_at(Vec3 position, const model::Beacon& preset);
    void into_group(const std::string& group, const std::string& light);
    void remove_picked();
    void mirror_picked();
    void copy_selected(editor::LightClip& clip);
    void paste(const editor::LightClip& clip, const char* label, bool in_place = false);
    // G, R or S on what is selected; with `duplicate`, on fresh copies (Shift+D), in one step with them.
    void start_modal(editor::ModalKind kind, bool duplicate);
    void apply_modal(const editor::Motion& motion);
    void end_modal(bool keep);
    // The menu of a row or a dot: what can be done with what is selected.
    void context_menu();
    void take_over_lamp(std::uint32_t id);
    // The polygon being placed on the model, if it has points enough.
    void finish_polygon();
    void add_glow(const Pick& owner);
    // New groups and patterns take the selected lights along.
    void add_pattern(editor::PatternPreset preset);
    void add_group(const char* name);
    void pattern_menu(); // the choices of a popup or submenu
    void group_menu();
    std::vector<std::string> pattern_lights() const; // what a new pattern will flash
    std::string new_pattern_group() const;
    std::string pattern_group_; // chosen for new patterns; "": the previewed one, "-": none
    // The rows of a pattern: their lights, wig-wag and what can be done with one.
    void row_menu(std::size_t pattern, std::size_t row);
    void add_rows(std::size_t pattern, const std::vector<std::string>& ids, bool each);
    void group_choice(std::size_t pattern); // the groups that play it, as a drop-down
    // A text that takes effect when the field is left or Enter pressed; true then.
    bool text_field(const char* label, std::string& value);
    // A checkbox per group; true when one was changed.
    bool group_checkboxes(std::vector<std::string>& names);
    // Colour, range and so on of these lights and beacons, set on all of them at once.
    void shared_fields(const std::vector<std::string>& ids);
    // The groups and pattern rows these are in.
    void membership_fields(const std::vector<std::string>& ids);
    void selection_fields();
    // Duplicate, Mirror, Delete; true when one was pressed.
    bool selection_buttons(const char* mark);
    void list_rows(); // the outliner's sections

    void mesh_light_picker(const std::string& mesh);
    void linked_meshes(const std::string& id);
    ImGuiTextFilter link_filter_;
    void light_fields(std::size_t i);
    void lamp_fields();
    void beacon_fields(std::size_t i);
    void pattern_fields(std::size_t i);
    void group_fields(std::size_t i);
    void setup_fields();
    // The prototype's properties as a tree, each value editable; a variant shows which are its own.
    void property_fields();
    static std::optional<bool> property_control(const model::PropertyNode& node, const std::string& key,
                                                model::PropertyValue& value);
    // The gesture of the change a field makes now: what is done while it is held is one step.
    std::uint64_t field_gesture();
    void end_field(); // once a panel: nothing is held any more

    void refresh_preview();
    std::string free_group_name() const;

    MapView& view_;
    Log& log_;
    std::shared_ptr<const viewer::Prototype> prototype_;
    std::string name_, reason_;
    std::string target_;                // the prototype's native file, as the VFS names it
    std::array<char, 48> variant_{};    // the name typed for a variant
    bool legacy_mod_ = false;
    std::filesystem::path path_; // of the sidecar; empty if it cannot be saved

    // With a file the document and its history are the OpenDocument's.
    std::unique_ptr<editor::OpenDocument> file_;
    std::unique_ptr<editor::PrototypeDocument> loose_;
    std::unique_ptr<editor::CommandStack> loose_history_;
    editor::PrototypeDocument* document_ = nullptr;
    std::unique_ptr<editor::LightEdit> edit_;

    Pick picked_;
    std::vector<Pick> selection_;
    Pick anchor_;            // of a Shift click
    std::vector<Pick> rows_; // the selectable rows, as listed
    std::array<char, 48> search_{};
    bool open_menu_ = false, remove_after_ = false; // asked by a row
    editor::LightClip* clip_ = nullptr;
    editor::LightClip own_clip_; // without one from the app
    std::uint64_t field_ = 0;    // the gesture of the field being edited
    std::array<char, 80> text_{};
    unsigned text_id_ = 0;      // the field being typed into
    std::string shown_pattern_; // in the sequencer

    // The viewport.
    enum class Placing : std::uint8_t { None, Light, Lamp, Beacon, Polygon, Fire };
    editor::FirePlacement fire_placement_;
    std::optional<Vec3> fire_hit_;
    float fire_inner_ = 0, fire_outer_ = 0;
    Placing placing_ = Placing::None;
    std::size_t preset_ = 0;      // of the next beacon
    std::size_t lamp_preset_ = 0; // of the next lamp
    std::vector<Vec3> points_; // of the polygon being placed
    std::optional<editor::GizmoDrag> drag_;
    Vec3 drag_start_;
    std::optional<Vec2> box_;                               // where a selecting drag began
    std::uint64_t drag_gesture_ = 0;
    editor::Handle hover_ = editor::Handle::None;
    bool owns_left_ = false;
    // The running transform.
    std::optional<editor::ModalTransform> modal_;
    editor::Motion motion_;
    std::size_t modal_steps_ = 0; // of the history before it
    bool duplicating_ = false;
    Vec2 mouse_, size_;

    // The sequencer's painting.
    bool painting_ = false, paint_on_ = false;
    std::uint64_t paint_gesture_ = 0;

    // The prototype outlives the preview, which knows it by address.
    std::shared_ptr<viewer::Prototype> preview_prototype_;
    std::optional<viewer::ViewLights> preview_;
    std::uint64_t preview_revision_ = 0;
    std::vector<std::string> groups_on_; // previewed
    bool switch_blue_ = false, head_ = false, brake_ = false, special_ = false;
    bool left_ = false, right_ = false, beacons_on_ = true, handles_ = true;
    bool traffic_green_ = false, traffic_yellow_ = false, traffic_red_ = false;
};

} // namespace oe::editor_app
