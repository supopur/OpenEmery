#pragma once
// The road tools (docs/editor.md "Roads"): Simple, as in a city builder: pick a road, click it onto the
// ground, plus and minus lanes, junctions by themselves; and Advanced (road_advanced.cpp), which traces roads
// the ground's picture already shows as lanes, links and rules, in tables. All of it changes one model::RoadNetwork through
// editor::MapEdit::edit_roads; the geometry is oe::roads'.

#include "keymap.hpp"
#include "log.hpp"
#include "map_view.hpp"

#include "oe/editor/asset_index.hpp"
#include "oe/editor/map_edit.hpp"
#include "oe/roads/edit.hpp"
#include "traffic_models.hpp"

#include "oe/roads/preview.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct ImDrawList;
struct ImVec2;

namespace oe::editor_app {

enum class RoadTool { Draw, Edit, Upgrade, Bulldoze, Junction, Roundabout, Gate, Links, Sign, Lane };
enum class RoadShapeMode { Straight, Curve, Smooth, Pen };

// How the road tools are set; kept when another map is opened.
struct RoadSettings {
    bool advanced = false;
    RoadTool tool = RoadTool::Draw;
    RoadShapeMode shape = RoadShapeMode::Straight;
    roads::SnapOptions snap;
    bool level_ground = false;
    roads::RoadStyle style; // empty: the first preset
    roads::RoadStyle other_style; // of the mode that is not on
    int group = 0;          // of the presets shown
    float lift = 0, lift_step = 1; // metres
    float radius = 0;       // of the next roundabout, metres; 0: as large as the roads there need
    float density = 14;     // of the preview's traffic
    model::RoadSign sign;   // the next one placed
};

class RoadTools {
  public:
    RoadTools(MapView& view, editor::MapEdit& edit, RoadSettings& settings, Log& log);

    bool active() const { return active_; }
    void start();
    void stop();
    bool dragging() const { return drag_.has_value(); }

    void shelf(float size);                    // the column of tools
    void header();                             // the row above the picture
    void bottom_panel();                       // in the asset browser's place: presets, or the advanced mode's tables
    void panel(const editor::AssetIndex* assets);   // the inspector
    // The pointer over the picture. True while the left button is the tools' own.
    bool viewport(Vec2 mouse, Vec2 size, bool hovered, bool pressed, bool right_clicked);
    void draw(ImDrawList& draw, Vec2 from, Vec2 size);
    void keys();
    // True if the action was one the tools take for themselves.
    bool run(Action action);
    // Whether a key is the tools' own while they are on, whatever it does elsewhere.
    static bool takes(int chord);
    // The wheel over the picture; true with Alt held: it changes what the tool is about, not the view.
    bool scroll(float by);
    std::string hint() const;

  private:
    struct Anchor {
        roads::Snap snap;
        float lift = 0;             // metres above the ground, if it makes a node
        bool manual_height = false; // the next point's height was set, even if back to zero
        std::optional<Vec2> along;  // the way the road goes on from there
        std::optional<Vec2> handle; // set by hand
        std::optional<roads::LanePlace> lane; // under the pointer, where it begins on a road
        std::uint32_t before = 0;   // the stretch of a spline that ends here and still turns with the next
    };
    struct Drag {
        enum class Kind { Node, HandleA, HandleB, Bend, Sign, Paint, Radius } kind = Kind::Node;
        std::uint32_t id = 0;
        std::size_t index = 0;
        float t = 0.5f;
        std::uint64_t gesture = 0;
        model::RoadNetwork before;
        Vec2 grab, screen;
        bool moved = false;
        std::vector<std::uint32_t> done; // painted already
    };
    struct SegmentHit {
        std::uint32_t id = 0;
        float s = 0, t = 0, side = 0;
        Vec3 point;
    };
    enum class Badge { Rule, Crossing };
    struct BadgeAt {
        Badge badge;
        std::uint32_t node = 0, arm = 0;
        Vec2 at;
    };

