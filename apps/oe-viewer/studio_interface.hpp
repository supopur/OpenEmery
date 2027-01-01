#pragma once
// Studio's interface (docs/studio-plan.md "Interface"), laid out like Premiere's: effect controls on the left,
// the program monitor with the picture, the project and the timeline below. Native (ui::modern::Kit).

#include "oe/drivers/renderer.hpp"
#include "oe/ui/modern/kit.hpp"
#include "studio_state.hpp"
#include "ui_assets.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace oe::viewer {

// What the interface asks about the scene. Positions on screen are drawable pixels.
struct StudioScene {
    render::Camera camera; // that this frame is seen through
    std::function<std::optional<float>(float x, float y)> distance; // along the view to what is there
    std::function<std::optional<std::uint32_t>(float x, float y)> unit_at;
    std::function<std::optional<Vec3>(float x, float y)> ground_at;
    std::function<std::optional<Vec3>(std::uint32_t unit)> unit_position;
    std::function<float(float x, float y)> height; // of the ground
    ui::modern::UiRect picture;                    // where the film's picture is, pixels of the window
    render::SceneOverrides game; // the recording's own values, where a film has no track
};

// The timeline: ruler, playhead, clips, cameras and cuts, key rows, titles, sounds. (studio_timeline.cpp)
class StudioTimeline {
  public:
    // Draws into `area` (layout units) and edits `state`. Call between Kit::begin and Kit::end.
    void draw(ui::modern::Kit& kit, StudioState& state, const ui::modern::UiRect& area);
    // Keys while no text field has the keyboard. True: the frame's keys are used up.
    bool keys(const drivers::InputFrame& input, StudioState& state);

    enum class Go : std::uint8_t { Start, Back, Play, On, End };
    void go(StudioState& state, Go where); // the monitor's buttons
    // From the playhead on the clip there is seen by its camera `n`.
    void switch_camera(StudioState& state, std::size_t n);

  private:
    struct Data;
    std::shared_ptr<Data> data_; // made at the first draw
};

// The values of what is picked: clip, camera, key, light, title, sound. (studio_inspector.cpp)
class StudioInspector {
  public:
    void draw(ui::modern::Kit& kit, StudioState& state, const ui::modern::UiRect& area,
              const StudioScene& scene);

  private:
    struct Data;
    std::shared_ptr<Data> data_;
};

// Camera paths, keys and lights drawn over the picture and dragged there. (studio_handles.cpp)
class StudioHandles {
  public:
    // `picture`: where the film's picture is, drawable pixels. True: it took the pointer.
    bool draw(ui::modern::Kit& kit, StudioState& state, const drivers::InputFrame& input,
              const ui::modern::UiRect& picture, const StudioScene& scene);

  private:
    struct Data;
    std::shared_ptr<Data> data_;
};

// All of it. (studio_interface.cpp)
class StudioInterface {
  public:
    void open(drivers::Renderer& renderer);
    void close(); // safe when closed
    // Once a frame. Moves the camera from the monitor. `dt` seconds.
    void frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
               StudioState& state, const StudioScene& scene);
    const render::UiDrawList& list() const { return kit_.list(); }
    bool typing() const { return kit_.typing(); }
    // Where the monitor shows the picture, whole pixels of the window; empty before the first frame.
    const ui::modern::UiRect& picture() const { return picture_; }

  private:
    // Places the panels; `whole`: the picture alone fills the window.
    void lay_out(const StudioState& state, bool whole, float w, float h);
    void top_bar(StudioState& state);
    void transport(StudioState& state);
    void project_panel(StudioState& state, const StudioScene& scene);
    void add_camera(StudioState& state) const;
    void open_export(const StudioState& state);
    void export_dialog(StudioState& state);
    void export_progress(StudioState& state);
    void saved_dialog(StudioState& state);
    void leave_dialog(StudioState& state);
    void shortcuts(const drivers::InputFrame& input, StudioState& state);
    void fly(const drivers::InputFrame& input, float dt, bool keys, bool pointer_free, StudioState& state,
             const StudioScene& scene);
    void finish_flight(StudioState& state);

    drivers::Renderer* gpu_ = nullptr;
    UiAssets assets_;
    ui::modern::Kit kit_;
    StudioTimeline timeline_;
    StudioInspector inspector_;
    StudioHandles handles_;
    StudioExportSettings export_;
    bool export_open_ = false;
    bool mp4_ok_ = false; // asked when the dialog opens
    bool upright_ = false;
    int size_ = 1, fps_ = 2;   // segments of the export dialog
    bool leave_asked_ = false; // unsaved changes: the question is open
    bool left_was_ = false, right_was_ = false;
    bool left_outside_ = false, right_outside_ = false; // the held button went down on the picture
    bool handles_held_ = false;                         // the press was taken by the handles
    std::string message_seen_;
    double message_end_ = 0;
    double time_ = 0;

    // Layout units: what the player dragged the gaps to, and the panels that makes.
    float left_ = 430, lower_ = 330;
    ui::modern::UiRect effects_, monitor_, project_, timeline_area_;
    ui::modern::UiRect picture_; // pixels
    // The camera's motion under way.
    Vec3 velocity_; // units a second
    Vec2 look_;     // still to turn, radians
    Vec3 dolly_;    // still to go
    float grabbed_ = 0; // how far what the right button holds is
};

} // namespace oe::viewer