    const model::RoadNetwork& roads() const { return view_.document()->roads(); }
    const roads::Layout& layout() const { return view_.roads(); }
    int hand() const { return roads::hand_of(roads().left_hand); }
    bool change(const std::string& label, const std::function<void(model::RoadNetwork&)>& how,
                std::uint64_t gesture = 0);
    // Changes the road that is drawn next, or the selected ones.
    void change_style(const std::string& label, const std::function<void(roads::RoadStyle&)>& how,
                      std::uint64_t gesture = 0);
    roads::RoadStyle style() const;
    bool styling_selection() const;
    void set_tool(RoadTool tool);
    void prune(); // drops what is gone from the selection
    void select_segment(std::uint32_t id, bool add);
    void select_node(std::uint32_t id);
    void select_whole(const std::vector<std::uint32_t>& from); // each to the next junctions
    void clear_selection();
    void remove_selected();

    // --- Where things are ---
    std::optional<Vec2> screen(Vec3 p) const;
    Vec3 on_road(const roads::SegmentShape& shape, float s, float offset) const;
    Vec3 on_ground(Vec2 p, float lift_metres = 0) const;
    Vec3 node_at(std::uint32_t id) const;
    std::optional<Vec2> ground_under(Vec2 mouse, float lift_metres) const;
    std::optional<SegmentHit> segment_under(Vec2 mouse) const;
    std::uint32_t node_under(Vec2 mouse, bool junctions_only = false) const;
    Vec3 sign_at(const model::RoadSegment& segment, const model::RoadSign& sign) const;
    std::vector<BadgeAt> badges() const;

    // --- Drawing roads ---
    void update_stroke();
    bool follow_deck() const;
    void settle_slip(); // a traced lane that runs into another road's lane
    void place_point(Vec2 handle);
    void continue_from(std::uint32_t node); // draws on from there
    void take_style(std::uint32_t node);    // of the road that ends there, for what goes on from it
    void edit_under(Vec2 mouse);            // the road or node under the pointer, to change it
    bool lay();
    roads::Curve pen_curve(Vec2 to) const;
    void grade(const std::vector<std::uint32_t>& segments);
    void step_lift(float by);

    // --- Keys and wheel (road_keys.cpp) ---
    static const char* key_of(RoadTool tool);
    void shortcuts();
    void step_value(int by);
    void step_lanes(int by, bool back);
    void step_speed(int by);
    void step_preset(int by);
    void pick_road();
    void toggle_traffic();
    void draw_keys(ImDrawList& d) const;

    // --- One lane from lane to lane ---
    void update_lane();
    void lane_point();
    void finish_lane();
    std::optional<roads::LanePlace> lane_under(Vec2 mouse) const;
    void draw_lane_tool(ImDrawList& d) const;

    // --- Tools ---
    void press();
    void drag_to();
    void release(bool clicked);
    void cancel_drag();
    void begin_drag(Drag::Kind kind, std::uint32_t id, std::size_t index = 0, float t = 0.5f);
    void click_junction();
    void click_link();
    void toggle_link(std::pair<std::uint32_t, std::uint32_t> from, std::uint32_t segment, std::uint32_t strip);
    void set_advanced(bool on);
    roads::RoadStyle traced() const; // what the advanced mode draws at first
    void click_gate();
    // Where a roundabout goes when the pointer is at `at`: onto the junction or road in its reach.
    Vec2 ring_centre(Vec2 at) const;
    static constexpr float kLeastRing = 4, kLargestRing = 80; // metres
    float ring_radius(Vec2 centre) const; // world units
    void place_roundabout();

    // --- The picture ---
    // Places along a line, so close that it looks round where it is on the screen and no closer.
    std::vector<float> stations(const roads::Line& line, float s0, float s1) const;
    std::vector<Vec3> lane_points(const roads::LaneRun& lane) const;
    void ribbon(ImDrawList& d, const std::function<std::optional<Vec3>(float s, float offset)>& at,
                const std::vector<float>& along, float left, float right, unsigned colour) const;
    void road_ribbon(ImDrawList& d, std::uint32_t segment, unsigned colour) const;
    void draw_stroke(ImDrawList& d) const;
    void draw_nodes(ImDrawList& d) const;
    void draw_handles(ImDrawList& d) const;
    void draw_links(ImDrawList& d) const;
    void draw_loose(ImDrawList& d) const; // roads that are not joined; a click joins them
    void draw_signs(ImDrawList& d) const;
    void draw_badges(ImDrawList& d) const;
    void draw_traffic(ImDrawList& d) const;
    void draw_lanes(ImDrawList& d, std::uint32_t segment) const;
    bool in_view(const roads::SegmentShape& shape) const;
    void draw_trace(ImDrawList& d) const;   // every lane as lines
    void draw_numbers(ImDrawList& d) const; // of lanes and junction roads, as in the tables
    void line3(ImDrawList& d, const std::vector<Vec3>& points, unsigned colour, float width) const;

    // --- Panels ---
    void style_row(bool wide);
    void cards();
    void cross_section_panel();
    void segment_panel();
    void road_name(const model::RoadSegment& segment);
    // The advanced mode.
    void tables();
    void lane_table();
    void node_fields(const model::RoadNode& node);
    void approach_table(const model::RoadNode& node);
    void link_table(const model::RoadNode& node);
    void sign_table();
    void advanced_panel(const editor::AssetIndex* assets);
    void junction_panel(const model::RoadNode& node);
    void gate_panel(const model::RoadNode& node, const editor::AssetIndex* assets);
    void map_panel();
    void problems_panel();
    void convert_streets();
    std::uint64_t field_gesture(); // one undo step for each field that is dragged

    roads::LaneDraw lane_;                      // the points so far
    std::optional<roads::LanePlace> lane_over_; // the pointer's
    std::optional<Vec2> lane_cursor_;
    bool style_set_ = false; // the next road was changed since the last one: it is not to follow another
    MapView& view_;
    editor::MapEdit& edit_;
    RoadSettings& settings_;
    Log& log_;
    bool active_ = false;

    Vec2 mouse_{}, size_{1280, 800}, from_{};
    bool hovered_ = false, was_down_ = false;

    std::optional<Anchor> start_;
    std::optional<Vec2> corner_;
    std::optional<Vec2> pressed_;     // where the button went down, on the screen
    bool started_now_ = false;        // by the press that is still held
    std::optional<Vec2> pen_from_;    // the pen's point while its handle is pulled
    roads::Snap cursor_;
    float cursor_lift_ = 0; // the point's height, without changing the next road's setting
    bool cursor_ok_ = false;
    std::optional<roads::Draw> stroke_;
    std::optional<roads::LanePlace> cursor_lane_;
    std::optional<roads::Slip> slip_; // of the stroke
    std::string why_;
    int laid_ = 0; // stretches of this chain, for Backspace

    std::vector<std::uint32_t> segments_; // selected
    std::uint32_t node_ = 0;
    int strip_ = -1;
    std::optional<std::pair<std::uint32_t, std::size_t>> sign_; // segment and place in its signs
    std::optional<std::pair<std::uint32_t, std::uint32_t>> link_from_; // segment and strip
    std::optional<SegmentHit> over_;
    std::uint32_t over_node_ = 0;
    std::optional<Drag> drag_;
    std::uint64_t field_gesture_ = 0;
    unsigned field_id_ = 0;

    bool keys_shown_ = false;
    float turned_ = 0; // of the wheel, not yet a whole step
    roads::SnapOptions held_snaps_; // while all are off
    std::optional<roads::RoadStyle> copied_;

    std::optional<roads::Preview> traffic_;
    TrafficModels traffic_models_;
    std::uint64_t traffic_revision_ = 0;
    char filter_[96]{};
    std::optional<Vec2> ring_at_; // the pointer when a roundabout was placed: no next one until it moves
};

} // namespace oe::editor_app
